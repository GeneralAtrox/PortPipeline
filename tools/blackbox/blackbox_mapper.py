"""Turn the way a run got from boot to play into a cached route, and verify it again with no model.
Nearest existing: tools/blackbox/blackbox_session.py - decides each menu press with a model; this keeps the presses
that worked (<game>_self_map.json and its .ptrec) and replays them.

  distill  the guide's boot script, plus a coop run's menu taps with --rounds rounds.jsonl, becomes the self map;
           it is run once to write <game>_route.ptrec.gz and keep a small picture of the gate
  verify   port.exe replays the recording headless to the gate (--replay, --stop-at) and the picture there is compared
           with the kept one: 0 model calls, a few seconds
  import-trace  a proven run's own input trace (menu.json, actions.jsonl, steps.jsonl or a NAME@vblank+n file) becomes
           the tracked guide guides/<console>/<game>.json, and with --scene the manifest tests/qa_scenes/<game>.json

  py -3.12 tools/blackbox/blackbox_mapper.py distill --exe PORT.EXE --disc GAME.cue --out DIR [--players 4]
  py -3.12 tools/blackbox/blackbox_mapper.py verify  --exe PORT.EXE --disc GAME.cue --out DIR
  py -3.12 tools/blackbox/blackbox_mapper.py import-trace --game SLUG --console dreamcast --trace menu.json \\
      --until 4483 [--spec SPEC.json] [--scene title=600:640 --scene level_1=4700:4740]
"""
import argparse
import base64
import gzip
import io
import json
import re
import shutil
import subprocess
import sys
import time
from pathlib import Path

import numpy as np
from PIL import Image

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))

from blackbox_coop import boot_script, events, pack, run_to         # noqa: E402
from blackbox_profiles import CONSOLE_PROFILES, canonical_console, load_game_route  # noqa: E402
from blackbox_step import HOST_BITS, NO_WINDOW, StepGame, console_args  # noqa: E402
from coop_macro import TAP_HOLD                                      # noqa: E402
from cycle_guard import changed_pct, thumb                           # noqa: E402

GATE_PCT = 10.0        # thumbnail pixels that may differ at the gate
AFTER = 30             # blanks past the last press before the gate may be taken
ROOT = HERE.parents[1]
STICKS = dict(N='LSUP', S='LSDOWN', W='LSLEFT', E='LSRIGHT')   # the names an Xbox 360 run's plans use


def menu_taps(rounds, actions, players):
    """A coop run's taps up to its first plan in play, as per-player events; and where they end."""
    pads, end = [[] for _ in range(players)], 0
    for line in Path(rounds).read_text().splitlines():
        row = json.loads(line)
        if row['phase'] == 'play':
            break
        for p, plan in enumerate(row['sent'][:players]):
            pads[p] += [(b, row['vblank'], row['vblank'] + TAP_HOLD) for b in actions.get(plan[0], [])]
        end = row['vblank'] + row['ran']
    return pads, end


def self_map(args):
    return Path(args.out) / f'{args.game}_self_map.json'


