"""Skip QA for a game whose inputs have not changed, and fail a broken shared commit early with one game a console.
Nearest existing: tools/sync_installed_games.py - audits the installed builds' provenance; this records QA verdicts
against that provenance (plus the executable and add-on digests) in qa_stamp.json beside each executable.

  py -3.12 tools/qa/qa_incremental.py check [--game KEY ...] [--stage S]        exit 1 if any game is stale
  py -3.12 tools/qa/qa_incremental.py stamp --game KEY --stage S [--verdict pass]
  py -3.12 tools/qa/qa_incremental.py run --game KEY --stage S -- CMD {exe} {disc}   runs only if stale
  py -3.12 tools/qa/qa_incremental.py canary [--only TARGET ...]                one game per console, stop at a failure
  --exe PATH    with one --game: that build (for example port/build/step_test/port.exe) instead of the installed one

The key is (port_base_commit, target_commit, exe_sha256, addons_sha256). Stages 1 and 2 run with add-ons off, so
their key leaves addons_sha256 out. Digests are kept by size and time, so an unchanged game costs no reading.
"""
import argparse
import ctypes
import hashlib
import json
import os
import subprocess
import sys
import time
from concurrent.futures import FIRST_COMPLETED, ThreadPoolExecutor, wait
from datetime import datetime, timezone
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
import sync_installed_games as library                              # noqa: E402

STAMP = 'qa_stamp.json'
RETAIL_STAGES = ('1', '2')
STAGES = ('1', '2', '3', '4')   # --stage all; 4 is the multiplayer stage


def digest_file(path, cache):
    """SHA-256 of a file, read only when its size or time changed since the stamp."""
    stat = path.stat()
    held = cache.get(str(path))
    if not held or held[:2] != [stat.st_size, stat.st_mtime_ns]:
        held = cache[str(path)] = [stat.st_size, stat.st_mtime_ns, library.sha(path)]
    return held[2]


def commits(games):
    """{key: (port_base_commit, target_commit)}, kept while HEAD and the input lists stay the same."""
    store = ROOT / '.work' / 'qa' / 'commits.json'
    head = library.git('rev-parse', 'HEAD')
    inputs = hashlib.sha256((ROOT / 'tools' / 'sync_inputs.json').read_bytes()).hexdigest()
    held = library.read(store)
    if held.get('head') != head or held.get('inputs') != inputs:
        held = dict(head=head, inputs=inputs, games={})
    missing = [g for g in games if g['key'] not in held['games']]
    if missing:
        for key, rev in library.revisions(missing, by_game=True).items():
            held['games'][key] = [rev['port_base_commit'], rev['target_commit']]
        library.write(store, held)
    return held['games']


def guides(game):
    folder = game['root'].name.lower() if game.get('root') else ''
    return [p for p in (ROOT / 'tools' / 'blackbox' / 'guides').glob('*/*.json')
            if p.stem.lower() in (game['key'], folder)]


def stages_of(game, stage):
    """The stages a --stage names: a title whose guide says "players": 1 has no multiplayer stage."""
    if stage != 'all':
        return (stage,)
    solo = any(library.read(p).get('players') == 1 for p in guides(game))
    return STAGES[:3] if solo else STAGES


def addon_files(game, also=()):
    """[(name, path)] of the add-on files: the build's, the game folder's and the installed userdata's, each by its
    path under that folder, then the game's guides and --also."""
    roots = [game['exe'].parent / 'game-addons', library.DIST / 'Games' / game['key'] / 'userdata' / 'game-addons']
    if game.get('root'):
        roots.append(game['root'] / 'game-addons')
    files = [(p.relative_to(root).as_posix(), p) for root in roots if root.is_dir()
             for p in sorted(root.rglob('*')) if p.is_file()]
    return sorted(set(files)) + [(p.name, p) for p in guides(game) + [Path(a) for a in also]]


def inputs(game, commit, cache, also=()):
    """The four-part key of a game as it is on disk now."""
    addons = hashlib.sha256()
    for name, path in addon_files(game, also):
        addons.update(f'{name}:{digest_file(path, cache)}\n'.encode())
    return dict(port_base_commit=commit[0], target_commit=commit[1], exe_sha256=digest_file(game['exe'], cache),
                addons_sha256=addons.hexdigest())


