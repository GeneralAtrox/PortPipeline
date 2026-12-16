"""Hand off a forced scene to the existing step player and replay its marked vblanks.

Nearest existing: blackbox_coop.py plays a timed team session without per-level snapshot comparisons.
"""
from contextlib import contextmanager
import json
from pathlib import Path
from types import SimpleNamespace

from port.tools.ptrec_to_fcmr import read_ptrec
from tools.blackbox import blackbox_coop as coop
from blackbox_pool import VlmEndpointPool
from tools.qa import lockstep_snapshot_runner as lockstep, log_and_audio_gate, rig_sanity_gate
from tools.qa import ref_backends, sweep_options, sweep_report

TAGS = ('none', 'glare', 'clipping', 'stuck', 'folded-mesh', 'flicker', 'missing-texture', 'other')
PERIOD = 5


@contextmanager
def server(args):
    model = sweep_options.Model(args)
    pool = None
    try:
        pool = VlmEndpointPool(model.endpoints(), parallel=model.settings.parallel)
        if not pool.check():
            raise sweep_options.Stop('BLOCKED', 'no VLM endpoint answers /health')
        yield pool
    finally:
        if pool:
            pool.close()
        if model.held:
            model.held.__exit__()


def launch(runner):
    """Options shared by the step player and the replay, including this level's RAM/VFS redirects."""
    extra = [*runner.extra_args, '--addons', 'off', '--size', '640x480']
    scene = runner.scene
    state = scene.get('seed_state') if scene.get('replay') else scene.get('state')
    if state:
        extra += ['--state-load', f"1:{Path(__file__).resolve().parents[2] / state}"]
    if runner.console == 'xbox360':
        from tools.qa_sweep import LIB
        game = runner.game
        entry = LIB.get(game.get('catalogue', game['game']), {})
        if 'entry' in entry:
            extra += ['--entry', entry['entry']]
        if 'game_dir' in runner.paths:
            extra += ['--game-dir', runner.paths['game_dir']]
    return extra


def play(args, runner, pool, boot, start, row, marks):
    out = runner.out / 'play'
    route = coop.game_route(args.slug, runner.console)
    opts = SimpleNamespace(slot=0, hedge=2.5, anomaly_tags=TAGS, model_id=args.vlm_model if args.vlm_url else None,
                           players=1, max_rounds=args.vlm_decisions, no_ahead=True, continue_template=None,
                           keyframes=4, every=15)
    team, director, hud, keys, stats = coop.setup_play(opts, route, pool, in_play=True)
    extra = [*launch(runner), '--replay', boot, '--replay-until', str(start)]
    source = runner.paths.get('image', runner.paths['source'])
    player = coop.StepGame(runner.paths['exe'], out, source, console=runner.console, players=1,
                           watchdog=args.timeout, record=True, extra=extra)
    row['decisions'] = []
    with player as game, (out / 'rounds.jsonl').open('w', encoding='utf-8') as log:
        game.advance(1)
        game.advance(start - game.vblank)
        if game.vblank != start:
            raise ValueError(f'step handoff reached vblank {game.vblank}, expected {start}')
        coop.play(opts, game, team, director, hud, keys, log, float('inf'), stats)
        recording = game.emit(out / 'session')
    rounds = (out / 'rounds.jsonl').read_text(encoding='utf-8').splitlines()
    for i, line in enumerate(rounds, 1):
        decision = json.loads(line)
        row['decisions'].append(decision)
        tag, vb = decision['anomaly'], decision['seen']
        if tag and tag != 'none':
            marks.setdefault(vb, []).append(tag)
            row['vlm_findings'].append(dict(vblank=vb, tag=tag))
        if i % PERIOD == 0 or i == len(rounds):
            end = decision['vblank'] + decision['ran']
            marks.setdefault(end, []).append('periodic' if i % PERIOD == 0 else 'end')
    if team.errors or len(rounds) != args.vlm_decisions:
        row['issues'].append('VLM_ERROR')
    if row['vlm_findings']:
        row.setdefault('warnings', []).append('VLM_ANOMALY')
    return recording