def distill(args):
    route = load_game_route(args.game, console=args.console, run_dir=HERE)
    boot = boot_script(route, args.players)
    scripts = [events(s) for s in boot['pads'][:args.players]]
    scripts += [[]] * (args.players - len(scripts))
    gate = args.gate or boot['until']
    if args.rounds:
        taps, end = menu_taps(args.rounds, route['actions'], args.players)
        scripts, gate = [a + b for a, b in zip(scripts, taps)], max(gate, end)
    gate = max([gate] + [b + AFTER for s in scripts for _, _, b in s if b <= gate])
    launch = boot.get('launch', route['coop'].get('launch', []))
    out = Path(args.out).resolve()
    out.mkdir(parents=True, exist_ok=True)
    began = time.time()
    with StepGame(args.exe, out / 'record', args.disc, players=args.players, extra=launch, record=True,
                  console=args.console) as game:
        game.advance(1)
        run_to(game, gate, scripts)
        picture = game.rgb((320, 240))
        pack(game.emit(out / f'{args.game}_route'))
        gate = game.vblank
    shutil.rmtree(out / 'record', ignore_errors=True)
    buffer = io.BytesIO()
    picture.save(buffer, 'PNG')
    data = dict(game=args.game, console=args.console, players=args.players, gate=gate, launch=launch,
                pads=[','.join(f'{n}@{a}+{b - a}' for n, a, b in s) for s in scripts], ptrec=f'{args.game}_route.ptrec.gz',
                picture=base64.b64encode(buffer.getvalue()).decode(), record_s=round(time.time() - began, 1))
    self_map(args).write_text(json.dumps(data, indent=1))
    print(json.dumps(dict(self_map=str(self_map(args)), gate=gate, record_s=data['record_s'])))
    return 0


def verify(args):
    data = json.loads(self_map(args).read_text())
    out = Path(args.out).resolve() / 'verify'
    shutil.rmtree(out, ignore_errors=True)
    out.mkdir(parents=True)
    began = time.time()
    recording = out / 'route.ptrec'
    recording.write_bytes(gzip.decompress((self_map(args).parent / data['ptrec']).read_bytes()))
    disc = Path(args.disc).resolve() if args.disc else None
    command = [str(Path(args.exe).resolve()), *console_args(data.get('console', args.console), disc), '--pads',
               str(data['players']), '--data-directory',
               str(out / 'data'), '--log', str(out / 'run.log'), '--replay', str(recording),
               '--scene-dump-at', str(data['gate']), '--scene-dir', str(out / 'scene'), '--scene-state', 'off',
               '--stop-at', str(data['gate']), *data['launch']]
    try:
        code = subprocess.run(command, cwd=Path(args.exe).resolve().parent, stdout=subprocess.DEVNULL,
                              stderr=subprocess.STDOUT, creationflags=NO_WINDOW, timeout=args.timeout).returncode
    except subprocess.TimeoutExpired:            # run() has already ended the process it started
        code = 'timeout'
    pictures = sorted((out / 'scene').glob('*.bmp'))
    differ = 100.0
    if pictures:
        with Image.open(pictures[-1]) as image, Image.open(io.BytesIO(base64.b64decode(data['picture']))) as kept:
            differ = changed_pct(np.asarray(thumb(image)), np.asarray(thumb(kept)))
    ok = code == 0 and differ <= GATE_PCT
    result = dict(ok=ok, exit=code, gate=data['gate'], differ_pct=round(differ, 2), vlm_calls=0,
                  seconds=round(time.time() - began, 1))
    print(json.dumps(result))
    if ok:
        shutil.rmtree(out, ignore_errors=True)
    return 0 if ok else 1


def text_events(text):
    """'START@350+8,A@500,...' -> [(button, first vblank, vblanks held)]; a missing hold is 6, as the port takes it."""
    out = []
    for item in text.split(','):
        name, at, hold = re.fullmatch(r'\s*(?:[Pp]1\.)?(\w+)@(\d+)(?:\+(\d+))?\s*', item).groups()
        out.append((name.upper(), int(at), int(hold or 6)))
    return out


def held(keys, at, hold):
    """'UP+LSUP' held for hold blanks from at, one event per button; '-' is nothing."""
    return [(STICKS.get(k, k), at, hold) for k in keys.upper().split('+') if k != '-' and hold > 0]


def row_events(row):
    """One trace record: absolute intervals [[first, after, keys]], a plan [[keys, n]] from v, or a stepped run's
    inputs [[n, keys]] that end at v."""
    if 'intervals' in row:
        return [e for a, b, keys in row['intervals'] for e in held(keys, a, b - a)]
    if 'plan' in row:
        steps, at = [(n, keys) for keys, n in row['plan']], row['v']
    else:
        steps = [(n, keys) for n, keys in row['inputs']]
        at = row['v'] - sum(n for n, _ in steps)
    out = []
    for n, keys in steps:
        out += held(keys, at, n)
        at += n
    return out


