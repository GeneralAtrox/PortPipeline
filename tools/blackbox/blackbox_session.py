"""One decide-and-act loop for real-time windows and paused StepGame transports.
Nearest existing: tools/qa/vlm_explore.py - one frozen-clock port session; this one plays a live window.
"""
import base64
import io
import json
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

from blackbox_profiles import hold_for_profile
from cycle_guard import CycleGuard, changed_pct, thumb, transition

SCENES = ['intro', 'menu', 'select', 'ready', 'play', 'other']
SCENE_KEY, ACTION_KEY = 's', 'a'    # short reply keys, mapped back to scene and action
PAIR_GAP = 0.04
MACRO = 2                           # inputs a gameplay decision may plan; title and menu screens get one
DIRECTIONS = {'UP', 'DOWN', 'LEFT', 'RIGHT', 'UP_LEFT', 'UP_RIGHT', 'DOWN_LEFT', 'DOWN_RIGHT'}


SYSTEM = """{role} Choose one legal input.
Return JSON with exactly two string fields: s is the scene and a is the action.
Classify the scene as intro (movie or title), menu (text choices), select (character grid
or file selection), ready (confirmed, loading or countdown), play (controllable with HUD),
or other. Then act. Follow the current card and choose from the listed buttons.
Game: {game}. Schema: {schema}.
Controls: {controls}"""
MACRO_RULE = ('\nIn play, a may be up to {n} inputs in order with a space between, one short move such as RIGHT A. '
              'On title, menu and select screens give one input.')


def system_prompt(route, macro=1):
    """The part that stays the same all game (macro included), so the sticky server slot keeps it cached."""
    role = route.get('_profile', {}).get('system_role', 'Play the N64 game from the current screenshot.')
    text = SYSTEM.format(role=role, game=route.get('title', route['game']), schema=route['schema'],
                         controls=route['controls']['prompts'][0])
    if route.get('rules'):
        text += '\n' + route['rules']
    return text + (MACRO_RULE.format(n=macro) if macro > 1 else '')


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


def build_payload(image, route, prompt, frame_path=None, slot=None, steps=1, macro=1):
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
    if steps > 1:
        prompt += f' Up to {steps} inputs, space between.'
    content = [dict(type='image_url', image_url=dict(url=url)), dict(type='text', text=prompt)]
    payload = dict(model='lumine2-en', stream=False, temperature=0, seed=42, max_tokens=44 + 8 * (steps - 1),
                   chat_template_kwargs=dict(enable_thinking=False), cache_prompt=True,
                   messages=[dict(role='system', content=system_prompt(route, macro)),
                             dict(role='user', content=content)],
                   grammar=minified_grammar(scenes, choices, steps))
    if slot is not None:            # the session's own slot keeps the system prompt's KV cache warm
        payload['id_slot'] = slot
    return payload


def minified_grammar(scenes, choices, steps=1):
    """The reply schema with no optional spaces, so every decode token carries content. With steps > 1 the
    action string holds 1 to steps inputs with single spaces between."""
    def one_of(values):
        return ' | '.join(json.dumps(v) for v in values)
    plan = 'action' + ' ( " " action )?' * (steps - 1)
    return (f'root ::= "{{\\"{SCENE_KEY}\\":\\"" scene "\\",\\"{ACTION_KEY}\\":\\"" '
            f'plan "\\"}}"\nplan ::= {plan}\nscene ::= {one_of(scenes)}\naction ::= {one_of(choices)}\n')


def reply_parser(choices, steps=1):
    def parse(reply):
        answer = json.loads(reply['choices'][0]['message']['content'])
        scene, plan = answer[SCENE_KEY], answer[ACTION_KEY].split()
        if not 1 <= len(plan) <= steps or any(a not in choices for a in plan):
            raise ValueError(f'model chose {answer[ACTION_KEY]!r}')
        return dict(scene=scene, action=plan[0], plan=plan, raw=reply)
    return parse


JOINT = """{role} You control a team of {n} players on one screen and choose every player's inputs at once.
Return JSON: s is the scene, then one string per player (p1 to p{n}): its next inputs in order, space between.
Classify the scene as intro (movie or title), menu (text choices), select (character grid or file selection), ready
(loading or countdown), play (controllable with HUD), or other.
In play give each player 3 inputs, a short sequence of about 2.5 seconds: get near, hit, hit again, or move on.
Outside play give 1 input each.
Game: {game}. Inputs: {choices}.
Controls: {controls}
Players:
{players}"""


