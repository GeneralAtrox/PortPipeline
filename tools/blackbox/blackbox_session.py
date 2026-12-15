"""One black-box window's decide-and-act loop. Knows nothing about Win32.
Nearest existing: tools/qa/vlm_explore.py - one frozen-clock port session; this one plays a live window.
"""
import base64
import io
import json
import threading
import time
from contextlib import contextmanager
from pathlib import Path

from blackbox_profiles import hold_for_profile
from cycle_guard import CycleGuard, changed_pct, thumb, transition

SCENES = ['intro', 'menu', 'select', 'ready', 'play', 'other']
SCENE_KEY, ACTION_KEY = 's', 'a'    # short reply keys, mapped back to scene and action
FRESH = 0.12                        # a capture this recent is reused, not taken again


class Window:
    """Subclass with _grab(), send(), pids() and alive()."""

    def __init__(self):
        self.lock = threading.Lock()
        self.is_frozen = False
        self.frame = None           # (perf_counter at capture start, image)
        self.reused = 0             # captures taken from another thread's frame

    def grab(self, since=None):
        """A frame, or None while frozen (capturing a frozen window would hang).

        With `since`, another thread's capture is reused if it began at or after
        that time and is at most FRESH seconds old."""
        with self.lock:
            if self.is_frozen:
                return None
            stamp = time.perf_counter()
            if since is not None and self.frame is not None:
                taken, image = self.frame
                if taken >= since and stamp - taken <= FRESH:
                    self.reused += 1
                    return image
            image = self._grab()
            image.info['taken'] = stamp
            self.frame = (stamp, image)
            return image

    def describe(self):
        return {}

    @contextmanager
    def think(self, freezer):
        if freezer is None:
            yield
            return
        with self.lock:           # waits for any capture in progress
            self.is_frozen = True
        try:
            with freezer.frozen(self.pids()):
                yield
        finally:
            self.is_frozen = False


SYSTEM = """{role} Choose one legal input.
Return JSON with exactly two string fields: s is the scene and a is the action.
Classify the scene as intro (movie or title), menu (text choices), select (character grid
or file selection), ready (confirmed, loading or countdown), play (controllable with HUD),
or other. Then act. Follow the current card and choose from the listed buttons.
Game: {game}. Schema: {schema}.
Controls: {controls}"""


def system_prompt(route):
    """The part that stays the same all game, so the server can keep it cached."""
    role = route.get('_profile', {}).get('system_role', 'Play the N64 game from the current screenshot.')
    text = SYSTEM.format(role=role, game=route.get('title', route['game']), schema=route['schema'],
                         controls=route['controls']['prompts'][0])
    if route.get('rules'):
        text += '\n' + route['rules']
    return text


def build_prompt(route, history):
    steps = route['steps']
    stage = int(bool(history and history[-1]['scene'] == 'play'))
    recent = [(r['scene'], r['action']) for r in history[-5:]]
    prompt = f"""Current card {steps[stage]['id']}: {steps[stage]['goal']}
If screen changes use {steps[1 - stage]['id']}: {steps[1 - stage]['goal']}
Recent guesses and actions oldest first: {recent}"""
    if len(history) >= 3 and len(set(r['action'] for r in history[-3:])) == 1 and not stage:
        prompt += ' Same action three times. Recheck the screen and try a different input if stuck.'
    return prompt + " Choices: " + ", ".join(route['controls']['buttons']) + "."


def build_payload(image, route, prompt, frame_path=None):
    buffer = io.BytesIO()
    image.save(buffer, 'PNG')
    if frame_path is not None:
        frame_path.write_bytes(buffer.getvalue())
    url = 'data:image/png;base64,' + base64.b64encode(buffer.getvalue()).decode()
    choices = route['controls']['buttons']
    scenes = route.get('scenes', SCENES)
    schema = dict(type='object',
                  properties={SCENE_KEY: dict(type='string', enum=scenes),
                              ACTION_KEY: dict(type='string', enum=choices)},
                  required=[SCENE_KEY, ACTION_KEY], additionalProperties=False)
    content = [dict(type='image_url', image_url=dict(url=url)), dict(type='text', text=prompt)]
    return dict(model='lumine2-en', stream=False, temperature=0, seed=42, max_tokens=44,
                chat_template_kwargs=dict(enable_thinking=False),
                messages=[dict(role='system', content=system_prompt(route)),
                          dict(role='user', content=content)],
                grammar=minified_grammar(scenes, choices))


def minified_grammar(scenes, choices):
    """The reply schema with no optional spaces, so every decode token carries content."""
    def one_of(values):
        return ' | '.join(json.dumps(v) for v in values)
    return (f'root ::= "{{\\"{SCENE_KEY}\\":\\"" scene "\\",\\"{ACTION_KEY}\\":\\"" '
            f'action "\\"}}"\nscene ::= {one_of(scenes)}\naction ::= {one_of(choices)}\n')


