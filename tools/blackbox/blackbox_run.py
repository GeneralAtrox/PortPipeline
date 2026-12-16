"""One job (game, trial, label) using the profile's window or StepGame transport.
Nearest existing: tools/qa_sweep.py - headless captures of our own ports; this plays any window.
"""
import json
import subprocess as sp
import threading
import time
import traceback
from pathlib import Path

import numpy as np

from blackbox_profiles import build_launch_args, launch_values, load_game_route
from blackbox_step import StepGame, StepWindow
from blackbox_report import ScreenWatch, write_reports
from blackbox_session import MACRO, PAIR_GAP, Session

now = time.perf_counter


def write(path, data):
    Path(path).write_text(json.dumps(data, indent=2))


def emit(stream, data):
    stream.write(json.dumps(data) + '\n')
    stream.flush()


class Recorder(threading.Thread):
    """Saves evidence frames about four times a second; pauses while the game is frozen. A ScreenWatch, if given,
    sees every frame for the screen-state, stall and hang record."""

    def __init__(self, window, out, base, errors, watch=None):
        super().__init__(daemon=True)
        self.window, self.out, self.base, self.errors, self.watch = window, out, base, errors, watch
        self.stopped = threading.Event()
        self.count = 0
        self.previous = None

    def save(self, image, seconds, frame=None):
        luma = np.array(image.convert('L'), dtype=np.float32)
        diff = float(np.abs(luma - self.previous).mean()) if self.previous is not None else None
        self.previous = luma
        index = self.count if frame is None else frame
        name = f'f{index:04}.png'
        image.save(self.out / name, compress_level=2)
        record = dict(frame=name, s=seconds, diff=diff, black=bool((luma < 12).mean() > .985))
        if frame is None:
            record['title'] = self.window.desktop.title(self.window.hwnd())
        else:
            record['vblank'] = frame
        if self.watch:
            record.update(self.watch.observe(image, seconds))
        with (self.out / 'frames.jsonl').open('a') as log:
            emit(log, record)
        self.window.latest = record
        self.count += 1

    def run(self):
        while not self.stopped.is_set():
            stamp = now()
            try:
                image = self.window.grab()
                if image is not None:
                    self.save(image, now() - self.base)
            except Exception as error:
                self.errors.append([now() - self.base, str(error)])
                if not self.window.alive():
                    return
            self.stopped.wait(max(.01, .25 - (now() - stamp)))


def gpu_meter(out, start):
    """Local GPU memory only; a remote endpoint is not measured."""
    try:
        meter = sp.Popen(['nvidia-smi', '--query-gpu=memory.used', '--format=csv,noheader,nounits',
                          '-lms', '100'], stdout=sp.PIPE, text=True,
                         creationflags=getattr(sp, "CREATE_NO_WINDOW", 0))
    except OSError:
        return None

    def read():
        with (out / 'gpu.jsonl').open('w') as log:
            for value in meter.stdout:
                if value.strip().isdigit():
                    emit(log, dict(s=now() - start, MiB=int(value)))

    threading.Thread(target=read, daemon=True).start()
    return meter


def replay(window, mapping, log, base):
    for act in mapping['inputs']:
        window.pause(max(0, base + act['replay_s'] - window.clock()))
        sent = window.clock() - base
        window.send(act['action'], act['hold'])
        emit(log, dict(source='replay', action=act['action'], sent=sent, hold=act['hold'],
                       origin=act['origin'], frame=window.latest.get('frame')))
    if 'gate_s' in mapping and isinstance(window, StepWindow):
        # The first decision will sample a pair ending at the recorded gameplay frame.
        gap = round(PAIR_GAP * window.hz) / window.hz
        window.pause(mapping['gate_s'] - window.clock() - gap)
    else:
        window.pause(mapping['settle_s'])


def wait_for_picture(window, base):
    time.sleep(1.3)
    while now() - base < 24 and window.alive() and (
            not window.latest or window.latest['black'] or int(window.latest['frame'][1:-4]) < 2):
        time.sleep(.05)


