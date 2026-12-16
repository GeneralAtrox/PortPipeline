"""Black-box VLM playtester: a local vision model plays windows or stepped games from screenshots.
Nearest existing: tools/qa/vlm_explore.py - steers a port through its step pipe; this needs no hook in the game.

  blackbox_vlm.py GAME TRIAL LABEL [GAME TRIAL LABEL ...]
                  [--console NAME] [--attach PID_OR_TITLE]
                  [--sessions N] [--endpoint http://host:port]... [--parallel K]
                  [--freeze-think] [--input foreground|post] [--no-guard] [--erase-slots]
                  [--macro-steps N] [--no-lookahead] [--camera-nudge] [--save-self-map] [--self-map PATH]

Each session keeps one sticky server slot (session index % --parallel) so its system prompt stays cached. Each
run folder gets summary.json and timeline_collage.png; Trial 1 writes LABEL_self_map.json for Trial 2 to replay.

Run from the run folder. Window profiles require an interactive test desktop. See README.md.
"""
import argparse
import json
import sys
from concurrent.futures import ThreadPoolExecutor
from functools import partial
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from blackbox_pool import VlmEndpointPool
from blackbox_run import run_job, write
from tools.qa import rdc_inspect, ref_compare

DEFAULT_ENDPOINT = 'http://127.0.0.1:11568'


def arguments(argv):
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('jobs', nargs='+', help='GAME TRIAL LABEL, repeated')
    parser.add_argument('--sessions', type=int, default=0,
                        help='windows at once (default: one per server slot, at most 4)')
    parser.add_argument('--endpoint', action='append', help='repeatable')
    parser.add_argument('--parallel', type=int, default=2,
                        help="each llama-server's --parallel")
    parser.add_argument('--freeze-think', action='store_true',
                        help='suspend the game while the model thinks')
    parser.add_argument('--input', choices=['foreground', 'post'], default='foreground',
                        help='foreground: take turns for focus; post: per-window messages')
    parser.add_argument('--no-guard', action='store_true',
                        help='no transition skip and no taboo (baseline comparison)')
    parser.add_argument('--erase-slots', action='store_true',
                        help="empty the servers' KV slots first (timed trials)")
    parser.add_argument('--console', help='console profile override (e.g. n64, dreamcast, pc)')
    parser.add_argument('--attach', help='attach to an already-running game (PID or title/process substring)')
    parser.add_argument('--macro-steps', type=int, default=None,
                        help='inputs a play decision may plan, 1-3 (default 2; title and menus always 1)')
    parser.add_argument('--no-lookahead', action='store_true',
                        help="don't ask the next decision while a plan's last input plays")
    parser.add_argument('--camera-nudge', action='store_true',
                        help='CAM_LEFT/CAM_RIGHT every 4th play decision (on when the guide enables camera)')
    parser.add_argument('--save-self-map', action='store_true',
                        help='Trial 1 also writes GAME_self_map.json when it reached play')
    parser.add_argument('--self-map', help='the map Trial 2 replays (default GAME_self_map.json)')
    parser.add_argument('--ref-dir', type=Path, help='compare against exported reference screenshots')
    parser.add_argument('--ref-emu', help='reference emulator name (default dir)')
    parser.add_argument('--window', type=int, default=2, help='reference search radius in frames')
    parser.add_argument('--rdc', action='store_true', help='launch with RenderDoc (F12 to capture), inspect newest RDC')
    parser.add_argument('--rdc-cmd', help='path to renderdoccmd')
    parser.add_argument('--rdc-input', type=Path, help='inspect an existing RDC, directory or XML instead of launching under RenderDoc')
    parser.add_argument('--max-decisions', type=int, default=45)
    parser.add_argument('--max-seconds', type=float, default=120)
    args = parser.parse_args(argv)
    if args.ref_dir or args.ref_emu:
        if not args.ref_dir or (args.ref_emu or 'dir') not in ref_compare.EMULATORS or args.window < 0:
            parser.error('expected --ref-dir, nonnegative --window and --ref-emu from ' + ', '.join(ref_compare.EMULATORS))
    if len(args.jobs) % 3:
        parser.error('jobs come in threes: GAME TRIAL LABEL')
    args.jobs = [(args.jobs[i], int(args.jobs[i + 1]), args.jobs[i + 2])
                 for i in range(0, len(args.jobs), 3)]
    labels = [label for _, _, label in args.jobs]
    if len(set(labels)) != len(labels):
        parser.error('labels must differ: each is an output folder')
    return args


