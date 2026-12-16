"""Team coordinator for several VLM players on one screen: roles, tasks, stuck and clone breaking.
Nearest existing: tools/blackbox/cycle_guard.py - one player's repeated actions on its own window; this watches the
whole team (screen change, HUD activity, who copies whom) and gives each player a distinct task or a forced move.

The director never sees the model's reasoning. It sees the shared picture and each player's plan (one input per beat,
coop_macro.py), one plan per ~2.5 s:
  - observe(image): screen change, HUD (top band: score and health bars) change, scene changes (waves), stuck rounds.
  - order(): the team's order or the state of the fight, for the next prompt.
  - arbitrate(scene, plans, ...): the plans that are really run. Blocks START once play has begun (it pauses everybody;
    a player's own Continue countdown or a rejoin gets one press; a picture frozen for rounds gets one from each player
    in turn, as only the one who paused can resume), breaks cloning (players
    repeating the same plan) with a role-specific alternative, and while the team is stuck orders a march toward the
    exit, each player in its own lane.
"""
from coop_radar import Radar, flipped, sweep_plan
from cycle_guard import STALL_PCT, MOTION_PCT, changed_pct, dark, thumb

HUD_ROWS = 10                      # of the 72 thumbnail rows: the score and health bars
HUD_ACTIVE_PCT = 0.8               # HUD change that counts as a hit, a pickup or damage
STUCK_ROUNDS = 3                   # plans with a still picture before the team is ordered to move
IDLE_ROUNDS = 3                    # plans with no HUD activity at all (nothing fought) before a sweep
MARCH_ROUNDS = 2
IDLE_WAITS = 2                     # plans of one player waiting throughout before the director gives it a job
CLONE_ROUNDS = 2                   # plans of two or more players being the same
FROZEN_ROUNDS = 4                  # a picture still this long in play: a results or black screen that wants START
FROZEN_TRIES = 40
MOVES = {'UP', 'DOWN', 'LEFT', 'RIGHT', 'UP_LEFT', 'UP_RIGHT', 'DOWN_LEFT', 'DOWN_RIGHT'}
ALTERNATIVES = [                   # per player index: what that role does when it is caught copying
    ['RIGHT_X', 'X', 'LEFT_X'],
    ['UP_RIGHT', 'RIGHT_B', 'B', 'DOWN_LEFT'],
    ['A_B', 'A', 'DOWN_RIGHT', 'B'],
    ['RIGHT', 'RIGHT_B', 'UP_RIGHT', 'X'],
]


