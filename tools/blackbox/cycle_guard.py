"""Detect repeated actions at returning screens and decision cards.
Nearest existing: tools/qa/cycle_guard.py - states with watched RAM for port explorers; this has pictures only.
"""
import hashlib

import numpy as np
from PIL import Image

THUMB = (96, 72)
PIXEL_DELTA = 16        # luma steps before a pixel counts as changed
STALL_PCT = 1.0         # an action that changes less than this did nothing
SAME_SCREEN_PCT = 2.0   # two frames this close are the same screen revisited
MOTION_PCT = 55.0       # more than this between two quick captures is a transition
FADE_LUMA = 12.0        # mean luma shift between two quick captures
TABOO_TURNS = 3
DARK_LUMA = 12          # luma below this is black
WIPE_SHARE = 0.90       # a frame this black is a wipe or a load, not worth a VLM call
DARK_SHARE = 0.85       # a frame this black matches anything, so it proves no revisit
HUD_TILES = 8           # still 12px tiles that make two frames the same HUD
CARD_TILES = 3          # still 6px tiles, only across visits with other cards between
TILE_PIXELS = 2         # changed pixels a still tile may hold
# Prefer a real input, reserving WAIT for the last fallback.
NUDGES = ['A', 'DOWN', 'RIGHT', 'B', 'UP', 'LEFT',
          'C_DOWN', 'C_RIGHT', 'C_UP', 'C_LEFT', 'START', 'WAIT']
FAMILIES = [['C_DOWN', 'C_RIGHT', 'C_UP', 'C_LEFT'], ['DOWN', 'RIGHT', 'UP', 'LEFT']]


def thumb(image):
    return np.asarray(image.convert('L').resize(THUMB, Image.Resampling.BILINEAR), dtype=np.int16)


def changed_pct(a, b):
    return float((np.abs(np.subtract(a, b, dtype=np.int16)) > PIXEL_DELTA).mean() * 100)


def dark(t, share):
    return bool((t < DARK_LUMA).mean() > share)


def frame_hash(t):
    return hashlib.sha256(t.tobytes()).hexdigest()[:16]


def transition(first, second, scene=None):
    """Why this pair of quick captures is not worth a VLM call, or None."""
    if dark(second, WIPE_SHARE):
        return 'black'
    if second.std() < 3:
        return 'flat'
    if abs(float(second.mean()) - float(first.mean())) > FADE_LUMA:
        return 'fade'
    # In gameplay the whole picture moves all the time, so motion alone is not a transition.
    if scene != 'play' and changed_pct(first, second) > MOTION_PCT:
        return 'motion'
    return None