def encode_image(image, size=None, quality=85):
    """The picture as a JPEG data URL, at size if given."""
    if size and tuple(image.size) != tuple(size):
        image = image.resize(tuple(size))
    buffer = io.BytesIO()
    image.save(buffer, 'JPEG', quality=quality)
    return 'data:image/jpeg;base64,' + base64.b64encode(buffer.getvalue()).decode()


def joint_system_prompt(route, players):
    """Every word of it is the same all game, so one server slot keeps it cached."""
    roles = route['coop']['roles']
    text = JOINT.format(role=route.get('_profile', {}).get('system_role', 'Play the game from the screenshot.'),
                        n=players, game=route.get('title', route['game']),
                        choices=', '.join(route['controls']['buttons']), controls=route['controls']['prompts'][0],
                        players='\n'.join(f"p{p + 1}: {roles[p % len(roles)]['text']}" for p in range(players)))
    if route.get('rules'):
        text += '\n' + route['rules']
    return text + ('\nEvery player does something different and useful; never copy another player\'s sequence. '
                   'Never press START in play.')


APPROACH = ('LEFT', 'RIGHT', 'UP', 'DOWN', 'UP_LEFT', 'UP_RIGHT', 'DOWN_LEFT', 'DOWN_RIGHT', 'LEFT_X', 'RIGHT_X',
            'LEFT_B', 'RIGHT_B', 'A_B')     # a play plan's first beat moves or jumps in: no swinging at air on the spot


def joint_grammar(scenes, choices, players, beats, tags=()):
    """{"s":"play","p1":"X X RIGHT",...}: inputs unquoted inside one string per player, few fixed tokens. Without the
    keys (play|X X X|...) Lumine2 loses the roles and gives every player the same presses (measured 2026-12-15)."""
    plan = ' " " '.join((['approach'] + ['action'] * (beats - 1)) if beats > 1 else ['action'])
    approach = [c for c in choices if c in APPROACH] or choices
    body = ''.join(f' ",\\"p{p + 1}\\":\\"" {plan} "\\""' for p in range(players))
    if tags:
        body += ' ",\\"anomaly\\":\\"" tag "\\""'
    return (f'root ::= "{{\\"{SCENE_KEY}\\":\\"" scene "\\""{body} "}}"\n'
            + (f'tag ::= {" | ".join(json.dumps(v) for v in tags)}\n' if tags else '') +
            f'scene ::= {" | ".join(json.dumps(v) for v in scenes)}\n'
            + (f'approach ::= {" | ".join(json.dumps(v) for v in approach)}\n' if beats > 1 else '') +
            f'action ::= {" | ".join(json.dumps(v) for v in choices)}\n')


def build_joint_payload(image_url, route, system, text, players, beats, slot=0, scenes=None, seed=42,
                        temperature=0.4, tags=()):
    """scenes narrows what s may be: a caller that can see the HUD passes ['play']."""
    scenes, choices = scenes or route.get('scenes', SCENES), route['controls']['buttons']
    content = [dict(type='image_url', image_url=dict(url=image_url)), dict(type='text', text=text)]
    return dict(model='lumine2-en', stream=False, temperature=temperature, seed=seed, max_tokens=16 + 8 * players * beats,
                chat_template_kwargs=dict(enable_thinking=False), cache_prompt=True, id_slot=slot,
                messages=[dict(role='system', content=system), dict(role='user', content=content)],
                grammar=joint_grammar(scenes, choices, players, beats, tags))


def joint_parser(choices, players, beats, tags=()):
    def parse(reply):
        answer = json.loads(reply['choices'][0]['message']['content'])
        plans = [answer[f'p{p + 1}'].split() for p in range(players)]
        if any(len(plan) != beats or any(a not in choices for a in plan) for plan in plans):
            raise ValueError(f'model chose {plans!r}')
        if tags and answer['anomaly'] not in tags:
            raise ValueError('invalid anomaly tag')
        return dict(scene=answer[SCENE_KEY], plans=plans, timings=reply.get('timings'), usage=reply.get('usage'),
                    **({'anomaly': answer['anomaly']} if tags else {}))
    return parse


