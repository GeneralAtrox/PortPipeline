"""One to four VLM players on one headless port.exe: one --step-ipc process, one pad per player, one director, and one
model call for the whole team per decision.
Nearest existing: tools/blackbox/blackbox_session.py - one VLM player per live window; this is N players sharing one
screen, stepped in lockstep, with no reboot from frame 0.

  py -3.12 tools/blackbox/blackbox_coop.py --exe PORT.EXE --disc GAME.cue --out RUN_DIR --players 4 \
      --minutes 5 --endpoint http://127.0.0.1:11601
  ... --mock scripted|clone|stuck      no model: a seeded script answers (tests the whole loop)

Each decision is one call with one picture that answers {s, p1..pN}: a plan of three inputs per player (~2.5 s of
play), or one tap each outside play (coop_macro.py). The next call is made while the plan still runs, about the model's
latency before it ends, so the model thinks while the game runs; a plan the reflex cuts for a new screen asks again from
the new picture. The system prompt never changes, so one server slot keeps it
cached. With two --endpoint values the first gets every call and the second only a call the first has not answered
in --hedge seconds. The output is rounds.jsonl, summary.json, session.ptrec.gz and timeline_collage.png: no video.
Headless only: no window.
"""
import argparse
import gzip
import json
import re
import shutil
import sys
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
sys.path.append(str(HERE.parent / 'qa'))           # after: tools/qa has its own cycle_guard

from blackbox_profiles import load_game_route, resolve_route        # noqa: E402
from blackbox_session import (build_joint_payload, encode_image,     # noqa: E402
                              joint_parser, joint_system_prompt)
from blackbox_step import StepGame, pad                              # noqa: E402
from coop_director import Director                                   # noqa: E402
from coop_hud import Hud                                             # noqa: E402
from coop_macro import Reflex, run_plans                              # noqa: E402
from cycle_guard import TABOO_TURNS, CycleGuard, thumb               # noqa: E402
from level_collage import EDGE, EVENT, Keyframes                     # noqa: E402

VBLANK_HZ = 60
SIZES = dict(play=(320, 240), menu=(256, 192))


def events(text):
    """'START@350+8,A@500+8' -> [(button, first vblank, vblank after the last)]."""
    out = []
    for item in filter(None, text.split(',')):
        name, at, hold = re.fullmatch(r'(\w+)@(\d+)\+(\d+)', item).groups()
        out.append((name, int(at), int(at) + int(hold)))
    return out


def run_to(game, target, scripts):
    """Run scripted pads (one event list per player) until the game's vertical blank count reaches target."""
    while game.vblank < target:
        now = game.vblank
        edges = [e for s in scripts for _, a, b in s for e in (a, b) if e > now]
        game.pads(*[pad(*[n for n, a, b in s if a <= now < b]) for s in scripts])
        game.advance(max(1, min(min(edges, default=target), target) - now))


def boot_script(route, players):
    """The guide's scripted pads from power-on for this many players (coop.boot_4p, else coop.boot)."""
    coop = route.get('coop', {})
    script = coop.get(f'boot_{players}p') or coop.get('boot') or {}
    return {'pads': [], 'until': 0, **script}


def game_route(game, console):
    try:
        route = load_game_route(game, console=console, run_dir=HERE)
    except FileNotFoundError:
        route = resolve_route(dict(game=game), console=console, run_dir=HERE)
        choices = route['controls']['buttons']
        if route['console'] in ('xbox', 'xbox360'):
            choices += ['BACK', 'LB', 'RB', 'LT', 'RT', 'L3', 'R3']
        if route['console'] in ('xbox', 'xbox360', 'gamecube'):
            choices += ['CAM_LEFT', 'CAM_RIGHT', 'CAM_UP', 'CAM_DOWN']
        route['controls']['buttons'] = list(dict.fromkeys(choices))
    route.setdefault('game', game)
    coop = route.setdefault('coop', {})
    if not coop.get('roles'):
        coop['roles'] = [dict(text='Follow on-screen prompts and progress through the game.')]
    return route


