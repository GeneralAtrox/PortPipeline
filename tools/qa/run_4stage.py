"""Run the four QA stages for one installed game, or every six-console game, with one command.
Nearest existing: tools/qa/qa_incremental.py - tracks per-stage freshness stamps; this orchestrates Stages 1-4 end
to end, holds the shared vision model server, and stamps what passed.
  py -3.12 tools/qa/run_4stage.py --game <slug|key|all> [--stages 1,2,3,4] [--minutes 5]
        [--vlm-preset alienware-volume|interactive] [--endpoint URL] [--dry-run] [--force]
0 skips fresh stages; 1 boot; 2 level sweep; 3 one player and audio gate; 4 co-op, audio gate and netplay.
Model: LLAMA_SERVER, VLM_MODEL, VLM_MMPROJ; --endpoint is its failover. Exit 1 failed, 2 blocked; results in .work/qa4.
"""
import argparse
import gzip
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import time
from types import SimpleNamespace

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
sys.path += [str(ROOT / 'tools'), str(ROOT / 'tools/qa'), str(ROOT / 'tools/blackbox')]
import qa_incremental                                                    # noqa: E402
from tools import bounded                                                # noqa: E402

if sys.path[0] == str(ROOT / 'tools'):      # qa_incremental put it first, where tools/wave.py hides Python's wave
    sys.path.pop(0)
library = qa_incremental.library
TARGETS = ('dreamcast_sh4', 'saturn_sh2', 'gamecube_ppc', 'gba_arm7', 'xbox_x86', 'xbox360_ppc')
LOCAL_PORT = 11558


class Stop(Exception):
    """Stop(status, note): FAIL (stamped), BLOCKED (the stage could not judge the game) or N/A."""


class Model:
    """The one vision model server every Stage 3 and 4 shares, started at the first that needs it."""

    def __init__(self, args):
        import magnus_vlm as presets
        exe = os.environ.get('LLAMA_SERVER', 'llama-server')
        model = str(Path(os.environ.get('VLM_MODEL', presets.MODEL)).resolve())
        mmproj = str(Path(os.environ.get('VLM_MMPROJ', presets.MMPROJ)).resolve())
        self.args, self.held, self.urls, self.why = args, None, None, ''
        self.settings = SimpleNamespace(
            server=shutil.which(exe) or exe, model=model, mmproj=mmproj, local=True, host='', port=LOCAL_PORT,
            remote_port=LOCAL_PORT, alias='lumine2-en', lookup_ngram_min=0, draft_max=8,
            log=str(args.out / 'llama.log'), silence=60, load_timeout=240, **presets.PRESETS[args.vlm_preset])

    def endpoints(self):
        if self.urls is None:
            self.urls = [self.args.endpoint] if self.args.endpoint else []
            try:
                if not self.args.dry_run:
                    files = (self.settings.server, self.settings.model, self.settings.mmproj)
                    if missing := [f for f in files if not Path(f).is_file()]:
                        raise OSError(f'missing {", ".join(missing)}')
                    import magnus_vlm
                    self.held = magnus_vlm.Server(self.settings).__enter__()
                self.urls.insert(0, f'http://127.0.0.1:{LOCAL_PORT}')
            except (OSError, RuntimeError, TimeoutError) as error:
                self.why = str(error)
        if not self.urls:
            raise Stop('BLOCKED', f'no model server ({self.why}) and no --endpoint')
        return self.urls


def choose(name):
    """The six consoles' games asked for, each with its qa_scenes manifest and blackbox guide if it has one."""
    scenes = {p: library.read(p) for p in sorted((ROOT / 'tests/qa_scenes').glob('*.json'))}
    guides = sorted((ROOT / 'tools/blackbox/guides').glob('*/*.json'))
    games = []
    for key, entry in ((k, e) for k, e in library.LIB.items() if e.get('target') in TARGETS):
        scene = next((p for p, data in scenes.items() if data.get('catalogue', p.stem) == key), None)
        names = {key, entry['root'].name.lower() if entry.get('root') else '', scene.stem if scene else key}
        guide = next((p for p in guides if p.stem.lower() in names and p.parent.name == entry['console']), None)
        slug = scene.stem if scene else guide.stem if guide else key
        wanted = name.lower() in (key.lower(), slug.lower())
        if wanted or name == 'all' and entry['exe'].is_file() and key not in library.HELD:
            games.append(dict(entry, key=key, scene=scene, guide=guide, slug=slug))
    if not games:
        raise SystemExit(f'unknown six-console game: {name}')
    return games


