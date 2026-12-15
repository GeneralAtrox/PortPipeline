"""Notice that an explorer is going in circles, and say which action to leave alone for a while.
Nearest existing: tools/qa/vlm_steer.py - deflects a move it is told is bad; it remembers nothing.

A state is a 96x72 luma picture in 8x6 tiles, the watched RAM fields in coarse steps, and a context
(the route step). Two horizons: the last decisions, for loops of 1 to 8, and every visit to the
same state, for a choice that keeps coming back to it. When neither finds one, a narrow see-through
HUD is looked for in 6x6 tiles with their brightness taken off, on screens seen again after others.
An action is any hashable value of the form (kind, buttons, sticks), as vlm_steer.action_key makes.

Before each decision call observe(state): it returns the actions not to take there. After it call
record(action).
"""
import collections
import math
from pathlib import Path
import struct
import sys
import threading
from typing import NamedTuple
import zlib

import numpy as np

KIT_TOOLS = Path(__file__).resolve().parents[2] / "port" / "tools"
WIDTH, HEIGHT, TILE = 96, 72, 12
DELTA = 16  # luma steps before a pixel counts as changed
TILE_PIXELS = 4  # a tile with no more changed pixels than this is still: a blinking pixel is
HUD_STD, HUD_TILES = 8.0, 8  # this many still tiles with this much contrast are a HUD that stayed
FULL_TILES = 45  # of 48 still: the same whole screen
CARD_SIZE, CARD_TILES, CARD_PIXELS = 6, 3, 2  # the small-tile HUD: size, still tiles needed, changed pixels allowed
BLACK_LUMA, BLACK_SHARE, FLAT_STD = 12, .90, 3.0
PERIODS, CONTEXT_PERIODS, VISITS = 8, 4, 64
COOLDOWN, COOLDOWN_CAP = 3, 24  # eligible turns: 3, 6, 12, 24
STUCK_STRIKES, STUCK_MOVES = 2, 4  # since the last checkpoint: then step back
CONFIRM = 4  # vlm_steer.A
_decoder = threading.Lock()  # dpimg may build itself on first use


def pixels(path):
    """(height, width, 3) of a PNG. Unfiltered RGB (our frames) and RGBA (the port's) are read here,
    others through dpimg."""
    data = Path(path).read_bytes()
    if data[:8] == b"\x89PNG\r\n\x1a\n":
        w, h, depth, kind, _, _, interlace = struct.unpack_from(">2I5B", data, 16)
        channels = {2: 3, 6: 4}.get(kind)
        if depth == 8 and channels and not interlace:
            at, packed = 8, []
            while at < len(data):
                size = struct.unpack_from(">I", data, at)[0]
                if data[at+4:at+8] == b"IDAT":
                    packed.append(data[at+8:at+8+size])
                at += size + 12
            rows = np.frombuffer(zlib.decompress(b"".join(packed)), np.uint8).reshape(h, 1 + channels*w)
            if not rows[:, 0].any():
                return rows[:, 1:].reshape(h, w, channels)[..., :3]
    with _decoder:
        if str(KIT_TOOLS) not in sys.path:
            sys.path.append(str(KIT_TOOLS))
        from dpimg import Image
        return np.asarray(Image.open(path))[..., :3]


def thumbnail(path):
    """The frame as 96x72 luma, each cell the mean of the pixels it covers."""
    luma = pixels(path) @ np.array([.299, .587, .114])
    height, width = luma.shape
    ys, xs = np.arange(HEIGHT) * height // HEIGHT, np.arange(WIDTH) * width // WIDTH
    sums = np.add.reduceat(np.add.reduceat(luma, ys, axis=0), xs, axis=1)
    cells = np.outer(np.diff(ys, append=height), np.diff(xs, append=width))
    return np.rint(sums / cells).astype(np.int16)


def is_blank(thumb):
    """A black or single-colour frame: a fade or a load, nothing to decide on."""
    return bool((thumb < BLACK_LUMA).mean() > BLACK_SHARE or thumb.std() < FLAT_STD)