class Team:
    """The one call that plans every player, and what it cost."""

    def __init__(self, route, players, pool, args):
        self.route, self.n, self.pool, self.args = route, players, pool, args
        self.choices = route['controls']['buttons']
        if getattr(args, 'mock', None):
            # MockPool's seeded brawler script includes combinations beyond a bare console profile.
            from coop_mock import MIX
            self.choices = list(dict.fromkeys([*self.choices, *MIX, 'WAIT']))
        self.system = joint_system_prompt(route, players)
        self.tags = getattr(args, 'anomaly_tags', ())
        if self.tags:
            self.system += ('\nAppend the string field anomaly. Report the clearest visible defect or none. '
                            'Choose from ' + ', '.join(self.tags) + '.')
        self.sizes = dict(SIZES, **route['coop'].get('image', {}))
        self.guards = [CycleGuard() for _ in range(players)]
        self.history = [[] for _ in range(players)]        # each player's sent plans
        self.scene = 'play' if boot_script(route, players).get('in_play') else 'menu'
        self.errors = 0
        self.latency = []
        self.cost = dict(prompt_n=0, cache_n=0, predicted_n=0, draft_n=0, draft_accepted=0, prompt_ms=0.0,
                         predicted_ms=0.0, image_bytes=0)

    def ask(self, image, phase, order, fighting=False, round_no=0, quiet=0):
        """(answer, enforced plans, info, the picture's thumbnail). Blocks until the model answers."""
        beats = 3 if phase == 'play' else 1
        small = thumb(image)
        notes = []
        for p, guard in enumerate(self.guards):
            guard.observe(small, phase, self.choices)
            if guard.taboo:
                notes.append(f"p{p + 1} avoid {', '.join(sorted(guard.taboo))}.")
        # No button names or last plans here: a small model copies them back. The roles are in the system prompt.
        if phase == 'menu':
            order = 'Identify this screen. Follow prompts, confirm the default choice and enter play.'
        text = f"Phase: {phase}. Give {beats} input{'s' if beats > 1 else ''} per player. {order} {' '.join(notes)}".strip()
        url = encode_image(image, self.sizes[phase])
        self.cost['image_bytes'] += len(url)
        body = build_joint_payload(url, self.route, self.system, text, self.n, beats, self.args.slot,
                                   ['play'] if fighting else None,
                                   seed=42 + round_no, temperature=0.75 if quiet >= 2 else 0.55, tags=self.tags)
        if self.tags:
            body['max_tokens'] += 18
        if getattr(self.args, 'model_id', None):
            body['model'] = self.args.model_id
        try:
            answer, info = self.pool.ask('team', body, joint_parser(self.choices, self.n, beats, self.tags), 0,
                                         hedge=self.args.hedge)
        except Exception as error:                    # a dead endpoint must not stop the run
            self.errors += 1
            answer = dict(scene=self.scene, plans=[['WAIT'] * beats for _ in range(self.n)])
            info = dict(error=str(error)[:160], latency_ms=0)
        self._count(answer)
        self.scene = answer['scene']
        if 'error' not in info:
            self.latency.append(info.get('latency_ms', 0))
        plans = [[guard.enforce(a, self.choices)[0] for a in plan]
                 for guard, plan in zip(self.guards, answer['plans'])]
        return answer, plans, info, small

    def _count(self, answer):
        t = answer.get('timings') or {}
        for key, name in (('prompt_n', 'prompt_n'), ('cache_n', 'cache_n'), ('predicted_n', 'predicted_n'),
                          ('draft_n', 'draft_n'), ('draft_accepted', 'draft_n_accepted'),
                          ('prompt_ms', 'prompt_ms'), ('predicted_ms', 'predicted_ms')):
            self.cost[key] += t.get(name) or 0

    def record(self, plans, small, phase):
        for p, plan in enumerate(plans):
            self.history[p].append(plan)
            lead = next((a for a in plan if a != 'WAIT'), 'WAIT')
            self.guards[p].record(lead, small, phase, self.choices)


def pack(path):
    """The recording, gzipped: its timer section repeats, and it shrinks a hundredfold."""
    packed = path.with_name(path.name + '.gz')
    packed.write_bytes(gzip.compress(path.read_bytes(), 6))
    path.unlink()
    return packed


