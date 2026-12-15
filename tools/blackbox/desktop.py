"""The test machine's interactive desktop: start a game, focus it, click, press keys, close it.
Nearest existing: tools/blackbox/blackbox_win.py - per-window capture and posted keys; it takes no focus.

Importing this asserts the machine: it opens windows and takes focus, so it must never run where someone is
working. BLACKBOX_HOST names the test machine (default: magnus).

Run directly, it is a command loop for a scheduled task in the logged-in session, so that an ssh session can
drive the desktop: write commands to the file `go` in the run folder, read `result` and desktop.log.

  py -3.12 desktop.py [--run-dir DIR] [--seconds N]
  commands, separated by ';':  launch GAME, close, click X Y, key VK, wait S, pick ROM, snap NAME,
                               run GAME TRIAL LABEL ..., quit
"""
import argparse
import ctypes as c
import json
import os
import subprocess as sp
import sys
import time
import traceback
from ctypes import wintypes as wt
from pathlib import Path

import psutil
from PIL import Image, ImageGrab

from blackbox_freeze import INPUT_LOCK, thaw_foreground

HERE = Path(__file__).resolve().parent
HOST = os.environ.get('BLACKBOX_HOST', 'magnus').lower()
assert os.environ['COMPUTERNAME'].lower() == HOST, f'game windows open on {HOST} only (BLACKBOX_HOST)'

u = c.windll.user32
u.SetProcessDpiAwarenessContext.argtypes = [wt.HANDLE]
u.SetProcessDpiAwarenessContext(-4)
u.GetForegroundWindow.restype = wt.HWND
u.GetWindowThreadProcessId.argtypes = [wt.HWND, c.POINTER(wt.DWORD)]
u.GetWindowThreadProcessId.restype = wt.DWORD
u.SetForegroundWindow.argtypes = [wt.HWND]
u.ShowWindowAsync.argtypes = [wt.HWND, c.c_int]
u.AttachThreadInput.argtypes = [wt.DWORD, wt.DWORD, wt.BOOL]


def guide_launch(game):
    """The "launch" block of the run folder's guides/GAME.json, or nothing."""
    path = Path('guides', game + '.json')
    return json.loads(path.read_text()).get('launch', {}) if path.exists() else {}


def launch(game, spec=None, out=None):
    """Start one game from the run folder. {run} and {state} are filled into args and env."""
    spec = guide_launch(game) if spec is None else spec
    run = Path.cwd()
    exe = run / spec.get('exe', f'{game}/{game}.exe')
    state = Path(out or run, 'state').resolve()

    def fill(text):
        if '{state}' in text:
            state.mkdir(exist_ok=True)
        return text.replace('{run}', str(run)).replace('{state}', str(state))

    command = [str(exe)] + [fill(word) for word in spec.get('args', [])]
    env = dict(os.environ, **{key: fill(value) for key, value in spec.get('env', {}).items()})
    log = Path(out, 'game.log') if out else Path(game + '.log')
    with open(log, 'ab') as stream:
        return sp.Popen(command, cwd=exe.parent, env=env, stdout=stream, stderr=stream,
                        stdin=sp.DEVNULL, creationflags=sp.CREATE_NO_WINDOW)


def pid(hwnd):
    value = wt.DWORD()
    u.GetWindowThreadProcessId(hwnd, c.byref(value))
    return value.value


def title(hwnd):
    buffer = c.create_unicode_buffer(512)
    u.GetWindowTextW(hwnd, buffer, 512)
    return buffer.value


def rect(hwnd):
    client = wt.RECT()
    u.GetClientRect(hwnd, c.byref(client))
    origin = wt.POINT()
    u.ClientToScreen(hwnd, c.byref(origin))
    return origin.x, origin.y, origin.x + client.right, origin.y + client.bottom


def windows(proc):
    """Visible windows of the process and its children."""
    ids = [proc.pid]
    if proc.poll() is None:
        ids.extend(child.pid for child in psutil.Process(proc.pid).children(recursive=True))
    result = []

    @c.WINFUNCTYPE(wt.BOOL, wt.HWND, wt.LPARAM)
    def visit(hwnd, _):
        if u.IsWindowVisible(hwnd) and pid(hwnd) in ids and rect(hwnd)[2] > rect(hwnd)[0] + 30:
            result.append(hwnd)
        return True

    u.EnumWindows(visit, 0)
    return result


def target(proc):
    """Bring one of the process's windows to the front and return it."""
    with INPUT_LOCK:
        mine = windows(proc)
        if not mine:
            raise RuntimeError(('no window', proc.poll()))
        front = u.GetForegroundWindow()
        if front in mine:
            return front
        if front:
            thaw_foreground(pid(front))
        hwnd = mine[0]
        u.ShowWindowAsync(hwnd, 9)      # SW_RESTORE
        thread = c.windll.kernel32.GetCurrentThreadId()
        other = u.GetWindowThreadProcessId(front, None) if front else 0
        attached = other and other != thread and u.AttachThreadInput(thread, other, True)
        try:
            # A different game may have become foreground during restore.
            current = u.GetForegroundWindow()
            if current:
                thaw_foreground(pid(current))
            if not u.SetForegroundWindow(hwnd) or u.GetForegroundWindow() not in mine:
                # Windows blocks SetForegroundWindow from background processes until an Alt tap.
                u.keybd_event(0x12, 0, 0, 0)
                u.keybd_event(0x12, 0, 2, 0)
                u.BringWindowToTop(hwnd)
                u.SetForegroundWindow(hwnd)
        finally:
            if attached:
                u.AttachThreadInput(thread, other, False)
        deadline = time.monotonic() + .15
        while True:
            front = u.GetForegroundWindow()
            if front in mine:
                return front
            left = deadline - time.monotonic()
            if left <= 0:
                raise RuntimeError(('no focus', mine, front))
            time.sleep(min(.01, left))


