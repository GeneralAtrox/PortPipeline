"""Black-box VLM playtester: a local vision model plays game windows from screenshots alone.
Nearest existing: tools/qa/vlm_explore.py - steers a port through its step pipe; this needs no hook in the game.

  blackbox_vlm.py GAME TRIAL LABEL [GAME TRIAL LABEL ...]
                  [--console NAME] [--attach PID_OR_TITLE]
                  [--sessions N] [--endpoint http://host:port]... [--parallel K]
                  [--freeze-think] [--input foreground|post] [--no-guard] [--erase-slots]

Run it from the run folder, on a test machine's interactive desktop only (it opens game windows). See README.md.
"""
import argparse
import json
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

from blackbox_pool import VlmEndpointPool

DEFAULT_ENDPOINT = 'http://127.0.0.1:11568'


def write(path, data):
    Path(path).write_text(json.dumps(data, indent=2))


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
    parser.add_argument('--max-decisions', type=int, default=45)
    parser.add_argument('--max-seconds', type=float, default=120)
    args = parser.parse_args(argv)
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


def main(argv=None):
    args = arguments(argv)
    pool = VlmEndpointPool(args.endpoint or [DEFAULT_ENDPOINT], parallel=args.parallel)
    healthy = pool.check()
    if not healthy:
        sys.exit('no endpoint answers /health')
    erased = pool.erase_slots() if args.erase_slots else []
    import desktop                      # asserts it is on the test machine
    from blackbox_run import run_job
    freezer = None
    if args.freeze_think:
        from blackbox_freeze import Freezer
        freezer = Freezer()
    games = [game for game, _, _ in args.jobs]
    workers = session_count(args.sessions, len(args.jobs), pool)
    print('endpoints', healthy, 'sessions', workers, flush=True)

    def one(job):
        game, trial, label = job
        shared = games.count(game) > 1
        return run_job(desktop, game, trial, label, pool, freezer=freezer,
                       guard=not args.no_guard, input_mode=args.input,
                       max_decisions=args.max_decisions, max_seconds=args.max_seconds,
                       candidate=f'{game}_{label}_candidate.json' if shared else None,
                       console=args.console, attach=args.attach)

    try:
        with ThreadPoolExecutor(workers) as executor:
            results = list(executor.map(one, args.jobs))
    finally:
        if freezer:
            freezer.close()
        pool.close()
    stats = dict(pool.stats, sessions=workers, erased=erased,
                 served={e.url: e.served for e in pool.endpoints})
    write(args.jobs[0][2] + '_pool.json', stats)
    print('pool', stats, flush=True)
    return int(any('exception' in result for result in results))


if __name__ == '__main__':
    sys.exit(main())