def _tiles(a):
    return a.reshape(HEIGHT // TILE, TILE, WIDTH // TILE, TILE)


def ram_key(ram, quantum):
    """The watched fields, floats in steps of quantum so that standing still reads as equal."""
    def cell(v):
        if not isinstance(v, float):
            return v
        return math.floor(v / (quantum or 1) + .5) if math.isfinite(v) else repr(v)
    return tuple((k, cell(v)) for k, v in sorted(ram.items()))


class Signature(NamedTuple):
    thumb: np.ndarray
    ram: object  # ram_key(), or None when nothing is watched
    context: object
    hud: bool  # a still HUD alone may mean the same place (the world behind it may move)
    busy: np.ndarray  # tiles with contrast


def signature(thumb, ram=None, context=None, hud=False):
    return Signature(thumb, ram, context, hud, _tiles(thumb).std(axis=(1, 3)) > HUD_STD)


def _still(a, b):
    return (_tiles(np.abs(a.thumb - b.thumb) > DELTA).sum(axis=(1, 3))) <= TILE_PIXELS


def full_same(a, b):
    return bool(_still(a, b).sum() >= FULL_TILES)


def hud_same(a, b):
    return bool((_still(a, b) & a.busy & b.busy).sum() >= HUD_TILES)


def same(a, b):
    """Watched RAM that differs always means another state, whatever the picture says."""
    if a.context != b.context or (a.ram is not None and b.ram is not None and a.ram != b.ram):
        return False
    return full_same(a, b) or (a.hud and b.hud and hud_same(a, b))


def _small_tiles(a):
    return a.reshape(HEIGHT // CARD_SIZE, CARD_SIZE, WIDTH // CARD_SIZE, CARD_SIZE).transpose(0, 2, 1, 3)


def card_same(*states):
    """One HUD across all of these, in 6x6 tiles that each lose their own mean in each frame: see-through
    lettering brightens and dims with the scene behind it but stays put. Only where a HUD may name a place."""
    first = states[0]
    if not first.hud or any(s.context != first.context or (s.ram is not None and first.ram is not None
                                                          and s.ram != first.ram) for s in states[1:]):
        return False
    tiles = np.stack([_small_tiles(s.thumb) for s in states])
    centered = tiles - tiles.mean(axis=(3, 4), keepdims=True)
    # the range checks every pair, so different pixels cannot drift from one visit to the next
    quiet = (np.ptp(centered, axis=0) > DELTA).sum(axis=(2, 3)) <= CARD_PIXELS
    busy = tiles.std(axis=(3, 4)).min(axis=0) > HUD_STD
    return bool((quiet & busy).sum() >= CARD_TILES)


class _Taboo:
    def __init__(self, state, action):
        self.state, self.action, self.left, self.strikes = state, action, 0, 0
        self.card = False  # found by the small-tile HUD, so it applies by that too


class CycleGuard:
    def __init__(self):
        self.path = collections.deque(maxlen=2 * PERIODS)  # (state, action), this unbroken run
        self.visits = collections.deque(maxlen=VISITS)  # (state, action), ever
        self.taboos, self.active, self.state = [], [], None
        self.progress()

    def progress(self):
        """A checkpoint or a new step was reached. Cooldowns are kept."""
        self.strikes, self.deflected = 0, set()

    def rewind(self):
        """A checkpoint was loaded: the last decisions no longer lead here."""
        self.path.clear()
        self.active, self.state = [], None
        self.progress()

    def stuck(self):
        """Deflecting has not helped since the last checkpoint."""
        return self.strikes >= STUCK_STRIKES and len(self.deflected) >= STUCK_MOVES

    def observe(self, state):
        """The set of actions not to take from state, after looking for a new loop."""
        self.state = state
        loops = [loop for loop in (self._path_loop(state), self._visit_loop(state)) if loop]
        for loop in loops:
            self._strike(*self._culprit(loop))
        if not loops:
            choice = self._card_loop(state)
            if choice:
                self._strike(state, choice, card=True)
        self.active = [t for t in self.taboos
                       if t.left and (same(t.state, state) or (t.card and card_same(t.state, state)))]
        return {t.action for t in self.active}

    def record(self, action):
        """The action taken from the observed state. A cooldown only runs down on turns it applied."""
        if self.state is None:
            return
        for taboo in self.active:
            taboo.left -= 1
        if self.active:
            self.deflected.add(action)
        self.path.append((self.state, action))
        self.visits.append((self.state, action))
        self.active, self.state = [], None

    def _path_loop(self, state):
        """The shortest period whose actions and states both came round twice, newest period only."""
        path = list(self.path)
        for p in range(1, min(PERIODS, len(path) // 2) + 1):
            last, before = path[-p:], path[-2*p:-p]
            if ([a for _, a in last] == [a for _, a in before] and same(state, last[0][0])
                    and same(last[0][0], before[0][0])
                    and all(same(x[0], y[0]) for x, y in zip(last[1:], before[1:]))):
                return last

    def _visit_loop(self, state):
        """The choices made from this same state, however long ago, repeating with a short period."""
        chosen = [a for s, a in self.visits if same(s, state)]
        for q in range(1, CONTEXT_PERIODS + 1):
            if len(chosen) >= 2*q and chosen[-q:] == chosen[-2*q:-q]:
                return [(state, a) for a in chosen[-q:]]

    def _card_loop(self, state):
        """The choice made on both of the last two visits to this card, other screens between them and since."""
        visits = list(self.visits)
        seen = [i for i, (s, _) in enumerate(visits) if card_same(s, state)][-2:]
        if len(seen) < 2:
            return None
        (first, a), (second, b) = visits[seen[0]], visits[seen[1]]
        apart = seen[0] + 1 < seen[1] < len(visits) - 1
        if apart and a == b and card_same(first, second, state):
            return b

    def _culprit(self, loop):
        """Blame the choice at the widest branch; else the rarest in the loop; else not the confirm."""
        def fanout(state):
            return len({a for s, a in self.visits if same(s, state)})
        count = collections.Counter(a for _, a in loop)
        return min(loop, key=lambda pair: (-fanout(pair[0]), count[pair[1]], bool(pair[1][1] & CONFIRM)))

    def _strike(self, state, action, card=False):
        taboo = next((t for t in self.taboos if t.action == action and
                      (same(t.state, state) or (card and card_same(t.state, state)))), None)
        if taboo is None:
            taboo = _Taboo(state, action)
            self.taboos.append(taboo)
            del self.taboos[:-VISITS]
        taboo.card = taboo.card or card
        if not taboo.left:  # still cooling down is the same strike
            taboo.strikes += 1
            taboo.left = min(COOLDOWN_CAP, COOLDOWN * 2 ** (taboo.strikes - 1))
            self.strikes += 1