def with_addons(words, on):
    """The launch words with the stage's add-on switch; off drops the guide's --addon choices too."""
    out, words = [], iter(words)
    for word in words:
        drop = word == '--addons' or (word == '--addon' and not on)
        next(words, None) if drop else out.append(word)
    return out + ['--addons', 'on' if on else 'off']


def stage_guide(game, on, players):
    """(a copy of the guide with the add-on switch set, the launch words its boot block uses)."""
    data = library.read(game['guide']) if game['guide'] else dict(game=game['slug'], console=game['console'])
    coop = data.setdefault('coop', {})
    coop['launch'] = with_addons(coop.get('launch', []), on)
    for name, block in coop.items():
        if name.startswith('boot') and isinstance(block, dict) and 'launch' in block:
            block['launch'] = with_addons(block['launch'], on)
    boot = coop.get(f'boot_{players}p') or coop.get('boot') or {}
    return data, boot.get('launch', coop['launch'])


class Stage:
    """What one stage of one game runs, or in a dry run only prints."""

    def __init__(self, args, game, number, model):
        self.args, self.game, self.number, self.model = args, game, number, model
        self.dir = args.out / game['slug'] / f'stage{number}'
        self.dry, self.notes = args.dry_run, []
        self.exe, self.disc, self.extra = game['exe'], game['source'], []
        if game['console'] == 'xbox360':
            self.disc = game['root'] / game['image']
            self.extra = ['--entry', game['entry'], '--game-dir', game['root'] / game['gameDir']]
        if not self.dry:
            shutil.rmtree(self.dir, ignore_errors=True)
            self.dir.mkdir(parents=True)

    def step(self, name, tool, arguments, timeout):
        """Run one tool hidden, its tree killed at the bound or on Ctrl-C; its exit code, None in a dry run."""
        argv = [sys.executable, '-B', str(ROOT / tool), *map(str, arguments)]
        if self.dry:
            print(f'stage {self.number} {name}: {subprocess.list2cmdline(argv)}', flush=True)
            return None
        end = time.monotonic() + timeout
        with (self.dir / f'{name}.log').open('wb') as sink:
            proc = subprocess.Popen(argv, cwd=ROOT, stdin=subprocess.DEVNULL, stdout=sink, stderr=subprocess.STDOUT,
                                    creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0))
            try:                              # polled: a blocking wait does not see Ctrl-C on Windows
                while proc.poll() is None and time.monotonic() < end:
                    time.sleep(0.2)
                return 124 if proc.poll() is None else proc.returncode
            finally:
                if proc.poll() is None:
                    bounded.kill_tree(proc.pid)
                    proc.wait(60)

    def guide(self, path, data):
        """Write a derived guide; the tools load it through an absolute --game."""
        if not self.dry:
            path.parent.mkdir(parents=True, exist_ok=True)
            path.with_name(path.name + '.json').write_text(json.dumps(data, indent=1), encoding='utf-8')
        return path


def coop_problems(summary, minutes):
    """What blackbox_coop.py's summary says went wrong: it exits 0 whatever happened."""
    if not summary or summary.get('crashed') or summary.get('fault') or summary.get('fault_lines'):
        raise Stop('FAIL', f"crash or fault: {summary.get('fault') or 'see game/run.log'}")
    if minutes and summary['vlm_errors'] * 2 > summary['rounds']:
        raise Stop('BLOCKED', f"the model failed {summary['vlm_errors']} of {summary['rounds']} calls")
    if summary['game_vblanks'] < minutes * 3600:
        raise Stop('FAIL', f"played only {summary['game_vblanks']} of {int(minutes * 3600)} vertical blanks")


