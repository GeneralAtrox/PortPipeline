"""Where to sweep when nothing is being hit, and how to break one player's own repeats. CPU only, no model call.
Nearest existing: tools/blackbox/coop_director.py - decides when the team is stuck; this is its direction choice and
its forced plans, kept apart for the file-size limit.

The radar compares the walkable part of consecutive thumbnails on the left and right thirds, and counts which way the
team has been walking. A team that pushed right with no hits, or thrashes on the right while something moves on the
left, sweeps left; every later sweep goes the other way.
"""
from collections import Counter

from cycle_guard import changed_pct

ROWS = (14, 66)            # of the 72 thumbnail rows: the floor, between the HUD and the bottom caption
ACTIVE_PCT = 0.5           # a third of the floor changing this much has something in it
ROUNDS = 3
SWEEPS = dict(                                                  # per player: a lane and two attacks
    LEFT=[['LEFT', 'LEFT_X', 'LEFT_B'], ['UP_LEFT', 'LEFT_X', 'B'],
          ['DOWN_LEFT', 'LEFT_B', 'A_B'], ['LEFT', 'LEFT_B', 'X']],
    RIGHT=[['RIGHT', 'RIGHT_X', 'RIGHT_B'], ['UP_RIGHT', 'RIGHT_X', 'B'],
           ['DOWN_RIGHT', 'RIGHT_B', 'A_B'], ['RIGHT', 'RIGHT_B', 'X']])


def sweep_plan(direction, player):
    return SWEEPS[direction][player % 4]


def _lead(plan):
    """The input that stands for a plan: one it holds twice or more, else the whole plan."""
    action, count = Counter(plan).most_common(1)[0]
    return action if count >= 2 else ' '.join(plan)


def flipped(plan, last):
    """(input to ban, the opposite offensive plan) when a player proposes what it just did, else None."""
    if not last or all(a == 'WAIT' for a in plan) or _lead(plan) != _lead(last):
        return None
    action = Counter(plan).most_common(1)[0][0]
    if 'DOWN' in action:
        other = ['UP_LEFT', 'LEFT_B', 'X']
    elif 'UP' in action:
        other = ['DOWN_LEFT', 'LEFT_X', 'B']
    elif 'LEFT' in action:
        other = ['RIGHT_X', 'UP_RIGHT', 'B']
    else:
        other = ['LEFT_X', 'UP_LEFT', 'B']
    return action, other


class Radar:
    def __init__(self):
        self.seen = []             # (left %, right %) of the last rounds
        self.walked = []           # (left, right) walking inputs sent in the last rounds
        self.previous = None       # the last sweep's direction, until the scene changes

    def reset(self):
        self.seen, self.walked, self.previous = [], [], None

    def see(self, before, now):
        a, b = before[ROWS[0]:ROWS[1]], now[ROWS[0]:ROWS[1]]
        self.seen = self.seen[1 - ROUNDS:] + [(changed_pct(a[:, :32], b[:, :32]), changed_pct(a[:, 64:], b[:, 64:]))]

    def moved(self, plans):
        inputs = [a for plan in plans for a in plan]
        self.walked = self.walked[1 - ROUNDS:] + [(sum('LEFT' in a for a in inputs), sum('RIGHT' in a for a in inputs))]

    def pick(self):
        """(LEFT or RIGHT, why) for the next sweep."""
        if self.previous:
            self.previous = 'RIGHT' if self.previous == 'LEFT' else 'LEFT'
            return self.previous, ' since the last sweep'
        left_walk, right_walk = (sum(w[i] for w in self.walked) for i in (0, 1))
        left, right = (sum(s[i] for s in self.seen) / max(1, len(self.seen)) for i in (0, 1))
        why = ''
        if right_walk and right_walk >= left_walk:
            self.previous, why = 'LEFT', ' after pushing RIGHT'
        elif left > ACTIVE_PCT and right > 3 * left:
            self.previous, why = 'LEFT', ' with movement left behind'
        else:
            self.previous = 'RIGHT'
        return self.previous, why
