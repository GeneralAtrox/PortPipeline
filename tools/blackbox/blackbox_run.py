"""One job (game, trial, label) on a real game window. `desktop` is desktop.py (test machine only).
Nearest existing: tools/qa_sweep.py - headless captures of our own ports; this plays any window.
"""
import json
import subprocess as sp
import threading
import time
import traceback
from pathlib import Path

import numpy as np
import psutil
from PIL import Image

import blackbox_win as win
from blackbox_profiles import load_game_route
from blackbox_session import Session, Window

now = time.perf_counter
PLAY_BUTTON = (.88, .93)     # the recompiled games' launcher, as fractions of its window


def write(path, data):
    Path(path).write_text(json.dumps(data, indent=2))


def emit(stream, data):
    stream.write(json.dumps(data) + '\n')
    stream.flush()


class AttachedProc:
    """Minimal Popen-compatible wrapper around an already-running process."""

    def __init__(self, pid):
        self.pid = int(pid)
        self._proc = psutil.Process(self.pid)

    def poll(self):
        return None if self._proc.is_running() and self._proc.status() != psutil.STATUS_ZOMBIE else 0


def find_attached(desktop, spec):
    """Attach to an already-running game by PID or process/window-title substring."""
    target = str(spec).strip()
    if target.isdigit():
        proc = AttachedProc(int(target))
        if not desktop.windows(proc):
            raise RuntimeError(f'attached pid {proc.pid} has no visible window')
        return proc
    needle = target.lower()
    for p in psutil.process_iter(['pid', 'name']):
        try:
            proc = AttachedProc(p.info['pid'])
        except psutil.Error:
            continue
        name = (p.info.get('name') or '').lower()
        wins = desktop.windows(proc)
        if not wins:
            continue
        if needle in name or any(needle in desktop.title(h).lower() for h in wins):
            return proc
    raise RuntimeError(f'no running game window matched {spec!r}')


class GameWindow(Window):
    def __init__(self, desktop, proc, input_mode, frame_size=(320, 240), keys=None):
        super().__init__()
        self.desktop = desktop
        self.proc = proc
        self.input_mode = input_mode
        self.frame_size = tuple(frame_size)
        self.keys = dict(win.KEYS if keys is None else keys)
        self.latest = {}

    def hwnd(self):
        found = self.desktop.windows(self.proc)
        if not found:
            raise RuntimeError(f'no window, exit code {self.proc.poll()}')
        return found[0]

    def _grab(self):
        return win.window_image(self.hwnd()).resize(self.frame_size, Image.Resampling.LANCZOS)

    def describe(self):
        return dict(self.latest)

    def send(self, action, hold):
        if action == 'WAIT':
            time.sleep(hold)
        elif self.input_mode == 'post':
            win.post_key(self.hwnd(), action, hold, keys=self.keys)
        else:
            with win.INPUT_LOCK:
                self.desktop.key(self.proc, self.keys[action], hold)

    def pids(self):
        children = psutil.Process(self.proc.pid).children(recursive=True)
        return [self.proc.pid] + [child.pid for child in children]

    def alive(self):
        return self.proc.poll() is None


class Recorder(threading.Thread):
    """Saves evidence frames about four times a second; pauses while the game is frozen."""

    def __init__(self, window, out, base, errors):
        super().__init__(daemon=True)
        self.window, self.out, self.base, self.errors = window, out, base, errors
        self.stopped = threading.Event()
        self.count = 0

    def run(self):
        previous = None
        with (self.out / 'frames.jsonl').open('w') as log:
            while not self.stopped.is_set():
                stamp = now()
                try:
                    image = self.window.grab()
                    if image is not None:
                        luma = np.array(image.convert('L'), dtype=np.float32)
                        diff = float(np.abs(luma - previous).mean()) if previous is not None else None
                        previous = luma
                        name = f'f{self.count:04}.png'
                        image.save(self.out / name, compress_level=2)
                        record = dict(frame=name, s=now() - self.base, diff=diff,
                                      black=bool((luma < 12).mean() > .985),
                                      title=self.window.desktop.title(self.window.hwnd()))
                        emit(log, record)
                        self.window.latest = record
                        self.count += 1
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
                         creationflags=sp.CREATE_NO_WINDOW)
    except OSError:
        return None

    def read():
        with (out / 'gpu.jsonl').open('w') as log:
            for value in meter.stdout:
                if value.strip().isdigit():
                    emit(log, dict(s=now() - start, MiB=int(value)))

    threading.Thread(target=read, daemon=True).start()
    return meter