def build_pool(args):
    if args.mock:
        from coop_mock import MockPool
        return MockPool(args.mock, delay=args.mock_delay)
    from blackbox_pool import VlmEndpointPool
    urls = args.endpoint or ['http://127.0.0.1:11568']
    pool = VlmEndpointPool(urls, parallel=args.parallel)
    if not pool.check():
        sys.exit('no endpoint answers /health: ' + ', '.join(urls))
    return pool


class Decider:
    """Looks at the game, then asks the model on a thread, so the last beat of the plan before can run meanwhile."""

    def __init__(self, team, director, hud, keys, stats):
        self.team, self.director, self.hud, self.keys, self.stats = team, director, hud, keys, stats
        self.thread = ThreadPoolExecutor(1)

    def look(self, game):
        image, vblank = game.rgb(), game.vblank
        state = self.director.observe(image, self.hud.activity(image))
        flags, rejoin, live, fresh = self.hud.plan_start(image)
        phase = 'play' if self.team.scene == 'play' or (self.director.playing and live >= min(2, self.team.n)) else 'menu'
        if state['flash']:
            self.keys.add(image, vblank, 'screen change', EVENT)
        if fresh or rejoin:
            self.keys.add(image, vblank, 'continue' if fresh else 'rejoin', EVENT)
        self.keys.tick(image, vblank)
        # Generic edges may also belong to a menu. Only a game-specific bar can force the play grammar.
        fighting = phase == 'play' and self.hud.columns > 0 and not self.hud.hidden(image)
        call = self.thread.submit(self.team.ask, image, phase, self.director.order(), fighting,
                                  self.director.round, state['quiet'])
        return dict(image=image, seen=vblank, state=state, flags=flags, rejoin=rejoin, phase=phase, call=call)

    def answer(self, turn):
        clock = time.perf_counter()
        result = turn['call'].result()
        self.stats['vlm_wait_s'] += time.perf_counter() - clock
        return result


def play(args, game, team, director, hud, keys, log, goal, stats):
    def seen(image, vblank, why):
        if why in ('cut', 'continue'):
            keys.add(image, vblank, why, EVENT)
        keys.tick(image, vblank)

    def next_turn(begun):
        stats['blanks_a_second'] = (game.vblank - begun[1]) / max(.05, time.perf_counter() - begun[0])
        ahead.append(decider.look(game))

    reflex = Reflex(hud, seen)
    decider = Decider(team, director, hud, keys, stats)
    first, rounds, play_turns, turn = game.vblank, 0, 0, None
    camera = team.route.get('camera', team.route['coop'].get('camera', {}))
    while game.vblank - first < goal and rounds < args.max_rounds:
        turn = turn or decider.look(game)
        answer, plans, info, small = decider.answer(turn)
        playing = answer['scene'] == 'play'
        if not hud.columns and not playing:     # let the model navigate a return to menus
            director.playing = False
            director.march = 0
        if not playing:
            plans = [plan[:1] for plan in plans]
        sent, notes = director.arbitrate(answer['scene'], plans, turn['flags'], turn['rejoin'])
        # A director alternative can be empty when a console has none of the brawler actions.
        sent = [plan or original for plan, original in zip(sent, plans)]
        nudge = None
        if playing:
            play_turns += 1
            if camera.get('enabled') and play_turns % 4 == 0:
                nudge = 'CAM_LEFT' if play_turns % 8 else 'CAM_RIGHT'
                notes.append(f'P1: {nudge} nudge')
        for p, action in director.bans.items():          # a repeated input with no hits is banned for two turns
            team.guards[p].taboo[action] = TABOO_TURNS
        team.record(sent, small, turn['phase'])
        reflex.reset(turn['image'] if game.vblank == turn['seen'] else game.rgb())
        ahead, clock, start = [], time.perf_counter(), game.vblank
        begun = (clock, start)
        # Ask early enough that the answer is there when this plan ends: the model's time in game blanks.
        recent = team.latency[-5:]
        latency_ms = sum(recent) / max(1, len(recent))
        lead = latency_ms / 1000 * stats['blanks_a_second']
        final_round = rounds + 1 >= args.max_rounds
        why, blanks = run_plans(game, team.route, sent, reflex, tap=len(sent[0]) == 1,
                                ahead=None if args.no_ahead or final_round else lambda: next_turn(begun),
                                lead=int(lead), latency_ms=latency_ms, camera=nudge)
        stats['run_s'] += time.perf_counter() - clock
        if why:
            stats['early'][why] = stats['early'].get(why, 0) + 1
        log.write(json.dumps(dict(round=rounds, vblank=start, seen=turn['seen'], ran=blanks, phase=turn['phase'],
                                  scene=answer['scene'], state=turn['state'], vlm=answer['plans'], sent=sent,
                                  notes=notes, early=why, latency_ms=round(info.get('latency_ms', 0)),
                                  endpoint=info.get('endpoint'), timings=answer.get('timings'),
                                  error=info.get('error'), **({'anomaly': answer.get('anomaly')} if team.tags else {}))) + '\n')
        log.flush()
        rounds += 1
        turn = ahead[0] if ahead and why is None else None     # ended early: that look is out of date, look again
    decider.thread.shutdown(wait=True)
    return rounds, game.vblank - first