def stage1(ctx):
    game = ctx.game
    if not game['guide']:
        raise Stop('BLOCKED', 'no guide in tools/blackbox/guides')
    data, _ = stage_guide(game, False, 1)
    common = ['--console', game['console'], '--exe', ctx.exe, '--disc', ctx.disc, '--players', 1]
    if game['console'] == 'xbox360':          # the mapper has no --entry: run the guide's boot script, no model
        ctx.step('boot', 'tools/blackbox/blackbox_coop.py', [*common, *ctx.extra, '--out', ctx.dir, '--game',
                 ctx.guide(ctx.dir / 'guide', data), '--minutes', 0, '--mock', 'scripted', '--no-record'], 900)
        if not ctx.dry:
            coop_problems(library.read(ctx.dir / 'summary.json'), 0)
        ctx.notes.append('guide boot check (the mapper cannot start an Xbox 360 build)')
        return
    maps = ctx.args.out / 'maps' / game['slug']         # the self map is kept here between runs
    common += ['--out', maps, '--game', ctx.guide(maps / game['slug'], data)]
    kept = maps / f"{game['slug']}_self_map.json"
    stale = not kept.is_file() or kept.stat().st_mtime < game['guide'].stat().st_mtime
    if stale and ctx.step('distill', 'tools/blackbox/blackbox_mapper.py', ['distill', *common], 900):
        raise Stop('FAIL', 'the boot route did not record (distill.log)')
    if ctx.step('verify', 'tools/blackbox/blackbox_mapper.py', ['verify', *common], 600):
        raise Stop('FAIL', 'the self map replay did not reach the gate (verify.log)')


def stage2(ctx):
    game, slug = ctx.game, ctx.game['slug']
    if not game['scene']:
        raise Stop('BLOCKED', 'no tests/qa_scenes manifest')
    levels = ROOT / '.work/level_sweep' / f'{slug}_levels.json'
    stale = not levels.is_file() or levels.stat().st_mtime < game['scene'].stat().st_mtime
    if stale or library.read(levels).get('status') != 'ready':
        ctx.step('level_finder', 'tools/qa/level_finder.py', [slug], 1800)
    if not ctx.dry and library.read(levels).get('status') != 'ready':
        raise Stop('BLOCKED', f"level manifest not ready: {library.read(levels).get('reason') or 'level_finder.log'}")
    out = ctx.dir / 'sweep'
    code = ctx.step('level_sweep', 'tools/qa/level_sweep.py', [slug, '--save-checkpoints', '--ref-compare', 'all',
                    '--triage-on-flag', 'passes,rdc', '--out', out], 4 * 3600)
    if ctx.dry:
        return
    rows = library.read(out / 'level_sweep.json').get('levels', [])
    failed = [row['id'] for row in rows if row['status'] == 'FAIL']
    for row in rows:                          # a passing level's state and GPU pack are spent
        if row['status'] == 'PASS' and row.get('checkpoint'):
            shutil.rmtree((out / row['checkpoint']).parent, ignore_errors=True)
    if code or failed or not rows:
        raise Stop('FAIL', f"{len(failed)} of {len(rows)} levels fail {' '.join(failed[:8])} (exit {code}, {out})")
    ctx.notes.append(f"{len(rows)} levels, {sum(row['status'] == 'WARN' for row in rows)} WARN")