def run_job(desktop, game, trial, label, pool, freezer=None, guard=True,
            input_mode='foreground', max_decisions=45, max_seconds=120, candidate=None,
            console=None, attach=None, slot=None, macro=None, lookahead=True, camera=False,
            save_self_map=False, self_map=None, capture=None):
    """Trial 1 plays from cold boot and distils <label>_self_map.json (and <game>_self_map.json with
    save_self_map); Trial 2 replays self_map (default <game>_self_map.json) into play with no VLM call."""
    out = Path(label)
    out.mkdir()
    route = load_game_route(game, console=console)
    profile = route['_profile']
    transport = profile['capabilities']['transport']
    stepped = transport == 'step_ipc'
    if stepped:
        freezer, lookahead, input_mode = None, False, transport
    errors = []
    meta = dict(game=game, transport=transport, console=profile['console'], trial=trial,
                utc=time.strftime('%Y-%m-%dT%H:%M:%SZ', time.gmtime()),
                errors=errors, input=input_mode, freeze_think=freezer is not None, guard=guard,
                frame_size=list(profile['frame_size']),
                endpoints=[e.url for e in pool.endpoints], slot=slot,
                macro=MACRO if macro is None else macro, lookahead=lookahead and freezer is None,
                camera=bool(camera or route.get('camera', {}).get('enabled')))
    watch = ScreenWatch()
    start = base = now()
    proc = recorder = session = step = None
    attached = False
    meter = gpu_meter(out, start)
    try:
        spec = route.get('launch', {})
        attach_target = attach if attach is not None else spec.get('attach')
        exe = spec.get('exe', f'{game}/{game}.exe')

        def launch(pipe=None):
            args = build_launch_args(profile, route, out, pipe)
            env = spec.get('env', {})
            if stepped:
                args, env = launch_values(dict(spec, args=args), out)
            command = [exe, *args]
            if capture and not any(a.split('=', 1)[0] == '--rdc-frame' for a in args):
                command = capture(exe, out, args)
            return command, env

        if stepped:
            if attach_target is not None:
                raise ValueError('--attach requires window transport')

            step = StepGame(exe, out, players=1, launch=launch, protocol=spec.get('protocol', 'guide'))
            step.start()
            proc = step.proc
            base = 0
            window = StepWindow(step, route)
            recorder = Recorder(window, out, base, errors, watch)
            window.record = recorder.save
        else:
            import blackbox_win as win
            if desktop is None:
                import desktop
            if attach_target is not None:
                proc = win.find_attached(desktop, attach_target)
                attached = True
            else:
                command, env = launch()
                proc = desktop.launch(game, dict(spec, exe=command[0], args=command[1:], env=env), out)
            window = win.GameWindow(desktop, proc, input_mode, profile['frame_size'], profile['keys'])
            if not attached and profile['play_button']:
                time.sleep(3)
                win.press_play(desktop, proc, window, out, profile['play_button'])
                base = now()
            recorder = Recorder(window, out, base, errors, watch)
            recorder.start()
        meta.update(pid=proc.pid, attached=attached, launch_to_play=now() - start)
        with (out / 'actions.jsonl').open('w') as log:
            if trial == 2:
                mapping = json.loads(Path(self_map or game + '_self_map.json').read_text())
                assert mapping['game'] == game and mapping.get('reached_play', True), 'self-map never reached play'
                meta['self_map'] = dict(file=self_map or game + '_self_map.json', inputs=len(mapping['inputs']))
                route['map'] = mapping
                replay(window, mapping, log, base)
            elif stepped:
                window.pause(1 / window.hz)
            else:
                wait_for_picture(window, base)
            session = Session(label, window, route, pool, clock=window.clock, freezer=freezer, guard=guard, out=out, slot=slot,
                              macro=macro, lookahead=lookahead, camera=meta['camera'], watch=watch)
            session.start = base

            def report(record):
                emit(log, record)
                print(label, record['i'], round(record['sent'], 2), record['scene'],
                      ' '.join(record['plan']), round(record['latency_ms']),
                      'nudge' if record['nudged'] else '', record.get('frame'), flush=True)

            session.run(max_decisions, max_seconds, emit=report)
        if not stepped:
            time.sleep(.8)
    except Exception:
        meta['exception'] = traceback.format_exc()
        traceback.print_exc()
    finally:
        if recorder and recorder.is_alive():
            recorder.stopped.set()
            recorder.join(3)
        history = session.history if session else []
        meta.update(duration=now() - (start if stepped else base), decisions=len(history),
                    skipped_frames=len(session.skipped) if session else 0,
                    nudges=sum(r['nudged'] for r in history),
                    reused_frames=session.window.reused if session else 0,
                    exit_before_close=proc.poll() if proc else None)
        if meter:
            meter.terminate()
            meter.wait()
        if step:
            step.close()
        elif proc and not attached:
            desktop.close(proc)
        meta['exit_after_close'] = proc.poll() if proc else None
        write(out / 'run.json', meta)
        if trial == 1:
            write(candidate or game + '_candidate.json', dict(game=game, trial=label, inputs=[
                dict(origin=r['i'], action=s['action'], sent=s['sent'], hold=s['hold'], frame=r.get('frame'))
                for r in history for s in r.get('steps', [r]) if 'sent' in s]))
        try:
            meta['summary'] = write_reports(out, game, label, meta, history, watch,
                                            session.stats if session else {}, save_self_map)
        except Exception:
            meta['report_error'] = traceback.format_exc()
            traceback.print_exc()
    return meta