def setup_play(args, route, pool, in_play):
    team = Team(route, args.players, pool, args)
    if in_play:
        team.scene = 'play'
    director = Director(args.players, team.choices, playing=in_play)
    spec = (route['coop'].get('hud') or route.get('hud') or route['controls'].get('hud')
            or route.get('_profile', {}).get('hud'))
    hud = Hud(spec, args.players, args.continue_template)
    keys = Keyframes(limit=args.keyframes, every=args.every * VBLANK_HZ)
    stats = dict(vlm_wait_s=0.0, run_s=0.0, early={}, blanks_a_second=80.0)
    return team, director, hud, keys, stats


def run(args):
    out = Path(args.out).resolve()
    out.mkdir(parents=True, exist_ok=True)
    started = time.time()
    route = game_route(args.game, args.console)
    pool = build_pool(args)
    boot = boot_script(route, args.players)
    team, director, hud, keys, stats = setup_play(args, route, pool, boot.get('in_play', False))
    scripts = [events(s) for s in boot['pads'][:args.players]] + [[]] * max(0, args.players - len(boot['pads']))
    log = (out / 'rounds.jsonl').open('w')
    rounds, blanks, crashed, fault = 0, 0, False, None
    launch = list(boot.get('launch', route['coop'].get('launch', [])))
    if getattr(args, 'entry', None):
        launch.extend(['--entry', args.entry])
    if getattr(args, 'game_dir', None):
        launch.extend(['--game-dir', str(Path(args.game_dir).resolve())])
    with StepGame(args.exe, out / 'game', args.disc, players=args.players, extra=launch, watchdog=args.watchdog,
                  record=not args.no_record, console=args.console, skip_draw=args.skip_draw) as game:
        try:
            game.advance(1)
            run_to(game, args.boot_until or boot['until'], scripts)
            stats['boot_s'] = time.time() - started
            keys.add(game.rgb(), game.vblank, 'start', EDGE)
            rounds, blanks = play(args, game, team, director, hud, keys, log, args.minutes * 60 * VBLANK_HZ, stats)
            keys.add(game.rgb(), game.vblank, 'end', EDGE)
            if not args.no_record:
                pack(game.emit(out / 'session'))
        except Exception as error:              # keep what the run showed up to the fault
            fault = f'{type(error).__name__}: {error}'[:300]
        finally:
            crashed = game.proc is not None and game.proc.poll() not in (None, 0)
    shutil.rmtree(out / 'game' / 'tmp', ignore_errors=True)
    pool.close()
    log.close()
    summary = report(args, out, team, director, hud, rounds, blanks, time.time() - started, stats, crashed, fault)
    title = (f"{route.get('title', args.game)} - {args.players} players, {summary['game_minutes']} game-minutes, "
             f"{rounds} plans in {summary['wall_s']} s, 1 joint VLM call per plan")
    summary['collage_bytes'] = keys.write(out / 'timeline_collage.png', title)
    summary['output_bytes'] = sum(p.stat().st_size for p in out.rglob('*') if p.is_file())
    (out / 'summary.json').write_text(json.dumps(summary, indent=1))
    print(json.dumps({k: summary[k] for k in ('rounds', 'game_vblanks', 'wall_s', 'boot_s', 'vlm_wait_s', 'run_s',
                                              'latency_ms', 'vlm_errors', 'early', 'output_bytes', 'crashed',
                                              'fault')}), flush=True)
    return summary