def reply_parser(choices):
    def parse(reply):
        answer = json.loads(reply['choices'][0]['message']['content'])
        scene, action = answer[SCENE_KEY], answer[ACTION_KEY]
        if action not in choices:
            raise ValueError(f'model chose {action!r}')
        return dict(scene=scene, action=action, raw=reply)
    return parse


def hold_for(action, scene, route=None):
    return hold_for_profile(action, scene, route)


class Session:
    def __init__(self, name, window, route, pool, freezer=None, guard=True,
                 pair_gap=0.04, settle=0.15, max_skips=12, clock=time.perf_counter, out=None):
        self.name = name
        self.out = Path(out) if out is not None else None
        self.window = window
        self.route = route
        self.pool = pool
        self.freezer = freezer
        self.guard = CycleGuard() if guard else None
        self.skip = guard
        self.pair_gap = pair_gap
        self.settle = settle
        self.max_skips = max_skips
        self.clock = clock
        self.start = clock()
        self.history = []
        self.skips = 0
        self.skipped = []
        self.ready = 0.0        # older captures were judged already or predate the last input

    def _grab(self, lost_after, since=None):
        deadline = self.clock() + lost_after
        while True:
            try:
                return self.window.grab(since)
            except RuntimeError:
                if self.clock() >= deadline or not self.window.alive():
                    raise
                time.sleep(.12)

    def _send(self, record, lost_after):
        deadline = self.clock() + lost_after
        while self.window.alive():
            record['sent'] = self.clock() - self.start
            try:
                self.window.send(record['action'], record['hold'])
                return
            except RuntimeError:
                if self.clock() >= deadline:
                    raise
                time.sleep(.12)
        record.update(sent=self.clock() - self.start, skipped='exit')

    def step(self, lost_after=15.0):
        """One decision, or None if frozen or in a transition."""
        first = self._grab(lost_after, self.ready)
        if first is None:
            return None
        taken = first.info.get('taken', time.perf_counter())
        time.sleep(max(0.0, taken + self.pair_gap - time.perf_counter()))
        image = self._grab(lost_after, taken + max(self.pair_gap, 1e-6))   # never `first` again
        if image is None:
            return None
        self.ready = image.info.get('taken', taken) + 1e-6     # only newer captures from here
        before = thumb(image)
        scene = self.history[-1]['scene'] if self.history else None
        why = transition(thumb(first), before, scene) if self.skip else None
        if why and self.skips < self.max_skips:     # never starve the model
            self.skips += 1
            self.skipped.append(why)
            return None
        skipped, self.skips = self.skips, 0

        # Card adapters resolve the route while building the prompt.
        prompt = build_prompt(self.route, self.history)
        choices = self.route['controls']['buttons']
        described = self.window.describe()
        card = described.get('card', self.route['steps'][int(scene == 'play')]['id'])
        found = self.guard.observe(before, card, choices) if self.guard else []
        if self.guard:
            prompt += self.guard.note()
        index = len(self.history) + 1
        path = self.out / f'd{index:03}.png' if self.out is not None else None
        payload = build_payload(image, self.route, prompt, path)
        priority = 0 if scene == 'play' else 1      # live gameplay waits least
        described.update(card=card, choices=list(choices))
        if path is not None:
            described['decision_frame'] = path.name
        with self.window.think(self.freezer):
            answer, info = self.pool.ask(self.name, payload, reply_parser(choices), priority)
        # The game is running again from here, before any input goes out.

        action, overridden = answer['action'], False
        if self.guard:
            action, overridden = self.guard.enforce(action, choices)
        record = dict(scene=answer['scene'], action=action, vlm_action=answer['action'],
                      nudged=overridden, taboo=sorted(self.guard.taboo) if self.guard else [],
                      loops=[kind for kind, _ in found], skipped_frames=skipped,
                      prompt=prompt, system_prompt=payload['messages'][0]['content'],
                      raw=answer['raw'], source='lumine',
                      i=index, hold=hold_for(action, answer['scene'], self.route),
                      **info, **described)
        self._send(record, lost_after)
        record['released'] = self.clock() - self.start
        self.ready = time.perf_counter() + self.settle
        if self.guard and 'skipped' not in record:
            self.guard.record(action, before)
            if len(self.guard.history) > 1:
                record['previous_change_pct'] = round(self.guard.history[-2]['change'], 2)
        record['screen_change_pct'] = round(changed_pct(thumb(first), before), 2)
        self.history.append(record)
        return record

    def run(self, max_decisions=45, max_seconds=120, emit=None, lost_after=15.0, stop=None):
        while len(self.history) < max_decisions and self.clock() - self.start < max_seconds:
            if not self.window.alive() or (stop and stop()):
                break
            record = self.step(lost_after)
            if record is None:
                time.sleep(self.pair_gap)
                continue
            if emit:
                emit(record)
            time.sleep(self.settle)
        return self.history