def capture(proc, size=None):
    hwnd = target(proc)
    image = ImageGrab.grab(bbox=rect(hwnd), all_screens=True)
    if u.GetForegroundWindow() != hwnd:
        raise RuntimeError('lost focus')
    return image.resize(size, Image.Resampling.LANCZOS) if size else image


def click(proc, x, y):
    """Click at a point given as fractions of the client area."""
    hwnd = target(proc)
    left, top, right, bottom = rect(hwnd)
    u.SetCursorPos(int(left + (right - left) * x), int(top + (bottom - top) * y))
    time.sleep(.18)
    if u.GetForegroundWindow() != hwnd:
        raise RuntimeError('lost focus')
    u.mouse_event(2, 0, 0, 0, 0)
    time.sleep(.09)
    u.mouse_event(4, 0, 0, 0, 0)


def key(proc, vk, hold=.09):
    target(proc)
    scan = u.MapVirtualKeyW(vk, 0)
    u.keybd_event(vk, scan, 0, 0)
    time.sleep(hold)
    u.keybd_event(vk, scan, 2, 0)


def close(proc):
    """Ask the windows to close; end only the process we started if it does not."""
    if proc and proc.poll() is None:
        for hwnd in windows(proc):
            u.PostMessageW(hwnd, 0x10, 0, 0)        # WM_CLOSE
        try:
            proc.wait(4)
        except sp.TimeoutExpired:
            proc.terminate()
            proc.wait()


def picker(proc, rom):
    """Type a ROM's path into the launcher's open-file dialog and accept it."""
    hwnd = target(proc)
    name = c.create_unicode_buffer(128)
    u.GetClassNameW(hwnd, name, 128)
    if name.value != '#32770':
        raise RuntimeError(('no picker', title(hwnd)))
    edit = u.FindWindowExW(hwnd, 0, 'ComboBoxEx32', None)
    if edit:
        edit = u.FindWindowExW(edit, 0, 'ComboBox', None)
    if edit:
        edit = u.FindWindowExW(edit, 0, 'Edit', None)
    if not edit:
        raise RuntimeError('no filename box')
    u.SendMessageW(edit, 12, 0, str(Path(rom).resolve()))      # WM_SETTEXT
    time.sleep(.2)
    u.PostMessageW(hwnd, 273, 1, 0)                            # WM_COMMAND, IDOK


def command_loop(seconds):
    proc = None
    try:
        print('ready', u.GetSystemMetrics(0), u.GetSystemMetrics(1), flush=True)
        end = time.time() + seconds
        while time.time() < end:
            if not Path('go').exists():
                time.sleep(.15)
                continue
            command = Path('go').read_text(encoding='utf-8-sig').strip()
            Path('go').unlink()
            try:
                for action in command.split(';'):
                    op, *args = action.split()
                    if op == 'quit':
                        return
                    if op == 'launch':
                        close(proc)
                        proc = launch(args[0])
                        time.sleep(3)
                    elif op == 'close':
                        close(proc)
                        proc = None
                    elif op == 'click':
                        click(proc, *map(float, args))
                    elif op == 'key':
                        key(proc, int(args[0]))
                    elif op == 'wait':
                        time.sleep(float(args[0]))
                    elif op == 'pick':
                        picker(proc, args[0])
                    elif op == 'run':
                        close(proc)
                        proc = None
                        print('run', args, flush=True)
                        runner = [sys.executable, str(HERE / 'blackbox_vlm.py'), *args]
                        print('rc', sp.call(runner, stdout=sys.stdout, stderr=sys.stderr), flush=True)
                    elif op == 'snap':
                        time.sleep(.6)
                        print([(h, title(h), rect(h)) for h in windows(proc)], 'exit', proc.poll(), flush=True)
                        image = capture(proc)
                        image.thumbnail((900, 600))
                        image.save(args[0] + '.png')
                    else:
                        raise ValueError(op)
            except Exception:
                traceback.print_exc()
            Path('result').write_text(command)
    finally:
        close(proc)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument('--run-dir', default='.', help='folder holding the games, guides/ and the outputs')
    parser.add_argument('--seconds', type=int, default=1800, help='the loop ends itself after this long')
    args = parser.parse_args(argv)
    os.chdir(args.run_dir)
    with open('desktop.log', 'w', buffering=1) as log:
        sys.stdout = sys.stderr = log
        command_loop(args.seconds)


if __name__ == '__main__':
    main()