def replay(window, recorder, mapping, log, base):
    for act in mapping['inputs']:
        time.sleep(max(0, base + act['replay_s'] - now()))
        sent = now() - base
        window.send(act['action'], act['hold'])
        emit(log, dict(source='replay', action=act['action'], sent=sent, hold=act['hold'],
                       origin=act['origin'], frame=window.latest.get('frame')))
    time.sleep(mapping['settle_s'])


def wait_for_picture(window, base):
    time.sleep(1.3)
    while now() - base < 24 and window.alive() and (
            not window.latest or window.latest['black'] or int(window.latest['frame'][1:-4]) < 2):
        time.sleep(.05)


def press_play(desktop, proc, window, out, button):
    """Click the launcher's Play button, refusing a greyed-out one (no ROM accepted)."""
    launcher = win.window_image(window.hwnd())
    launcher.save(out / 'launcher.png')
    x, y = int(button[0] * 100), int(button[1] * 100)
    pixels = np.array(launcher.resize((100, 100))).astype(float)[y - 2:y + 2, x - 8:x + 8]
    if (pixels[:, :, 0] - pixels[:, :, 2]).mean() < 50:
        raise RuntimeError('Play not enabled. Verify ROM in launcher first.')
    with win.INPUT_LOCK:
        desktop.click(proc, *button)


def run_job(desktop, game, trial, label, pool, freezer=None, guard=True,
            input_mode='foreground', max_decisions=45, max_seconds=120, candidate=None,
            console=None, attach=None):
    out = Path(label)
    out.mkdir()
    route = load_game_route(game, console=console)
    profile = route['_profile']
    errors = []
    meta = dict(game=game, console=profile['console'], trial=trial,
                utc=time.strftime('%Y-%m-%dT%H:%M:%SZ', time.gmtime()),
                errors=errors, input=input_mode, freeze_think=freezer is not None, guard=guard,
                frame_size=list(profile['frame_size']),
                endpoints=[e.url for e in pool.endpoints])
    start = base = now()
    proc = recorder = session = None
    attached = False
    meter = gpu_meter(out, start)
    try:
        spec = route.get('launch', {})
        attach_target = attach if attach is not None else spec.get('attach')
        if attach_target is not None:
            proc = find_attached(desktop, attach_target)
            attached = True
            button = None
        else:
            button = profile['play_button']
            proc = desktop.launch(game, spec, out)
        meta['pid'] = proc.pid
        meta['attached'] = attached
        window = GameWindow(desktop, proc, input_mode,
                            frame_size=profile['frame_size'], keys=profile['keys'])
        if button:
            time.sleep(3)
            press_play(desktop, proc, window, out, button)
            base = now()
        meta['launch_to_play'] = base - start
        recorder = Recorder(window, out, base, errors)
        recorder.start()
        with (out / 'actions.jsonl').open('w') as log:
            if trial == 2:
                mapping = json.loads(Path(game + '_self_map.json').read_text())
                assert mapping['game'] == game
                route['map'] = mapping
                replay(window, recorder, mapping, log, base)
            else:
                wait_for_picture(window, base)
            session = Session(label, window, route, pool, freezer=freezer, guard=guard, out=out)
            session.start = base

            def report(record):
                emit(log, record)
                print(label, record['i'], round(record['sent'], 2), record['scene'],
                      record['action'], round(record['latency_ms']),
                      'nudge' if record['nudged'] else '', record.get('frame'), flush=True)

            session.run(max_decisions, max_seconds, emit=report)
        time.sleep(.8)
    except Exception:
        meta['exception'] = traceback.format_exc()
        traceback.print_exc()
    finally:
        if recorder:
            recorder.stopped.set()
            recorder.join(3)
        history = session.history if session else []
        meta.update(duration=now() - base, decisions=len(history),
                    skipped_frames=len(session.skipped) if session else 0,
                    nudges=sum(r['nudged'] for r in history),
                    reused_frames=session.window.reused if session else 0,
                    exit_before_close=proc.poll() if proc else None)
        if meter:
            meter.terminate()
            meter.wait()
        if not attached:
            desktop.close(proc)
        meta['exit_after_close'] = proc.poll() if proc else None
        write(out / 'run.json', meta)
        if trial == 1:
            write(candidate or game + '_candidate.json', dict(game=game, trial=label, inputs=[
                dict(origin=r['i'], action=r['action'], sent=r['sent'], hold=r['hold'],
                     frame=r.get('frame')) for r in history]))
    return meta