def play(ctx, players, on):
    """A model-played run, then the audio and log gate on a replay of its recording."""
    minutes, urls = ctx.args.minutes, ctx.model.endpoints()
    data, launch = stage_guide(ctx.game, on, players)
    common = ['--exe', ctx.exe, '--disc', ctx.disc, '--console', ctx.game['console']]
    code = ctx.step('coop', 'tools/blackbox/blackbox_coop.py', [*common, '--out', ctx.dir, '--game',
                    ctx.guide(ctx.dir / 'guide', data), '--players', players, '--minutes', f'{minutes:g}',
                    '--parallel', ctx.model.settings.parallel, *(w for url in urls for w in ('--endpoint', url)),
                    *ctx.extra], int(900 + minutes * 600))
    recording, stop = ctx.dir / 'session.ptrec', '<last vblank>'
    if not ctx.dry:
        if code:
            down = 'no endpoint answers' in (ctx.dir / 'coop.log').read_text(errors='replace')
            raise Stop('BLOCKED' if down else 'FAIL', f'blackbox_coop exit {code} (coop.log)')
        coop_problems(library.read(ctx.dir / 'summary.json'), minutes)
        recording.write_bytes(gzip.decompress((ctx.dir / 'session.ptrec.gz').read_bytes()))
        last = json.loads((ctx.dir / 'rounds.jsonl').read_text().splitlines()[-1])
        stop = last['vblank'] + last['ran']
    words = (f'--arg={word}' for word in ['--pads', players, *launch, *ctx.extra])
    code = ctx.step('gate', 'tools/qa/log_and_audio_gate.py', [*common, '--log', ctx.dir / 'game/run.log',
                    '--rounds', ctx.dir / 'rounds.jsonl', '--replay', recording, '--out', ctx.dir / 'replay',
                    '--stop-at', stop, *words], 1200)
    if code:
        raise Stop('FAIL' if code == 1 else 'BLOCKED', f'audio and log gate exit {code}: {ctx.dir / "gate.log"}')
    return recording, stop, launch


def stage4(ctx):
    game = ctx.game
    guide = library.read(game['guide']) if game['guide'] else {'players': 1}
    if guide.get('players') == 1:
        raise Stop('N/A', 'no guide says the game is multiplayer')
    recording, stop, launch = play(ctx, min(4, guide.get('players', 4)), True)
    manifest = library.read(game['scene']) if game['scene'] else {}
    if not manifest.get('net') or game['console'] not in ('dreamcast', 'xbox'):
        ctx.notes.append('netplay not checked: no manifest declares a peer transport')
        return
    extra = ['--replay', str(recording), *map(str, launch)]     # not scene["replay"]: the gate wants a scripted one
    if ctx.dry:
        print(f'stage 4 netplay: qa_gates.lockstep on 2 peers, stop {stop}: {subprocess.list2cmdline(extra)}')
        return
    from tools import qa_gates, qa_sweep
    folder = ctx.dir / 'netplay'
    folder.mkdir()
    scene, paths = dict(id='netplay', frame=stop, pads=[]), dict(exe=ctx.exe, source=ctx.disc)
    result = qa_gates.lockstep(qa_sweep.Runner(manifest, scene, paths, folder, 1200, extra))
    if result['status'] != 'PASS':
        raise Stop('FAIL', f"netplay: {', '.join(result['issues'] + result['missing'])}")
    ctx.notes.append('netplay: 2 peers, no desync')


RUNNERS = {'1': stage1, '2': stage2, '3': lambda ctx: play(ctx, 1, False), '4': stage4}


def one_stage(args, game, number, model):
    began = time.monotonic()
    try:
        ctx = Stage(args, game, number, model)
        RUNNERS[number](ctx)
        status, note = 'PASS', '; '.join(ctx.notes)
        if not ctx.dry:                       # a passing run's unpacked recording, replay and peers are spent
            (ctx.dir / 'session.ptrec').unlink(missing_ok=True)
            for name in ('replay', 'netplay'):
                shutil.rmtree(ctx.dir / name, ignore_errors=True)
    except Stop as stop:
        status, note = stop.args
    except (OSError, ValueError, KeyError, IndexError, subprocess.SubprocessError) as error:
        status, note = 'FAIL', f'{type(error).__name__}: {error}'[:300]
    return dict(status=status, note=note, seconds=round(time.monotonic() - began, 1))


def write_report(out, rows):
    out.mkdir(parents=True, exist_ok=True)
    (out / 'qa_4stage_summary.json').write_text(json.dumps(dict(schema='phangrade.qa4.v1', games=rows), indent=1))
    lines = [f"- {row['slug']} ({row['console']}) stage {s}: **{r['status']}** ({r['seconds']} s) {r['note']}".rstrip()
             for row in rows for s, r in row['stages'].items()]
    (out / 'QA_4STAGE_REPORT.md').write_text('# Four-stage QA\n\n' + '\n'.join(lines) + '\n', encoding='utf-8')


