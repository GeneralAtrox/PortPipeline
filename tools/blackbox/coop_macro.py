"""Run one macro plan per player on a stepped game: each plan is a few beats, each beat one input turned into button
presses; the game runs in half-second slices and a CPU check may end the plan early.
Nearest existing: tools/blackbox/blackbox_coop.py - holds one input per decision; this plays a ~2.5 s sequence between
decisions, so the model is asked five times less often and combat still gets fresh button presses.

A menu plan is one beat: a short tap and a wait, for exact cursor control. The reflex looks at the picture after each
slice: a dark screen or a cut away from the HUD, a new Continue countdown (that player presses START at once) or a still picture ends the plan.
ahead() is called once, about lead blanks before the plan ends (never before the first slice), so the next decision
is made while the rest of the plan runs.
"""
from blackbox_step import CAMERA, HOST_BITS, IDLE, STICK, TRIGGERS, pad
from cycle_guard import changed_pct, dark, thumb

BEAT = 48                  # vertical blanks one play input lasts
SETTLE = 6                 # all released after a plan
TAP_BEAT = 36              # a menu input: a press, then time for the screen to react
TAP_HOLD = 6
SLICE = 30                 # the reflex looks this often
START_HOLD = 8
CUT_PCT = 55.0             # a wipe, a camera cut or a new screen
CUT_DARK = 0.85
STILL_PCT = 1.0            # two slices in a row this still: walked into a wall, or a screen waiting for input
HELD = set(STICK) | set(CAMERA) | TRIGGERS | {'LS' + d for d in STICK}


def buttons_for(route, action):
    actions = route.get('actions', {})
    if action in actions:
        buttons = actions[action]
        if action in CAMERA and buttons == action.split('_'):
            return [action]
        return buttons
    if action == 'WAIT':
        return []
    # A guide can omit the action table. Match --input's digital and analog movement.
    buttons = [action] if action in HOST_BITS else action.split('_')
    return buttons + ['LS' + b for b in buttons if b in STICK]


def lookahead(total, lead, latency_ms):
    # On slow endpoints reserve at least three slices, even if stepping slowed during a load.
    at = (total - max(1, lead)) // SLICE * SLICE
    if latency_ms >= 1200:
        at = min(at, total - 3 * SLICE)
    return max(SLICE, at)


def beat_events(buttons, offset, tap=False):
    """One input as (first blank, blank after the last, button) events from offset."""
    if tap:
        return [(offset, offset + TAP_HOLD, b) for b in buttons]
    held = [b for b in buttons if b in HELD]
    out = [(offset, offset + BEAT, b) for b in held]
    presses = [b for b in buttons if b not in HELD]
    if not presses:
        return out
    if 'A' in presses:                          # jump, and A_B: a jump with two kicks in the air
        out.append((offset, offset + 12, 'A'))
        for b in (x for x in presses if x != 'A'):
            out += [(offset + 8, offset + 18, b), (offset + 26, offset + 34, b)]
    elif presses == ['START']:
        out.append((offset, offset + START_HOLD, 'START'))
    else:                                       # punches, kicks, specials: three fresh presses, a combo
        for at in (0, 16, 32):
            out += [(offset + at, offset + at + 8, b) for b in presses]
    return out


def plan_events(route, plan, tap=False):
    """(events, length in blanks) of one player's plan."""
    events = []
    step = TAP_BEAT if tap else BEAT
    for i, action in enumerate(plan):
        events += beat_events(buttons_for(route, action), i * step, tap)
    return events, len(plan) * step


class Reflex:
    """Looks at the picture between slices. on_frame(image, vblank, reason) is told of every picture taken."""

    def __init__(self, hud, on_frame=None):
        self.hud, self.on_frame = hud, on_frame
        self.last = None
        self.still = 0

    def reset(self, image):
        self.last, self.still = thumb(image), 0

    def look(self, game, play):
        """(why to stop or None, players who must press START now)."""
        image = game.rgb()
        now = thumb(image)
        change = changed_pct(self.last, now) if self.last is not None else 100.0
        self.last = now
        starts = self.hud.new_countdowns(image)
        why = 'continue' if starts else None
        if not why and play:
            self.still = self.still + 1 if change < STILL_PCT else 0
            # Moving scenery and camera moves change most of the picture too, so a cut also needs the HUD gone.
            if dark(now, CUT_DARK) or (change > CUT_PCT and self.hud.hidden(image)):
                why = 'cut'
            elif self.still >= 2:
                why = 'still'
        if self.on_frame:
            self.on_frame(image, game.vblank, why)
        return why, starts


def run_plans(game, route, plans, reflex=None, tap=False, ahead=None, lead=SLICE, latency_ms=0, camera=None):
    """Play every player's plan together. Returns (why it ended early or None, blanks run)."""
    built = [plan_events(route, p, tap) for p in plans]
    total = max(length for _, length in built)
    if camera and not any(b in CAMERA for _, _, b in built[0][0]):
        built[0][0].append((0, 12, camera))     # brief P1 orbit alongside movement and attacks
    last = None                                  # the slice boundary where the next decision is asked for
    if ahead and not tap and total > SLICE:
        last = lookahead(total, lead, latency_ms)
    edges = sorted({e for events, _ in built for a, b, _ in events for e in (a, b)} | {total, last or total})
    begin, at = game.vblank, 0
    why, starts = None, set()

    def hold(t):
        return [pad(*[b for a, z, b in events if a <= t < z]) for events, _ in built]

    while at < total:
        check = (at // SLICE + 1) * SLICE
        upto = min(min((e for e in edges if e > at), default=total), check, total)
        game.pads(*hold(at))
        game.advance(upto - at)
        at = upto
        if reflex and at == check and at < total:
            why, starts = reflex.look(game, not tap)
            if why:
                break
        if at == last:
            ahead()
    if starts:                                   # those players press START now, the others carry on for a moment
        pads = hold(at)
        for p in starts:
            pads[p] = pad('START')
        game.pads(*pads)
        game.advance(START_HOLD)
    game.pads(*[IDLE] * len(plans))
    game.advance(SETTLE)
    return why, game.vblank - begin