def stage_key(key, stage):
    return {k: v for k, v in key.items() if not (stage in RETAIL_STAGES and k == 'addons_sha256')}


def read_stamp(game):
    held = library.read(game['exe'].parent / STAMP)
    return dict(files=held.get('files', {}), stages=held.get('stages', {}))


def status(game, commit, stage, also=()):
    """('FRESH' | 'STALE', why, stamp, key)."""
    stamp = read_stamp(game)
    before = json.dumps(stamp['files'], sort_keys=True)
    key = inputs(game, commit, stamp['files'], also)
    held = stamp['stages'].get(stage)
    if not held:
        return 'STALE', 'never passed', stamp, key
    wanted = stage_key(key, stage)
    changed = [name for name, value in wanted.items() if held['inputs'].get(name) != value]
    if changed or held.get('verdict') != 'pass':
        return 'STALE', ', '.join(changed) + ' changed' if changed else 'last verdict failed', stamp, key
    if json.dumps(stamp['files'], sort_keys=True) != before:          # same content, new times: remember them
        library.write(game['exe'].parent / STAMP, stamp)
    return 'FRESH', held.get('utc', ''), stamp, key


def record(game, stamp, stage, key, verdict, note=''):
    stamp['stages'][stage] = dict(inputs=stage_key(key, stage), verdict=verdict, note=note,
                                  utc=datetime.now(timezone.utc).isoformat(timespec='seconds'))
    library.write(game['exe'].parent / STAMP, stamp)


def selected(args):
    keys = args.game or [k for k, g in library.LIB.items() if g.get('target')]
    games = []
    for key in keys:
        if key not in library.LIB or not library.LIB[key].get('target'):
            sys.exit(f'unknown game: {key}')
        game = dict(library.LIB[key], key=key)
        if args.exe:
            if len(keys) != 1:
                sys.exit('--exe needs exactly one --game')
            game['exe'] = Path(args.exe).resolve()
        if game['exe'].is_file():
            games.append(game)
        elif args.game:
            sys.exit(f'{key}: no executable at {game["exe"]}')
    return games


def command_line(template, game, out):
    """The template filled for this game; an option whose value the game lacks is left out with its name."""
    words = dict(exe=str(game['exe']), disc=str(game.get('source') or ''), out=str(out), entry=game.get('entry') or '',
                 image=str(game['root'] / game['image']) if game.get('image') else '',
                 gamedir=str(game['root'] / game['gameDir']) if game.get('gameDir') else '')
    line = []
    for word in template:
        filled = word.format(**words)
        if filled or not line or not line[-1].startswith('--'):
            line.append(filled)
        else:
            line.pop()
    return line


def isolated(out):
    """The environment of a run that writes only under out: no user data, no temp files elsewhere, no sound device."""
    for name in ('data', 'saves', 'tmp'):
        (out / name).mkdir(parents=True, exist_ok=True)
    return dict(os.environ, PORT_DATA_DIR=str(out / 'data'), TEMP=str(out / 'tmp'), TMP=str(out / 'tmp'),
                SDL_AUDIO_DRIVER='dummy', SDL_AUDIODRIVER='dummy')


def canary_one(target, game, template, timeout, stop):
    """One game's short headless boot on a desktop nobody sees."""
    from ref_xemu import HiddenProcess
    out = ROOT / '.work' / 'qa' / 'canary' / target
    out.mkdir(parents=True, exist_ok=True)
    began = time.monotonic()
    result = dict(console=target, game=game['key'])
    try:
        process = HiddenProcess(command_line(template, game, out), game['exe'].parent, isolated(out))
    except OSError as error:
        return dict(result, ok=False, why=str(error), seconds=0.0)
    while process.alive() and time.monotonic() - began < timeout and not stop:
        time.sleep(.2)
    code = ctypes.c_ulong()
    running = process.alive()
    ctypes.windll.kernel32.GetExitCodeProcess(process.pi.hProcess, ctypes.byref(code))
    process.stop(0)                                  # its own handle: only the process started here
    why = ('stopped: another console failed' if running and stop else f'still running after {timeout} s' if running
           else f'exit {code.value}')
    return dict(result, ok=not running and code.value == 0, why=why, seconds=round(time.monotonic() - began, 1))