def report(args, out, team, director, hud, rounds, blanks, wall, stats, crashed, fault):
    players = []
    for p, plans in enumerate(team.history):
        counts = {}
        for a in (a for plan in plans for a in plan):
            counts[a] = counts.get(a, 0) + 1
        players.append(dict(player=f'P{p + 1}', inputs=sum(counts.values()), distinct=len(counts),
                            top=sorted(counts.items(), key=lambda i: -i[1])[:6], continues=hud.episodes[p]))
    lat = sorted(team.latency) or [0]
    text = (out / 'game' / 'run.log').read_text(errors='replace') if (out / 'game' / 'run.log').is_file() else ''
    lines = text.lower().splitlines()
    return dict(rounds=rounds, queries=team.pool.stats['requests'], game_vblanks=blanks,
                game_minutes=round(blanks / 3600, 2), wall_s=round(wall, 1),
                boot_s=round(stats.get('boot_s', 0), 1), vlm_wait_s=round(stats['vlm_wait_s'], 1),
                run_s=round(stats['run_s'], 1), early=stats['early'],
                latency_ms=dict(mean=round(sum(lat) / len(lat)), p50=round(lat[len(lat) // 2]),
                                p95=round(lat[int(len(lat) * .95)]), max=round(lat[-1])),
                cost=team.cost, pool=dict(team.pool.stats), vlm_errors=team.errors, players=players, crashed=crashed,
                fault=fault, stub_lines=sum('stub hit' in s or 'unimplemented' in s for s in lines),
                fault_lines=sum('access violation' in s or 'unhandled exception' in s for s in lines),
                director=dict(director.counts, hud_events=director.hud_events, screens=director.screens,
                              events=director.events[:80]))


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--exe', required=True)
    ap.add_argument('--disc')
    ap.add_argument('--entry', help='Xbox 360 guest entry point in hex')
    ap.add_argument('--game-dir', help='Xbox 360 game data directory')
    ap.add_argument('--out', required=True)
    ap.add_argument('--game', default='DynamiteCop')
    ap.add_argument('--console', default='dreamcast')
    ap.add_argument('--players', type=int, default=3, choices=[1, 2, 3, 4])
    ap.add_argument('--minutes', type=float, default=5.0, help='game minutes played after the boot script')
    ap.add_argument('--boot-until', type=int, help="hand over to the model at this blank, not the guide's")
    ap.add_argument('--endpoint', action='append', help='first: every call; a second one: hedged failover only')
    ap.add_argument('--model-id', help='model ID advertised by the selected endpoint')
    ap.add_argument('--hedge', type=float, default=2.5, help='seconds before the second endpoint is asked too')
    ap.add_argument('--parallel', type=int, default=1, help="each server's --parallel")
    ap.add_argument('--slot', type=int, default=0, help="the server slot that keeps this run's prompt")
    ap.add_argument('--continue-template', help="the guide game's yellow CONTINUE word, a .npy mask (coop_hud.py)")
    ap.add_argument('--keyframes', type=int, default=20)
    ap.add_argument('--every', type=int, default=15, help='game seconds between periodic keyframes')
    ap.add_argument('--no-record', action='store_true', help='no session.ptrec.gz')
    ap.add_argument('--skip-draw', action='store_true', help='draw only near each look (blackbox_step.py)')
    ap.add_argument('--no-ahead', action='store_true', help='ask only once a plan has fully run')
    ap.add_argument('--mock', choices=['scripted', 'clone', 'stuck'])
    ap.add_argument('--mock-delay', type=float, default=0.0)
    ap.add_argument('--max-rounds', type=int, default=10 ** 6)
    ap.add_argument('--watchdog', type=float, default=120.0, help='seconds one game call may take before it is stopped')
    return run(ap.parse_args(argv))


if __name__ == '__main__':
    main()
