"""Screen-state, stall and hang watch for a black-box run, and the run's report: summary.json, timeline_collage.png
and the self-map that lets Trial 2 replay the way into play with no VLM call. No video.
Nearest existing: tools/qa/level_collage.py - keyframes of a stepped port by vertical blank; this one picks the
black-box run's decision and evidence frames by wall-clock time. blackbox_coop.py writes its own summary.
"""
import json
import threading
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw

from cycle_guard import changed_pct, thumb

PHASES = ['intro', 'menu', 'select', 'ready', 'play']   # the furthest reached is the highest
STILL_PCT = 0.3          # less than this between evidence frames is a still picture
MOVING_PCT = 5.0         # more than this without play is a cutscene or an attract loop
HANG_S = 10.0            # still this long while inputs go in: a frozen window
FLAT_BITS = 1.5          # luma entropy below this is a blank or flat screen
STALL_PCT = 1.0          # a play input that changes less than this did nothing
STALL_TURNS = 3          # this many in a row is a stall
RECOVERY = ('turn', 'B', 'camera')
TILE, LABEL, TITLE = (240, 180), 16, 24
KEYFRAMES = (15, 20, 24)     # at least, aimed for, at most
LIMIT_BYTES = 5 * 1024 * 1024


def entropy(t):
    counts = np.bincount((np.clip(t, 0, 255) // 8).ravel().astype(np.int64), minlength=32)
    p = counts[counts > 0] / counts.sum()
    return float(-(p * np.log2(p)).sum())


def kind_of(luma, bits, delta, scene, hung):
    """title, menu, cutscene, play, frozen, black or flat, from the picture and the model's last scene."""
    if hung:
        return 'frozen'
    if luma < 12:
        return 'black'
    if bits < FLAT_BITS:
        return 'flat'
    if scene == 'play':
        return 'play'
    moving = delta is not None and delta > MOVING_PCT
    if scene in (None, 'intro'):
        return 'cutscene' if moving else 'title'
    return 'cutscene' if moving and scene in ('ready', 'other') else 'menu'


class ScreenWatch:
    """Fed by the evidence recorder (about 4 frames a second) and by the session's inputs. Thread-safe."""

    def __init__(self, hang_s=None):
        self.lock = threading.Lock()
        self.hang_s = HANG_S if hang_s is None else hang_s
        self.previous = None
        self.still_since = self.flat_since = None
        self.inputs_still = 0
        self.scene = None
        self.hung = False
        self.flat_turns = self.recoveries = 0
        self.events = []
        self.seconds = {}           # screen kind -> seconds seen
        self.last_t = None
        self.kind = None
        self.hang = None
        self.flat_open = False

    def event(self, kind, **data):
        self.events.append(dict(kind=kind, **{k: round(v, 2) if isinstance(v, float) else v
                                              for k, v in data.items()}))
        return self.events[-1]

    def observe(self, image, t):
        small = thumb(image)
        luma, bits = float(small.mean()), entropy(small)
        with self.lock:
            delta = changed_pct(self.previous, small) if self.previous is not None else None
            self.previous = small
            if delta is None or delta >= STILL_PCT:
                self._end_still(t)
            elif self.still_since is None:
                self.still_since, self.inputs_still = t, 0
            still_s = t - self.still_since if self.still_since is not None else 0.0
            if still_s >= self.hang_s and self.inputs_still >= 2 and not self.hung:
                self.hung = True
                self.hang = self.event('hang', t=self.still_since, inputs=self.inputs_still, scene=self.scene)
            if bits < FLAT_BITS:
                self.flat_since = t if self.flat_since is None else self.flat_since
                if t - self.flat_since >= self.hang_s / 2 and not self.flat_open:
                    self.flat_open = True
                    self.event('low_entropy', t=self.flat_since, bits=bits, luma=luma, scene=self.scene)
            else:
                self.flat_since, self.flat_open = None, False
            self.kind = kind_of(luma, bits, delta, self.scene, self.hung)
            if self.last_t is not None:
                self.seconds[self.kind] = self.seconds.get(self.kind, 0.0) + t - self.last_t
            self.last_t = t
            return dict(kind=self.kind, delta=delta, luma=round(luma, 1), entropy=round(bits, 2))

    def _end_still(self, t):
        if self.hung:
            self.hang['seconds'] = round(t - self.still_since, 2)
        self.still_since, self.hung = None, False

    def note_input(self, t, scene):
        with self.lock:
            self.scene = scene
            if self.still_since is not None:
                self.inputs_still += 1

    def judge_turn(self, turn, scene, effect, t=0.0):
        """Counts play inputs that changed nothing. On a stall or a frozen picture it records the event and
        returns the next recovery to try (an alternate turn, B, a camera pan); otherwise None."""
        with self.lock:
            hung = self.hung and scene == 'play'
            if not hung and (scene != 'play' or effect is None or effect >= STALL_PCT):
                self.flat_turns = 0
                return None
            self.flat_turns += 1
            if not hung and self.flat_turns < STALL_TURNS:
                return None
            self.flat_turns = 0
            kind = RECOVERY[self.recoveries % len(RECOVERY)]
            self.recoveries += 1
            self.event('stall', t=float(t), turn=turn, effect_pct=effect if effect is not None else -1.0, hung=hung,
                       recovery=kind)
            return kind


def percentiles(values):
    values = sorted(v for v in values if v is not None)
    if not values:
        return dict(p50=None, p95=None, max=None, n=0)
    pick = lambda q: values[min(len(values) - 1, int(round(q * (len(values) - 1))))]
    return dict(p50=round(pick(.5)), p95=round(pick(.95)), max=round(values[-1]), n=len(values))


def furthest_phase(history):
    reached = [PHASES.index(r['scene']) for r in history if r.get('scene') in PHASES]
    return PHASES[max(reached)] if reached else None


def distill_self_map(game, label, history, stepped=False):
    """The inputs from cold boot to the first decision that saw play, in the replay format blackbox_run reads."""
    first = next((k for k, r in enumerate(history) if r.get('scene') == 'play'), None)
    used = history if first is None else history[:first]
    inputs = [dict(action=s['action'], hold=s['hold'], replay_s=round(s['sent'], 3), origin=r['i'])
              for r in used for s in r.get('steps', [r]) if 'sent' in s and 'skipped' not in s]
    settle = 1.0
    timing = {}
    if stepped and first is not None:
        timing["gate_s"] = history[first]["sent"]
        end = inputs[-1]['replay_s'] + inputs[-1]['hold'] if inputs else 0
        settle = max(0, history[first]['sent'] - end)
    elif first is not None and inputs:
        last = inputs[-1]
        settle = min(5.0, max(.3, history[first]['sent'] - last['replay_s'] - last['hold']))
    return dict(game=game, trial=label, reached_play=first is not None, phase=furthest_phase(used + history[:1]),
                vlm_calls_spent=len(used), inputs=inputs, settle_s=round(settle, 2), **timing)


def _frames(out):
    path = out / 'frames.jsonl'
    if not path.is_file():
        return []
    rows = [json.loads(line) for line in path.read_text().splitlines() if line.strip()]
    return [(r['s'], out / r['frame']) for r in rows if (out / r['frame']).is_file()]


def _pick(history, events, frames, out):
    """Edges and events first, then decisions spread evenly, topped up from evidence frames."""
    low, aim, high = KEYFRAMES
    nearest = lambda t: min(frames, key=lambda f: abs(f[0] - t))[1] if frames else None
    chosen = []
    if frames:
        chosen += [(frames[0][0], frames[0][1], 'start', 3), (frames[-1][0], frames[-1][1], 'end', 3)]
    for e in events[:8]:
        t = e.get('t', 0.0)
        if nearest(t):
            chosen.append((t, nearest(t), f"{e['kind']}" + (f" -> {e['recovery']}" if 'recovery' in e else ''), 2))
    decided = [(r['sent'], out / r['decision_frame'], f"t{r['i']} {' '.join(r.get('plan', [r['action']]))}", 1)
               for r in history if r.get('decision_frame') and (out / r['decision_frame']).is_file()]
    spare = [(t, p, f'{t:.1f}s', 0) for t, p in frames]
    for pool in (decided, spare):
        want = (aim if pool is decided else low) - len(chosen)
        if want > 0 and pool:
            step = max(1, len(pool) / want)
            chosen += [pool[int(k * step)] for k in range(min(want, len(pool)))]
    chosen.sort(key=lambda c: (c[0], -c[3]))
    while len(chosen) > high:                 # drop the least important, never the edges
        inner = range(1, len(chosen) - 1)
        del chosen[min(inner, key=lambda k: (chosen[k][3], chosen[k + 1][0] - chosen[k - 1][0]))]
    return chosen


def write_collage(path, history, events, out, title=''):
    """A compact labelled sheet of 15-24 keyframes; returns (frame count, bytes)."""
    chosen = _pick(history, events, _frames(out), out)
    if not chosen:
        return 0, 0
    columns = 6 if len(chosen) > 16 else 4
    rows = (len(chosen) + columns - 1) // columns
    w, h = TILE
    sheet = Image.new('RGB', (w * columns, TITLE + (h + LABEL) * rows), (18, 18, 24))
    draw = ImageDraw.Draw(sheet)
    draw.text((6, 6), title[:160], fill=(255, 255, 255))
    for k, (t, frame, label, priority) in enumerate(chosen):
        x, y = (k % columns) * w, TITLE + (k // columns) * (h + LABEL)
        with Image.open(frame) as image:
            sheet.paste(image.convert('RGB').resize(TILE), (x, y))
        colour = (255, 140, 120) if priority == 2 else (200, 200, 140)
        draw.text((x + 3, y + h + 2), f'{int(t // 60)}:{t % 60:04.1f} {label}'[:40], fill=colour)
    sheet.save(path, optimize=True)
    while Path(path).stat().st_size > LIMIT_BYTES:
        sheet = sheet.resize((sheet.width * 3 // 4, sheet.height * 3 // 4))
        sheet.save(path, optimize=True)
    return len(chosen), Path(path).stat().st_size


def status_of(meta):
    if meta.get('exception'):
        return 'exception'
    code = meta.get('exit_before_close')
    if code not in (None, 0):
        return 'crashed'
    return 'exited' if code == 0 and not meta.get('attached') else 'ok'


def build_summary(meta, history, watch, stats, label):
    steps = [len(r.get('steps', [r])) for r in history]
    events = watch.events if watch else []
    of = lambda kind: [e for e in events if e['kind'] == kind]
    return dict(
        schema='blackbox-summary/1', label=label, game=meta.get('game'), console=meta.get('console'),
        trial=meta.get('trial'), status=status_of(meta), exception=bool(meta.get('exception')),
        exit_before_close=meta.get('exit_before_close'), exit_after_close=meta.get('exit_after_close'),
        duration_s=round(meta.get('duration', 0.0), 1), decisions=len(history), slot=meta.get('slot'),
        inputs_sent=sum(steps), macro=dict(max_steps=meta.get('macro'), mean_steps=round(sum(steps) / max(1, len(steps)), 2),
                                           multi_step=sum(s > 1 for s in steps), **{k: v for k, v in stats.items()
                                                                                    if k.startswith('lookahead')}),
        latency_ms=percentiles(r.get('latency_ms') for r in history),
        idle_ms=percentiles(r.get('idle_ms') for r in history),
        hangs=of('hang'), low_entropy=of('low_entropy'), stalls=of('stall'),
        recoveries=stats.get('recoveries', 0), camera_nudges=stats.get('camera_nudges', 0),
        loop_guard=dict(trips=sum(bool(r.get('loops')) for r in history), nudges=sum(bool(r.get('nudged')) for r in history)),
        skipped_frames=meta.get('skipped_frames', 0), furthest_phase=furthest_phase(history),
        screen_seconds={k: round(v, 1) for k, v in (watch.seconds if watch else {}).items()})


def write_reports(out, game, label, meta, history, watch, stats, save_game_map=False):
    """summary.json and timeline_collage.png in the run folder; on Trial 1 the self-map beside it."""
    out = Path(out)
    summary = build_summary(meta, history, watch, stats, label)
    if meta.get('trial') == 1 and history:
        mapping = distill_self_map(game, label, history, meta.get('transport') == 'step_ipc')
        names = [f'{label}_self_map.json'] + ([f'{game}_self_map.json'] if save_game_map and mapping['reached_play'] else [])
        for name in names:
            Path(name).write_text(json.dumps(mapping, indent=1))
        summary['self_map'] = dict(files=names, reached_play=mapping['reached_play'], inputs=len(mapping['inputs']))
    title = (f"{game} {label} trial {meta.get('trial')}: {summary['status']}, {len(history)} decisions, "
             f"furthest {summary['furthest_phase']}, p50 {summary['latency_ms']['p50']} ms")
    count, size = write_collage(out / 'timeline_collage.png', history, summary['hangs'] + summary['stalls']
                                + summary['low_entropy'], out, title)
    summary['collage'] = dict(file='timeline_collage.png', frames=count, bytes=size)
    (out / 'summary.json').write_text(json.dumps(summary, indent=1))
    return summary