def session_count(requested, jobs, pool):
    # One window per server slot: more windows than slots keep losing the cached prompt (Round 6).
    wanted = requested or min(4, pool.parallel_slots())
    return max(1, min(wanted, jobs))


def inspect_run(label, result, args):
    out = Path(label)
    report = out / 'summary.json'
    summary = result.get('summary') or (json.loads(report.read_text()) if report.exists() else {})
    result['summary'] = summary
    checks = {}
    if args.ref_dir:
        checks['visual_diff'] = ('visual_diff.json', lambda: ref_compare.compare_run(
            out, args.ref_dir, window=args.window, ref_emu=args.ref_emu or 'dir'))
    if args.rdc or args.rdc_input:
        checks['rdc_passes'] = ('passes.json', lambda: rdc_inspect.rdc_parse(args.rdc_input or out, out, args.rdc_cmd))
    for key, (filename, check) in checks.items():
        try:
            doc = check()
            summary[key] = filename
            summary.pop(key + '_error', None)
            if key == 'visual_diff':
                summary['visual_verdict'] = doc['verdict']
        except Exception as error:
            summary.pop(key, None)
            if key == 'visual_diff':
                summary.pop('visual_verdict', None)
            summary[key + '_error'] = str(error)
            print(label, key, error, file=sys.stderr)
    write(report, summary)


def main(argv=None):
    args = arguments(argv)
    pool = VlmEndpointPool(args.endpoint or [DEFAULT_ENDPOINT], parallel=args.parallel)
    healthy = pool.check()
    if not healthy:
        sys.exit('no endpoint answers /health')
    erased = pool.erase_slots() if args.erase_slots else []
    freezer = None
    if args.freeze_think:
        from blackbox_freeze import Freezer
        freezer = Freezer()
    games = [game for game, _, _ in args.jobs]
    workers = session_count(args.sessions, len(args.jobs), pool)
    print('endpoints', healthy, 'sessions', workers, flush=True)

    capture = partial(rdc_inspect.capture_command, rdc_cmd=args.rdc_cmd) if args.rdc and not args.rdc_input else None

    def one(indexed):
        index, (game, trial, label) = indexed
        shared = games.count(game) > 1
        return run_job(None, game, trial, label, pool, freezer=freezer,
                       capture=capture,
                       guard=not args.no_guard, input_mode=args.input,
                       max_decisions=args.max_decisions, max_seconds=args.max_seconds,
                       candidate=f'{game}_{label}_candidate.json' if shared else None,
                       console=args.console, attach=args.attach, slot=index % max(1, args.parallel),
                       macro=args.macro_steps, lookahead=not args.no_lookahead, camera=args.camera_nudge,
                       save_self_map=args.save_self_map, self_map=args.self_map)

    try:
        with ThreadPoolExecutor(workers) as executor:
            results = list(executor.map(one, enumerate(args.jobs)))
    finally:
        if freezer:
            freezer.close()
        pool.close()
    stats = dict(pool.stats, sessions=workers, erased=erased,
                 served={e.url: e.served for e in pool.endpoints})
    write(args.jobs[0][2] + '_pool.json', stats)
    print('pool', stats, flush=True)
    for (_, _, label), result in zip(args.jobs, results):
        if args.ref_dir or args.rdc or args.rdc_input:
            inspect_run(label, result, args)
        s = result.get('summary') or {}
        print('summary', label, s.get('status'), 'furthest', s.get('furthest_phase'), 'latency',
              s.get('latency_ms'), 'stalls', len(s.get('stalls', [])), 'hangs', len(s.get('hangs', [])), flush=True)
    return int(any('exception' in result for result in results))


if __name__ == '__main__':
    sys.exit(main())