def canary(args):
    table = library.INPUTS.get('canary', {})
    wave, missing = [], []
    for target, template in table.items():
        if args.only and target not in args.only:
            continue
        game = next((dict(g, key=k) for k, g in library.LIB.items()
                     if g.get('target') == target and k not in library.HELD and g['exe'].is_file()), None)
        if game:
            wave.append((target, game, template))
        else:
            missing.append(target)
    stop, results, began = [], [], time.monotonic()
    with ThreadPoolExecutor(max(1, len(wave))) as pool:
        waiting = {pool.submit(canary_one, *item, args.timeout, stop) for item in wave}
        while waiting:
            done, waiting = wait(waiting, return_when=FIRST_COMPLETED)
            for future in done:
                result = future.result()
                results.append(result)
                print(f"{'PASS' if result['ok'] else 'FAIL'} {result['console']:14} {result['game']:16} "
                      f"{result['why']} ({result['seconds']} s)", flush=True)
                if not result['ok'] and not stop:
                    stop.append(result['console'])
    for target in missing:
        print(f'NONE {target:14} no installed build')
    print(f"canary: {sum(r['ok'] for r in results)}/{len(results)} passed in {time.monotonic() - began:.1f} s")
    return 1 if stop or not results else 0


def main(argv=None):
    argv = list(sys.argv[1:] if argv is None else argv)
    tail = []
    if '--' in argv:
        argv, tail = argv[:argv.index('--')], argv[argv.index('--') + 1:]
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('action', choices=['check', 'stamp', 'run', 'canary'])
    ap.add_argument('--game', action='append')
    ap.add_argument('--stage', default='all', choices=['1', '2', '3', '4', 'all'])
    ap.add_argument('--exe')
    ap.add_argument('--also', action='append', default=[], help='another file that belongs to the add-on digest')
    ap.add_argument('--verdict', default='pass', choices=['pass', 'fail'])
    ap.add_argument('--note', default='')
    ap.add_argument('--timeout', type=float, default=90.0)
    ap.add_argument('--only', action='append', help='canary: only these consoles')
    args = ap.parse_args(argv)
    if args.action == 'canary':
        return canary(args)
    if args.action in ('stamp', 'run') and (not args.game or len(args.game) != 1):
        ap.error(f'{args.action} needs exactly one --game')
    began = time.perf_counter()
    games = selected(args)
    known = commits(games)
    stale = 0
    for game in games:
        fresh = True
        for stage in stages_of(game, args.stage):
            state, why, stamp, key = status(game, known[game['key']], stage, args.also)
            if args.action == 'stamp':
                record(game, stamp, stage, key, args.verdict, args.note)
                print(f"{game['key']}: stage {stage} stamped {args.verdict}")
                continue
            fresh = fresh and state == 'FRESH'
            print(f"{state} {game['key']:18} stage {stage}: {why}")
        if args.action == 'stamp':
            return 0
        stale += not fresh
        if args.action == 'run':
            if fresh:
                print(f"{game['key']}: skipped ({time.perf_counter() - began:.3f} s)")
                return 0
            if not tail:
                ap.error('run needs a command after --')
            out = ROOT / '.work' / 'qa' / game['key']
            code = subprocess.call(command_line(tail, game, out), timeout=max(args.timeout, 3600), env=isolated(out),
                                   creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0))
            for stage in stages_of(game, args.stage):
                stamp = read_stamp(game)
                key = inputs(game, known[game['key']], stamp['files'], args.also)
                record(game, stamp, stage, key, 'pass' if code == 0 else 'fail', args.note)
            return code
    print(f'{len(games) - stale} fresh, {stale} stale of {len(games)} in {time.perf_counter() - began:.3f} s')
    return 1 if stale else 0


if __name__ == '__main__':
    sys.exit(main())