class Director:
    def __init__(self, players, choices, stuck_rounds=STUCK_ROUNDS, idle_rounds=IDLE_ROUNDS,
                 clone_rounds=CLONE_ROUNDS, playing=False):
        self.n = players
        self.choices = set(choices)
        self.stuck_rounds, self.idle_rounds, self.clone_rounds = stuck_rounds, idle_rounds, clone_rounds
        self.playing = playing         # play has begun: START pauses everybody from here on
        self.prev = None
        self.round = 0
        self.still = 0                 # rounds in a row with a still picture
        self.quiet = 0                 # rounds in a row with no HUD activity
        self.march = 0                 # rounds of ordered march left
        self.direction = 'RIGHT'
        self.radar = Radar()
        self.bans = {}                 # player: an input to keep out of its next plans
        self.screens = 0               # scene changes seen (a wave cleared, a room entered, a fade)
        self.hud_events = 0            # HUD changes seen (score, health): the fighting that happened
        self.last = [None] * players   # each player's last sent plan
        self.same = 0                  # rounds in a row the team cloned
        self.waits = [0] * players     # rounds in a row each player only waited
        self.change = self.hud = 0.0
        self.events = []               # (round, kind, detail) of every intervention, for the report
        self.counts = dict(march=0, clone=0, start_blocked=0, screens=0, stuck=0, idle_fixed=0, unstick=0,
                           continues=0, rejoin=0, self_clone=0)

    def observe(self, image, hits=None):
        """hits: HUD columns that changed (coop_hud.py); without it the thumbnail's top rows stand in."""
        t = thumb(image)
        self.round += 1
        if self.prev is not None:
            self.change = changed_pct(self.prev, t)
            self.hud = changed_pct(self.prev[:HUD_ROWS], t[:HUD_ROWS])
        flash = dark(t, 0.9) or self.change > MOTION_PCT
        if flash:
            self.screens += 1
            self.counts['screens'] += 1
            self.still = self.quiet = 0
            self.march = 0
            self.radar.reset()
        else:
            if self.prev is not None:
                self.radar.see(self.prev, t)
            self.still = self.still + 1 if self.change < STALL_PCT else 0
            active = hits > 0 if hits is not None else self.hud >= HUD_ACTIVE_PCT
            self.hud_events += active
            self.quiet = 0 if active else self.quiet + 1
        self.prev = t
        stuck = self.still >= self.stuck_rounds or self.quiet >= self.idle_rounds
        if stuck and not self.march and self.playing:
            self.march = MARCH_ROUNDS
            self.counts['stuck'] += 1
            self.direction, why = self.radar.pick()
            self.hint = f'RADAR: 0 hits for {self.quiet or self.still} rounds{why}; sweep {self.direction}'
            self.quiet = 0
            self.events.append((self.round, 'stuck', f'sweep {self.direction}'))
        return dict(change=round(self.change, 2), hud=round(self.hud, 2), still=self.still, quiet=self.quiet,
                    march=self.march, screens=self.screens, hud_events=self.hud_events, flash=flash)

    def order(self):
        """The team order, or the state of the fight, for the next prompt."""
        if self.march:
            return f'{self.hint} across the upper and lower lanes and attack!'
        return (f'Fight: {self.hud_events} hits so far, {self.screens} screen changes. No enemy in reach: walk '
                'toward one or toward the exit.')

    def _job(self, p, turn):
        return [a for a in ALTERNATIVES[p % 4] if a in self.choices][turn % 2:] or ['WAIT']

    def arbitrate(self, scene, plans, countdowns=(), rejoin=()):
        """plans: one list of inputs per player. Returns the plans to run and this round's interventions."""
        sent, notes, self.bans = [list(p) for p in plans], [], {}
        self.playing = self.playing or scene == 'play'
        stuck = self.playing and self.still >= FROZEN_ROUNDS and self.counts['unstick'] < FROZEN_TRIES
        frozen = self.counts['unstick'] % len(sent) if stuck else -1
        for p, plan in enumerate(sent):
            beats = len(plan)
            if p < len(countdowns) and countdowns[p] or p in rejoin:
                why = 'continue' if p not in rejoin else 'rejoin'
                sent[p] = ['START', 'WAIT', 'WAIT'][:beats]     # once: a second press pauses the game
                self.counts['continues' if why == 'continue' else 'rejoin'] += 1
                notes.append(f'P{p + 1}: {why} -> START')
                continue
            if p == frozen:
                sent[p] = ['START', 'WAIT', 'WAIT'][:beats]
                self.counts['unstick'] += 1
                notes.append(f'P{p + 1}: START to leave a frozen screen')
                continue
            if self.playing and 'START' in plan:
                alt = self._job(p, self.round)
                sent[p] = [alt[i % len(alt)] if a == 'START' else a for i, a in enumerate(plan)]
                self.counts['start_blocked'] += 1
                notes.append(f'P{p + 1}: START blocked in play')
            if self.march and beats > 1:
                sent[p] = [a if a in self.choices else self.direction for a in sweep_plan(self.direction, p)[:beats]]
                continue
            if self.quiet >= 1 and beats > 1:
                stale = flipped(plan, self.last[p])
                if stale:
                    self.bans[p], sent[p] = stale[0], [a for a in stale[1] if a in self.choices][:beats]
                    self.counts['self_clone'] += 1
                    notes.append(f'P{p + 1}: repeated {stale[0]} with no hits, now {sent[p]}')
            waited = beats > 1 and all(a == 'WAIT' for a in sent[p])
            self.waits[p] = self.waits[p] + 1 if waited else 0
            if self.waits[p] >= IDLE_WAITS:
                job = self._job(p, self.counts['idle_fixed'])
                sent[p] = [job[i % len(job)] for i in range(beats)]
                self.counts['idle_fixed'] += 1
                self.waits[p] = 0
                notes.append(f'P{p + 1}: idle, now {sent[p]}')
        if self.march:
            self.march -= 1
            self.counts['march'] += 1
        self._clones(sent, notes)
        self.radar.moved(sent)
        for p, plan in enumerate(sent):
            self.last[p] = plan
        for note in notes:
            self.events.append((self.round, 'fix', note))
        return sent, notes

    def _clones(self, sent, notes):
        """Two or more players with one plan that is not just walking, rounds in a row: the later ones change."""
        def fighting(plan):
            return any(a != 'WAIT' and a not in MOVES for a in plan)
        repeats = [p for p in range(1, len(sent)) if fighting(sent[p]) and sent[p] in sent[:p]]
        self.same = self.same + 1 if repeats and not self.march else 0
        if self.same < self.clone_rounds:
            return
        for p in repeats:
            job = self._job(p, self.round)
            new = [job[i % len(job)] for i in range(len(sent[p]))]
            notes.append(f'P{p + 1}: cloned {sent[p]}, now {new}')
            sent[p] = new
            self.counts['clone'] += 1
        self.same = 0
