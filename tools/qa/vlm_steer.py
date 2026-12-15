"""Case 3A controllers. Input is perception plus RAM-derived motion flags.
Nearest existing: port/tools/automap.py - maps menus from boot, without analog steering.

A move is one or more (frames, buttons, x, y) HostPad pulses. Negative y is up.
Keep the returned moves in history, truncating it when a checkpoint is loaded.
The ten profiles are fixed variations of the nav3d controller, so parallel sessions given
the same perception try different inputs. Everything here is deterministic.
"""
from typing import NamedTuple

A = 4
DPAD = {"up": 16, "down": 32, "left": 64, "right": 128}
# Sideways strength of a recovery, by consecutive retry of one checkpoint (1st, 2nd, ...).
RECOVERY = (0.8, 0.8, 1.0, 1.0, 0.5, 0.5)
# (added error, jump toggled): tried in turn while the move is one already known to fail.
DEFLECT = ((0, False), (.35, False), (-.35, False), (.7, False), (-.7, False), (0, True), (.35, True), (-.35, True))


class Pulse(NamedTuple):
    frames: int
    buttons: int = 0
    x: int = 0
    y: int = 0


class Move(NamedTuple):
    target: str
    pulses: tuple[Pulse, ...]


class SteerProfile(NamedTuple):
    name: str
    gain: float = 1.0      # on the horizontal error
    bias: float = 0.0      # added to it: a standing carve
    frames: int = 10
    near: int = 8          # frames in the final approach
    jump: str = "model"    # "model": as perceived; "early": and whenever the goal is ahead;
    #                        "hop": every move; "blocked": and when blocked
    flank: int = 0         # -1 left, 1 right: sidestep before walking straight
    pan: bool = False      # turn towards an off-centre goal, then walk straight


PROFILES = (
    SteerProfile("canonical"),
    SteerProfile("fine_align", gain=.5, frames=6, near=4),
    SteerProfile("carve_right", bias=.35),
    SteerProfile("carve_left", bias=-.35),
    SteerProfile("early_long_jump", frames=16, near=10, jump="early"),
    SteerProfile("micro_step_hop", gain=.75, frames=5, near=4, jump="hop"),
    SteerProfile("flank_left", flank=-1),
    SteerProfile("flank_right", flank=1),
    SteerProfile("pan_scout", pan=True),
    SteerProfile("sprint_hurdle", gain=1.1, frames=18, near=10, jump="blocked"),
)


def action_key(move):
    """What a move does whatever its timing: the buttons it presses and each stick position in turn."""
    buttons, sticks = 0, []
    for pulse in move.pulses:
        buttons |= pulse.buttons
        if not sticks or sticks[-1] != (pulse.x, pulse.y):
            sticks.append((pulse.x, pulse.y))
    return "move", buttons, tuple(sticks)


def _banned(move, taboo):
    """taboo holds exact pulse tuples (a move that failed) or action keys (a move that loops)."""
    return move.pulses in taboo or action_key(move) in taboo


def sweep(history):
    """Sweep toward the last sighting, then alternate widening arcs."""
    side, misses = 1, 0
    for move in reversed(history):
        if move.target == "not_visible":
            misses += 1
        elif move.target in ("left", "right"):
            side = -1 if move.target == "left" else 1
            break
        else:
            break
    width = 2
    while misses >= width:
        misses -= width
        width = min(8, width + 2)
        side = -side
    return side


def _forward(x):
    return -round((128**2 - x**2)**0.5)


def steer_nav3d(target, blocked, jump, stuck, history, *, near=False, profile=PROFILES[0], retry=0, taboo=()):
    """Steer proportionally to horizontal error, with a shorter final approach.

    A normalized [-1,1] error or a screen direction is accepted. A stalled approach gets a
    lateral correction even if the same answer repeats, and the 2nd, 4th... consecutive
    retry of a checkpoint corrects to the other side. taboo holds what already failed or loops
    from here; the move is deflected away from it, and waits when every deflection is taboo.
    """
    if isinstance(target, str):
        error = {"left": -1, "center": 0, "right": 1, "not_visible": 0}[target]
    elif type(target) in (int, float) and -1 <= target <= 1:
        error = target
    else:
        raise ValueError("invalid target")
    flip = -1 if retry >= 2 and retry % 2 == 0 else 1
    pressed = bool(history) and bool(history[-1].pulses[-1].buttons & A)
    frames = profile.near if near else profile.frames

    def build(shift, toggle):
        if target == "not_visible":
            side = sweep(history) * (-flip if stuck else 1)
            if shift:
                side = 1 if shift > 0 else -1
            return Move(target, (Pulse(16 if profile.pan else 8, 0, side * 100, 0),))
        turn, hop = error, bool(jump)
        if stuck:
            last_x = history[-1].pulses[-1].x if history else 0
            if not turn:
                strength = RECOVERY[(max(retry, 1) - 1) % len(RECOVERY)]
                turn = -strength if last_x >= 0 else strength
            turn *= flip
            hop = True
        elif blocked and not turn:
            turn = .55 * (profile.flank or sweep(history))
        hop = (hop or profile.jump == "hop" or (profile.jump == "blocked" and blocked)
               or (profile.jump == "early" and not turn and not near)) != toggle
        turn = max(-1, min(1, turn * profile.gain + profile.bias + shift))
        x = round(turn * (96 if blocked else 88))
        buttons = A if hop else 0
        half = min(4, frames - 1)
        if profile.pan and turn and not stuck:
            body = [Pulse(half, 0, x, 0), Pulse(frames - half, buttons, 0, -128)]
        elif profile.flank and not turn and not stuck:
            side = 90 * profile.flank
            body = [Pulse(half, 0, side, _forward(side)), Pulse(frames - half, buttons, 0, -128)]
        else:
            body = [Pulse(frames, buttons, x, _forward(x))]
        first = body[0]
        if pressed and first.buttons & A:  # a new press needs the button up first
            body[:1] = [Pulse(2, 0, first.x, first.y), first._replace(frames=first.frames - 2)]
        return Move(target, tuple(body))

    for shift, toggle in DEFLECT:
        move = build(shift, toggle)
        if not _banned(move, taboo):
            return move
    return Move("wait", (Pulse(9), Pulse(1)))


def steer_menu(dir, confirm, history, taboo=()):
    """One two-tick press, then neutral input long enough to release it. A taboo press
    gives way to the first other direction that is not, and at last to waiting."""
    for dir, confirm in ((dir, confirm), *((d, False) for d in ("down", "up", "right", "left", "wait"))):
        button = A if confirm else (0 if dir == "wait" else DPAD[dir])
        label = "confirm" if confirm else dir
        settle = 8 if confirm or (history and history[-1].target == label) else 6
        move = Move(label, (Pulse(2, button), Pulse(settle)))
        if not _banned(move, taboo):
            return move
    return move