def gates(folder, point):
    """Judge draws at the marked step and the replay through it (audio_oracle needs at least 250 ms)."""
    native = folder / 'port'
    try:
        rig = rig_sanity_gate.analyse([native])
        (folder / 'rig.json').write_text(json.dumps(rig, indent=1), encoding='utf-8')
        point['rig'] = rig['verdict']
    except ref_backends.ERRORS as error:
        point['errors'].append(f'rig: {error}')
    try:
        audio = log_and_audio_gate.evaluate(log=folder / 'game.log', audio=folder / 'replay.wav')
        (folder / 'audio_log.json').write_text(json.dumps(audio, indent=1), encoding='utf-8')
        point['audio_log'] = 'FAIL' if not audio['pass'] else 'WARN' if audio['warnings'] else 'PASS'
    except ref_backends.ERRORS as error:
        point['errors'].append(f'audio/log: {error}')


def capture(args, runner, recording, vb, reasons):
    folder = runner.out / f'v{vb}'
    point = dict(vblank=vb, reasons=reasons, folder=folder.relative_to(args.out).as_posix(),
                 errors=[], rig='INCOMPLETE', audio_log='INCOMPLETE')
    # The image observed at V is the first exported step after base V-1.
    command = ['--port', runner.paths['exe'], '--disc', runner.paths['source'], '--input', recording,
               '--out', folder, '--vblank', vb - 1, '--frames', 1, '--timeout', args.timeout]
    command += ['--helper', args.emu_helper] if args.qasnap_compare else ['--capture-only']
    extra = [*launch(runner), '--no-dialog', '--settings', 'none', '--present', 'tick', '--pads', '1',
             '--audio-dump', folder / 'replay.wav']
    command += [f'--port-arg={word}' for word in extra]
    try:
        code = lockstep.main(list(map(str, command)))
        result = json.loads((folder / 'summary.json').read_text(encoding='utf-8'))
        point['parity'] = result['parity']
        if code == 2:
            point['errors'].append(result.get('error', 'incomplete snapshot'))
        if args.qasnap_compare and 'passes' in result['checked']:
            sweep_report.measure(folder, point)
        elif args.qasnap_compare and not point['errors']:
            point['errors'].append('missing pass comparison')
    except ref_backends.ERRORS as error:
        point['errors'].append(str(error))
    gates(folder, point)
    verdicts = (point['rig'], point['audio_log'])
    failed = point['errors'] or 'FAIL' in verdicts or point.get('parity') is False
    point['status'] = 'FAIL' if failed else 'WARN' if 'WARN' in verdicts else 'PASS'
    return point


def checkpoints(args, runner, row, pool):
    boot = runner.out / 'checkpoint/session.ptrec'
    if not boot.is_file():
        boot = next((runner.out / 'capture/scene').glob('*.ptrec'), boot)
    _, start = read_ptrec(boot)
    if not start:
        raise ValueError('empty boot recording')
    marks = {}
    row.update(vlm_findings=[], checkpoints=[])
    recording = play(args, runner, pool, boot, start, row, marks) if args.vlm_play else boot
    if not marks:
        marks[start] = ['level']
    row['recording'] = recording.relative_to(args.out).as_posix()
    if runner.console != 'dreamcast':
        row['issues'].append('SNAPSHOT_UNSUPPORTED')
        row['error'] = f'{runner.console}: lockstep snapshot runner currently requires Dreamcast QASNAP01'
        return
    for vb, reasons in marks.items():
        point = capture(args, runner, recording, vb, reasons)
        row['checkpoints'].append(point)
        if point['status'] != 'PASS':
            key = 'issues' if point['status'] == 'FAIL' else 'warnings'
            row.setdefault(key, []).append(f'CHECKPOINT_{vb}')
    sweep_report.aggregate(row)