def trace_events(spec):
    """FILE or FILE::OFFSET (vblanks added to every press) -> events."""
    path, _, offset = str(spec).partition('::')
    path = Path(path)
    text = path.read_text(encoding='utf-8-sig')
    if path.suffix == '.json':
        events = row_events(json.loads(text))
    elif path.suffix == '.jsonl':
        events = [e for line in text.splitlines() if line.strip() for e in row_events(json.loads(line))]
    else:
        events = text_events(text.strip())
    return [(name, at + int(offset or 0), hold) for name, at, hold in events]


def script(events):
    return ','.join(f'{name}@{at}+{hold}' for name, at, hold in events)


def boot_block(events, until, in_play, note):
    """coop.boot: 'input' is the proven --input script word for word; 'pads' is the same for step pads, and leaves
    out any name a step pad does not have."""
    lost = sorted({n for n, _, _ in events if n not in HOST_BITS})
    if lost:
        note += f" Left out of pads: {', '.join(lost)} (in input)."
    return dict(until=until, in_play=in_play, pads=[script([e for e in events if e[0] in HOST_BITS])],
                input=script(events), note=note.strip())


def action_table(buttons):
    """'WAIT' -> [], 'UP_LEFT' -> ['UP', 'LEFT']; a pad's own name ('CAM_LEFT') stays whole."""
    return {b: [] if b == 'WAIT' else [b] if b in HOST_BITS else b.split('_') for b in buttons}


def build_guide(args, spec, old):
    """The guide in the DynamiteCop.json schema. What a kept guide already says about controls, rules, camera and
    roles stays; a spec file replaces it."""
    console = canonical_console(args.console)
    profile = CONSOLE_PROFILES[console]
    have = dict(old, **spec)
    controls = have.get('controls') or profile['controls']
    kept = None if 'controls' in spec else old.get('actions')    # new controls make new actions
    actions = spec.get('actions') or kept or action_table(controls['buttons'])
    unknown = sorted({b for names in actions.values() for b in names} - set(HOST_BITS))
    if unknown:
        raise SystemExit(f'actions name buttons a step pad does not have: {unknown}')
    coop = dict(image=dict(play=[320, 240], menu=[256, 192]), hud=dict(columns=1, height=70),
                roles=[dict(name=f'P{n}', text=f'You are Player {n}. Follow the rules.', temperature=0.2 * n,
                            seed=101 * n) for n in range(1, 5)], launch=[])
    coop.update(old.get('coop', {}))
    coop.update(spec.get('coop', {}))
    return dict(
        game=args.game, title=have.get('title', args.game), console=console,
        schema='s is the scene, a is the action (one input for ONE player).',
        frame_size=have.get('frame_size', profile['frame_size']),
        camera=have.get('camera', dict(enabled=False)), controls=controls, actions=actions,
        frames=have.get('frames', dict(move=22, attack=8, jump=12, menu=6, settle=6)),
        steps=have.get('steps', [dict(id='menus', goal='Get through logos, title and menus.'),
                                 dict(id='play', goal='Play.')]),
        rules=have.get('rules', profile['system_role']), coop=coop)


def scene_list(args, events):
    """--scene ID=FRAME[:VBLANK]: each scene replays the script's presses up to its own vblank."""
    out = []
    for item in args.scene:
        name, _, at = item.partition('=')
        frame, _, vblank = at.partition(':')
        frame, last = int(frame), int(vblank or frame)
        scene = dict(id=name, frame=frame, fast=name == 'title', world=name in ('level_1', 'arena'),
                     input=script([e for e in events if e[1] < last]))
        if name == 'level_1':
            scene['stems'] = ['music', 'sfx', 'voices']
        if vblank:
            scene['vblank'] = int(vblank)
        out.append(scene)
    return out