def game_run(args, game, commit, wanted, model, rows):
    """Stage 0 then each wanted stage of one game; a stage that passes or fails is stamped."""
    built, dry = game['exe'].is_file(), args.dry_run
    rows.append(row := dict(game=game['key'], slug=game['slug'], console=game['target'], stages={}))
    also = [game['guide']] if game['guide'] and game['guide'] not in qa_incremental.guides(game) else []
    if dry:
        print(f"# {game['key']} ({game['slug']}, {game['target']})")
    for number in wanted:
        state, why, _, key = (qa_incremental.status(game, commit, number, also) if built
                              else ('STALE', 'no executable', None, None))
        if dry:
            print(f'stage 0 qa_incremental {number}: {state} ({why}){" forced" if args.force else ""}')
        if state == 'FRESH' and not args.force:
            result = dict(status='FRESH', note=f'passed {why}', seconds=0)
        elif not built and not dry:
            result = dict(status='BLOCKED', note=f"no executable at {game['exe']}", seconds=0)
        elif number in ('3', '4') and row['stages'].get('1', {}).get('status') == 'FAIL':
            result = dict(status='BLOCKED', note='Stage 1 failed', seconds=0)
        else:
            result = one_stage(args, game, number, model)
            if not dry and result['status'] in ('PASS', 'FAIL'):
                stamp = qa_incremental.read_stamp(game)
                qa_incremental.record(game, stamp, number, key, result['status'].lower(), result['note'])
        row['stages'][number] = result
        if not dry:
            print(f"{result['status']:7} {game['key']:18} stage {number}: {result['note']}", flush=True)
            write_report(args.out, rows)
        elif result['status'] in ('BLOCKED', 'N/A'):
            print(f"stage {number}: {result['status']} {result['note']}")


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--game', required=True, help='a qa_scenes slug, a library key, or all')
    ap.add_argument('--stages', default='1,2,3,4')
    ap.add_argument('--minutes', type=float, default=5.0, help='game minutes of Stages 3 and 4')
    ap.add_argument('--vlm-preset', choices=('alienware-volume', 'interactive'), default='alienware-volume')
    ap.add_argument('--endpoint', help='a second model server for failover, or the only one')
    ap.add_argument('--out', type=lambda p: Path(p).resolve(), default=ROOT / '.work/qa4')
    ap.add_argument('--dry-run', action='store_true', help='print what would run; start nothing')
    ap.add_argument('--force', action='store_true', help='run stages that are fresh')
    args = ap.parse_args(argv)
    wanted = sorted({s.strip() for s in args.stages.split(',') if s.strip()})
    if not wanted or set(wanted) - set(RUNNERS):
        ap.error('--stages takes numbers from 1 to 4')
    games = choose(args.game)
    commits = qa_incremental.commits(games)
    model, rows = Model(args), []
    if not args.dry_run:
        temp = args.out / 'tmp'
        temp.mkdir(parents=True, exist_ok=True)
        os.environ.update(TEMP=str(temp), TMP=str(temp), SDL_AUDIODRIVER='dummy')     # every child's
    elif set(wanted) & {'3', '4'}:
        import magnus_vlm
        print('stage 0 model server:', subprocess.list2cmdline(magnus_vlm.server_command(model.settings)))
    try:
        for game in games:
            game_run(args, game, commits[game['key']], wanted, model, rows)
    except KeyboardInterrupt:
        print('interrupted', file=sys.stderr)
        return 130
    finally:
        if model.held:
            model.held.__exit__()
    if args.dry_run:
        return 0
    print(args.out / 'QA_4STAGE_REPORT.md')
    states = {r['status'] for row in rows for r in row['stages'].values()}
    return 1 if 'FAIL' in states else 2 if 'BLOCKED' in states else 0


if __name__ == '__main__':
    sys.exit(main())