def _tiles(t, size=12):
    return t.reshape(72 // size, size, 96 // size, size).transpose(0, 2, 1, 3)


def full_same(a, b):
    if dark(a, DARK_SHARE) or dark(b, DARK_SHARE):
        return False
    delta = np.abs(np.subtract(a, b, dtype=np.int16))
    return bool((delta > PIXEL_DELTA).mean() * 100 < SAME_SCREEN_PCT or
                (_tiles(delta).mean(axis=(2, 3)) < 4.0).sum() >= 44)


def _stationary(frames, size, need=HUD_TILES):
    tiles = np.stack([_tiles(f, size) for f in frames])
    # Each tile loses its own mean in each frame: a see-through HUD brightens and dims
    # with the scene behind it while its lettering stays put.
    centered = tiles - tiles.mean(axis=(3, 4), keepdims=True)
    # Range checks every pair, so different pixels cannot drift between visits.
    quiet = (np.ptp(centered, axis=0) > PIXEL_DELTA).sum(axis=(2, 3)) <= TILE_PIXELS
    contrast = tiles.std(axis=(3, 4)).min(axis=0) > 8.0     # measured on the raw tiles
    return bool((quiet & contrast).sum() >= need)


def hud_same(a, b, c=None):
    return _stationary((a, b) if c is None else (a, b, c), 12)


def culprit(steps):
    if any(step['action'] == 'START' for step in steps):
        return 'START'
    # max is stable, so the first decision wins equal fanout.
    return max(steps, key=lambda s: len(s['ctx'][1]))['action']


def _period(history, current, ctx):
    """Find two identical runs of decisions with at least one returning screen."""
    for p in range(2, min(8, len(history) // 2) + 1):
        left, right = history[-2*p:-p], history[-p:]
        if any(a['action'] != b['action'] or a['ctx'] != b['ctx']
               for a, b in zip(left, right)):
            continue
        if ctx != right[0]['ctx']:
            continue
        # A single repeated input during a movie is only a loop if a screen
        # really returns after a different screen (e.g. pause/resume).
        if all(s['action'] == right[0]['action'] for s in right):
            if (full_same(current, right[0]['thumb']) and not full_same(current, right[-1]['thumb'])
                    and (p == 2 or full_same(current, left[0]['thumb']))):
                return right
            continue
        # Without distinct cards, anchor on the last completed, visually
        # verified choice (the current frame has no recorded choice yet).
        if (all(s['ctx'] == ctx for s in right)
                and full_same(left[-1]['thumb'], right[-1]['thumb'])):
            return right[-1:] + right[:-1]
        if (full_same(current, right[0]['thumb']) or
                hud_same(left[0]['thumb'], right[0]['thumb'], current)):
            return right
        # The live phase may animate while another phase stays static.
        for index, (a, b) in enumerate(zip(left, right)):
            if full_same(a['thumb'], b['thumb']):
                return right[index:] + right[:index]
    return None


class CycleGuard:
    def __init__(self):
        self.history = []
        self.ctx_history = {}
        self.taboo = {}
        self.strikes = {}
        self.nudges = {}
        self.ctx = (None, ())
        self.turn = 0
        self.eligible = None

    def _strike(self, action):
        n = self.strikes.get(action, 0)
        self.strikes[action] = n + 1
        self.taboo[action] = TABOO_TURNS << min(n, 3)

    def observe(self, current, card_id=None, choices=None):
        """Observe once before asking. Only recorded, eligible turns spend a ban."""
        self.ctx = (card_id, tuple(choices or ()))
        self.eligible = self.ctx[1] if choices is not None else None
        if not self.history:
            return []
        self.history[-1]['change'] = changed_pct(self.history[-1]['thumb'], current)
        visits = self.ctx_history.get(self.ctx, [])
        kind, steps = 'loop', _period(self.history, current, self.ctx)
        if not steps and len(visits) >= 2 and visits[-2]['action'] == visits[-1]['action']:
            a, b = visits[-2:]
            frames = a['thumb'], b['thumb'], current
            separated = a['turn'] + 1 < b['turn'] and b['turn'] + 1 < self.turn
            same = full_same(frames[0], frames[1]) and full_same(frames[1], current)
            if separated:
                # A narrow HUD may straddle every 12px tile. Require all three
                # visits and intervening cards before considering quarter tiles.
                if same or hud_same(*frames) or _stationary(frames, 6, CARD_TILES):
                    steps = [s for s in self.history if s['turn'] >= b['turn']]
                    if steps[0] is not b:
                        steps.insert(0, b)
            elif same:
                kind, steps = 'stall', [b]
        if steps is None and len(visits) >= 4:
            # Skip animation cards even when their duration varies each lap.
            if visits[0]['turn'] != self.turn - len(visits):
                steps = _period(visits, current, self.ctx)
        if not steps:
            return []
        action = culprit(steps)
        if action in self.taboo:
            return []
        self._strike(action)
        return [(kind, [action])]

    def note(self):
        if not self.taboo:
            return ''
        names = ', '.join(sorted(self.taboo))
        return f' Avoid repeating {names}; try a different control.'

    def enforce(self, action, choices):
        """Return the legal input to send and whether it replaced the proposal."""
        if action not in self.taboo:
            return action, False
        family = next((f for f in FAMILIES if action in f), [])
        non_wait = [c for c in choices if c != 'WAIT']
        tail = ['WAIT'] if 'WAIT' in choices else []
        order = dict.fromkeys(family + [n for n in NUDGES if n != 'WAIT'] + non_wait + tail)
        allowed = [a for a in order if a in choices and a not in self.taboo]
        if not allowed:
            return action, False
        count = self.nudges.get(action, 0)
        self.nudges[action] = count + 1
        return allowed[count % len(allowed)], True

    def record(self, action, before, card_id=None, choices=None):
        if card_id is not None or choices is not None:
            self.ctx = (card_id, tuple(choices or ()))
            self.eligible = self.ctx[1] if choices is not None else None
        step = dict(action=action, thumb=before, hash=frame_hash(before),
                    change=100.0, ctx=self.ctx, turn=self.turn)
        self.turn += 1
        self.history.append(step)
        del self.history[:-24]
        visits = self.ctx_history.setdefault(self.ctx, [])
        visits.append(step)
        del visits[:-8]
        for name in list(self.taboo):
            if self.eligible is None or name in self.eligible:
                self.taboo[name] -= 1
                if not self.taboo[name]:
                    del self.taboo[name]
