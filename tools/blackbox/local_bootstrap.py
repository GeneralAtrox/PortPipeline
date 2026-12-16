"""Where a live session finds the game when the agents take over: main menu or mid-game, never a reboot.
Nearest existing: tools/blackbox/coop_macro.py's boot macros (boot_4p) - they press from power-on at fixed vertical
blanks; a live takeover starts wherever the human left the game, so this classifies the screen in a few ms and drives
the menus or the co-op join from there.
  classify_live(rgb, telemetry, hud_live, vlm_scene) -> 'intro' | 'menu' | 'select' | 'ready' | 'play'
  MenuDriver: 1P taps through the menus every 0.30 s while 2P..4P hold neutral; on the select or join screen each
  later seat joins in turn (START, RIGHT x (seat - 1), A) so every player gets a different character.
"""
import time

PHASES = ('intro', 'menu', 'select', 'ready', 'play')
PLAY_KEYS = ('hp', 'health', 'life', 'room', 'enemies', 'stage')
MENU_TAP_S = 0.30
JOIN_GAP_S = 0.45
DARK_LUMA = 14


def luma(rgb, step=97):
    """Mean luma of a sparse sample of an RGB24 frame."""
    if not rgb:
        return 0.0
    total = n = 0
    for i in range(0, len(rgb) - 2, 3 * step):
        total += (rgb[i] * 3 + rgb[i + 1] * 6 + rgb[i + 2]) // 10
        n += 1
    return total / max(n, 1)


def field_says_play(fields):
    """A port's scene_dump.json fields: a player with health, or an active room, is play."""
    for key, value in (fields or {}).items():
        k = key.lower()
        if isinstance(value, (int, float)) and value > 0 and any(w in k for w in PLAY_KEYS):
            if 'hp' in k or 'health' in k or 'life' in k or 'room' in k or 'enemies' in k:
                return True
    return False


def classify_live(rgb, telemetry, hud_live=0, vlm_scene=None):
    """The phase now, from the cheapest evidence first. Under 5 ms on a 320x180 frame."""
    telemetry = telemetry or {}
    if telemetry.get('coop_join') or (telemetry.get('state_flags', 0) & 0x200):
        return 'select'
    if field_says_play(telemetry.get('fields')) or hud_live >= 1:
        return 'play'
    if vlm_scene in PHASES:
        return vlm_scene
    return 'intro' if luma(rgb) < DARK_LUMA else 'menu'


class MenuDriver:
    """Menu and join presses for the seats while the phase is not play. Returns {seat: (inputs, hold_vb)}."""

    def __init__(self, players):
        self.players = players
        self.last_tap = 0.0
        self.taps = 0
        self.join = {}          # seat -> step index in its join sequence
        self.join_at = 0.0

    def sequence(self, seat):
        return [['START']] + [['RIGHT']] * seat + [['A']]

    def plan(self, phase, now=None, allow_start=(), live_seats=1):
        now = time.monotonic() if now is None else now
        out = {}
        if phase == 'play':
            for seat in sorted(allow_start):      # drop-in: one START for a seat the Director let in
                if 0 < seat < self.players and self.join.get(seat) is None:
                    self.join[seat] = 0
            return self._joins(now, out, drop_in=True)
        if phase in ('intro', 'menu', 'ready') and now - self.last_tap >= MENU_TAP_S:
            self.last_tap, self.taps = now, self.taps + 1
            out[0] = (['START'] if self.taps % 2 else ['A'], 8)
            for seat in range(1, self.players):
                out[seat] = ((), 1)
        if phase == 'select':
            for seat in range(1, self.players):
                self.join.setdefault(seat, 0)
            if now - self.last_tap >= MENU_TAP_S and not self._joining():
                self.last_tap = now
                out[0] = (['A'], 8)
        return self._joins(now, out)

    def _joining(self):
        return any(step is not None and step < len(self.sequence(seat)) for seat, step in self.join.items())

    def _joins(self, now, out, drop_in=False):
        """One join step at a time across seats, JOIN_GAP_S apart, so seats never pick the same slot together."""
        if now - self.join_at < JOIN_GAP_S:
            return out
        for seat in sorted(self.join):
            step = self.join[seat]
            if step is None:
                continue
            seq = self.sequence(seat) if not drop_in else [['START'], ['A']]
            if step >= len(seq):
                self.join[seat] = None
                continue
            out[seat] = (seq[step], 8)
            self.join[seat] = step + 1
            self.join_at = now
            break
        return out

    def done(self):
        return not self._joining()