def hold_for(action, scene, route=None):
    """Directions in play are held long enough to turn and walk in 3D, in menus one clean step; the camera pans
    briefly. A guide's hold.buttons, hold.move and hold.camera override these."""
    hold = (route or {}).get('_profile', {}).get('hold', {})
    if action in hold.get('buttons', {}):
        return float(hold['buttons'][action])
    if action.startswith('CAM_'):
        return float(hold.get('camera', 0.25))
    if action in DIRECTIONS:
        return float(hold.get('move', hold.get('play', 0.45)) if scene == 'play' else hold.get('menu', 0.15))
    return hold_for_profile(action, scene, route)


class Session:
    """slot pins this window to one server slot; macro is the most inputs a play decision may plan (1 is one
    button a call). With lookahead the next call is asked while a plan's last input still plays."""

    def __init__(self, name, window, route, pool, freezer=None, guard=True, pair_gap=PAIR_GAP, settle=0.15,
                 max_skips=12, clock=time.perf_counter, out=None, slot=None, macro=None, lookahead=True,
                 camera=False, watch=None):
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
        self.pause = getattr(window, "pause", time.sleep)
        self.wall_start = time.perf_counter()
        self.clock = clock
        self.start = clock()
        self.history = []
        self.skips = 0
        self.skipped = []
        self.ready = 0.0        # older captures were judged already or predate the last input
        self.slot = slot
        self.macro = MACRO if macro is None else max(1, min(3, int(macro)))
        self.lookahead = lookahead and freezer is None and self.macro > 1    # a frozen game cannot run a tail
        self.executor = ThreadPoolExecutor(1, thread_name_prefix=f'{name}-ahead') if self.lookahead else None
        self.ahead = None
        self.camera = camera
        self.watch = watch
        self.play_turns = 0
        self.released = None
        self.last_thumb = None
        self.stats = dict(lookahead_hits=0, lookahead_skips=0, camera_nudges=0, recoveries=0)

    def _grab(self, lost_after, since=None):
        deadline = time.perf_counter() + lost_after
        while True:
            try:
                return self.window.grab(since)
            except RuntimeError:
                if time.perf_counter() >= deadline or not self.window.alive():
                    raise
                time.sleep(.12)

    def _send(self, record, lost_after):
        deadline = time.perf_counter() + lost_after
        while self.window.alive():
            record['sent'] = self.clock() - self.start
            try:
                self.window.send(record['action'], record['hold'])
                return
            except RuntimeError:
                if time.perf_counter() >= deadline:
                    raise
                time.sleep(.12)
        record.update(sent=self.clock() - self.start, skipped='exit')

    def _look(self, lost_after):
        """A fresh pair of captures and the model's answer for it, or None if frozen or in a transition."""
        first = self._grab(lost_after, self.ready)
        if first is None:
            return None
        taken = first.info.get('taken', time.perf_counter())
        self.pause(max(0.0, taken + self.pair_gap - self.clock()))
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
        steps = self.macro if scene == 'play' else 1
        path = self.out / f'd{index:03}.png' if self.out is not None else None
        payload = build_payload(image, self.route, prompt, path, self.slot, steps, self.macro)
        described.update(card=card, choices=list(choices))
        if path is not None:
            described['decision_frame'] = path.name
        with self.window.think(self.freezer):     # live gameplay waits least
            answer, info = self.pool.ask(self.name, payload, reply_parser(choices, steps), int(scene != 'play'))
        # The game is running again from here, before any input goes out.
        return dict(answer=answer, info=info, payload=payload, prompt=prompt, before=before, first=first,
                    found=found, skipped=skipped, described=described, index=index, steps=steps)

    def _assist(self, scene, index, effect, choices):
        """A stall recovery in front of the plan and a periodic camera nudge after it."""
        keys = self.route.get('_profile', {}).get('keys', {})
        usable = lambda a: a in choices or (a.startswith('CAM_') and a in keys)   # noqa: E731
        front, back, notes = [], [], {}
        kind = self.watch.judge_turn(index, scene, effect, self.clock() - self.start) if self.watch else None
        if kind:
            last = ' '.join(self.history[-1].get('plan', [])) if self.history else ''
            action = {'turn': 'RIGHT' if 'LEFT' in last else 'LEFT', 'B': 'B', 'camera': 'CAM_RIGHT'}[kind]
            if usable(action):
                front.append(action)
                notes['recovery'] = action
                self.stats['recoveries'] += 1
        if self.camera and scene == 'play':
            self.play_turns += 1
            nudge = 'CAM_LEFT' if self.play_turns % 8 else 'CAM_RIGHT'
            if self.play_turns % 4 == 0 and usable(nudge):
                back.append(nudge)
                notes['camera'] = nudge
                self.stats['camera_nudges'] += 1
        return front, back, notes

    def step(self, lost_after=15.0):
        """One decision and its short plan, or None if frozen or in a transition."""
        ahead, self.ahead = self.ahead, None
        look = ahead.result() if ahead else self._look(lost_after)
        if ahead:
            self.stats['lookahead_hits' if look else 'lookahead_skips'] += 1
        if look is None:
            return None
        answer, before, choices = look['answer'], look['before'], self.route['controls']['buttons']
        scene, plan, overridden = answer['scene'], list(answer['plan']), False
        if scene != 'play':
            plan = plan[:1]
        if self.guard:
            plan[0], overridden = self.guard.enforce(plan[0], choices)
        effect = round(changed_pct(self.last_thumb, before), 2) if self.last_thumb is not None else None
        self.last_thumb = before
        front, back, notes = self._assist(scene, look['index'], effect, choices)
        plan = front + plan + back
        holds = [hold_for(a, scene, self.route) for a in plan]
        record = dict(scene=scene, action=plan[0], plan=plan, vlm_action=answer['action'], vlm_plan=answer['plan'],
                      nudged=overridden, taboo=sorted(self.guard.taboo) if self.guard else [],
                      loops=[kind for kind, _ in look['found']], skipped_frames=look['skipped'],
                      prompt=look['prompt'], system_prompt=look['payload']['messages'][0]['content'],
                      raw=answer['raw'], source='lumine', i=look['index'], hold=holds[0], slot=self.slot,
                      steps_allowed=look['steps'], prefetched=bool(ahead), effect_pct=effect,
                      idle_ms=round((self.clock() - self.released) * 1000) if self.released is not None else None,
                      **notes, **look['info'], **look['described'])
        self.history.append(record)
        sent = []
        for k, (action, hold) in enumerate(zip(plan, holds)):
            if self.lookahead and k and k == len(plan) - 1:
                self.ready = time.perf_counter()
                self.ahead = self.executor.submit(self._look, lost_after)     # think while the tail plays
            one = dict(action=action, hold=hold)
            self._send(one, lost_after)
            sent.append(one)
            if self.watch:
                self.watch.note_input(one['sent'], scene)
            if 'skipped' in one:
                record['skipped'] = one['skipped']
                break
            if k == 0 and self.guard:
                self.guard.record(plan[0], before)
        record.update(sent=sent[0]['sent'], steps=sent)
        self.released = self.clock()
        record['released'] = self.released - self.start
        if self.ahead is None:
            self.ready = time.perf_counter() + self.settle
        if self.guard and len(self.guard.history) > 1:
            record['previous_change_pct'] = round(self.guard.history[-2]['change'], 2)
        record['screen_change_pct'] = round(changed_pct(thumb(look['first']), before), 2)
        return record

    def run(self, max_decisions=45, max_seconds=120, emit=None, lost_after=15.0, stop=None):
        try:
            while len(self.history) < max_decisions and self.clock() - self.start < max_seconds:
                if time.perf_counter() - self.wall_start >= max_seconds or not self.window.alive() or (stop and stop()):
                    break
                record = self.step(lost_after)
                if record is None:
                    self.pause(self.pair_gap)
                    continue
                if emit:
                    emit(record)
                if self.ahead is None:      # a prefetched answer is already on its way: no idle settle
                    self.pause(self.settle)
        finally:
            self.close()
        return self.history

    def close(self):
        """Lets an unused lookahead call finish (the pool's deadline bounds it) and drops its answer."""
        if self.executor:
            if self.ahead is not None:
                self.ahead.cancel()
                self.ahead = None
            self.executor.shutdown(wait=True)