def import_trace(args):
    events = sorted({e for t in args.trace for e in trace_events(t)}, key=lambda e: (e[1], e[0]))
    if not events:
        raise SystemExit('the trace holds no presses')
    until = args.until or max(a + h for _, a, h in events) + AFTER
    spec = json.loads(Path(args.spec).read_text(encoding='utf-8-sig')) if args.spec else {}
    console = canonical_console(args.console)
    path = Path(args.guides) / console / f'{args.game}.json'
    old = json.loads(path.read_text(encoding='utf-8-sig')) if path.exists() else {}
    guide = build_guide(args, spec, old)
    note = args.note or 'Absolute vblanks of a --fixed-clock run from boot, add-ons off.'
    guide['coop']['boot'] = boot_block([e for e in events if e[1] < until], until, not args.menu_only, note)
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(guide, indent=1) + '\n', encoding='utf-8')
    result = dict(guide=str(path), until=until, presses=len(events))
    manifest = Path(args.scenes_dir) / f'{args.game}.json'
    if args.scene and not manifest.exists():        # a working manifest is never overwritten
        data = dict(game=args.game, title=args.title or guide['title'], console=console)
        if args.catalogue:
            data['catalogue'] = args.catalogue
        data['scenes'] = scene_list(args, events)
        if args.seed_saves:                        # a save folder each run gets a copy of (tools/qa_sweep.py)
            for scene in data['scenes']:
                scene['seed_saves'] = args.seed_saves
        manifest.write_text(json.dumps(data, indent=2) + '\n', encoding='utf-8')
        result['manifest'] = str(manifest)
    print(json.dumps(result))
    return 0


def parser():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest='action', required=True, metavar='{distill,verify,import-trace}')
    game = argparse.ArgumentParser(add_help=False)
    game.add_argument('--game', default='DynamiteCop')
    game.add_argument('--console', default='dreamcast')
    run = argparse.ArgumentParser(add_help=False, parents=[game])
    run.add_argument('--exe', required=True)
    run.add_argument('--disc')
    run.add_argument('--out', required=True)
    run.add_argument('--players', type=int, default=4)
    run.add_argument('--gate', type=int, help="the vertical blank of the gate, not the guide's boot.until")
    run.add_argument('--rounds', help="a coop run's rounds.jsonl: its menu taps are kept too")
    run.add_argument('--timeout', type=float, default=120.0)
    sub.add_parser('distill', parents=[run], help='keep the boot route as a self map')
    sub.add_parser('verify', parents=[run], help='replay the self map with no model')
    trace = sub.add_parser('import-trace', parents=[game], help="a run's input trace -> guide and qa_scenes")
    trace.add_argument('--trace', action='append', required=True,
                       help='menu.json, actions.jsonl, steps.jsonl or NAME@vblank+n text; FILE::N adds N vblanks')
    trace.add_argument('--until', type=int, help="the boot's last vblank; default: just past the last press")
    trace.add_argument('--menu-only', action='store_true', help='the boot does not end in play')
    trace.add_argument('--note', help='coop.boot.note')
    trace.add_argument('--spec', help='JSON: title, controls, actions, rules, steps, camera, coop')
    trace.add_argument('--guides', default=str(HERE / 'guides'))
    trace.add_argument('--scene', action='append', default=[], help='ID=FRAME[:VBLANK] of a qa_scenes manifest')
    trace.add_argument('--scenes-dir', default=str(ROOT / 'tests/qa_scenes'))
    trace.add_argument('--title')
    trace.add_argument('--seed-saves', help='a save folder the manifest scenes start from')
    trace.add_argument('--catalogue', help="the installed-games name, when it is not --game")
    return ap


def main(argv=None):
    args = parser().parse_args(argv)
    return dict(distill=distill, verify=verify, **{'import-trace': import_trace})[args.action](args)


if __name__ == '__main__':
    sys.exit(main())
