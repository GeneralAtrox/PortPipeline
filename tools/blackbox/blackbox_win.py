"""Per-window Win32 capture (PrintWindow) and input. Capture never needs focus.
Nearest existing: tools/launcher_check.ps1 - reads a launcher's controls; it captures and sends nothing.
"""
import ctypes
import threading
import time
from contextlib import contextmanager
from ctypes import wintypes

import numpy as np
import psutil
from PIL import Image

from blackbox_freeze import INPUT_LOCK

PW_CLIENTONLY = 1
PW_RENDERFULLCONTENT = 2   # asks DWM for the composed picture (D3D and Vulkan windows)
WM_KEYDOWN, WM_KEYUP = 0x100, 0x101

KEYS = dict(START=13, A=88, B=90, UP=87, DOWN=83, LEFT=65, RIGHT=68,
            C_UP=73, C_DOWN=75, C_LEFT=74, C_RIGHT=76)

user32 = ctypes.WinDLL('user32', use_last_error=True)
gdi32 = ctypes.WinDLL('gdi32', use_last_error=True)


class BITMAPINFOHEADER(ctypes.Structure):
    _fields_ = [('biSize', wintypes.DWORD), ('biWidth', wintypes.LONG),
                ('biHeight', wintypes.LONG), ('biPlanes', wintypes.WORD),
                ('biBitCount', wintypes.WORD), ('biCompression', wintypes.DWORD),
                ('biSizeImage', wintypes.DWORD), ('biXPelsPerMeter', wintypes.LONG),
                ('biYPelsPerMeter', wintypes.LONG), ('biClrUsed', wintypes.DWORD),
                ('biClrImportant', wintypes.DWORD)]


def _bind(dll, name, restype, *argtypes):
    function = getattr(dll, name)
    function.restype = restype
    function.argtypes = list(argtypes)
    return function


# PER_MONITOR_AWARE_V2, before any coordinate or capture calls.
_bind(user32, 'SetProcessDpiAwarenessContext', wintypes.BOOL, wintypes.HANDLE)(-4)
GetDC = _bind(user32, 'GetDC', wintypes.HDC, wintypes.HWND)
ReleaseDC = _bind(user32, 'ReleaseDC', ctypes.c_int, wintypes.HWND, wintypes.HDC)
GetClientRect = _bind(user32, 'GetClientRect', wintypes.BOOL, wintypes.HWND,
                      ctypes.POINTER(wintypes.RECT))
PrintWindow = _bind(user32, 'PrintWindow', wintypes.BOOL, wintypes.HWND, wintypes.HDC,
                    wintypes.UINT)
IsHungAppWindow = _bind(user32, 'IsHungAppWindow', wintypes.BOOL, wintypes.HWND)
PostMessageW = _bind(user32, 'PostMessageW', wintypes.BOOL, wintypes.HWND, wintypes.UINT,
                     wintypes.WPARAM, wintypes.LPARAM)
MapVirtualKeyW = _bind(user32, 'MapVirtualKeyW', wintypes.UINT, wintypes.UINT, wintypes.UINT)
CreateCompatibleDC = _bind(gdi32, 'CreateCompatibleDC', wintypes.HDC, wintypes.HDC)
CreateCompatibleBitmap = _bind(gdi32, 'CreateCompatibleBitmap', wintypes.HBITMAP,
                               wintypes.HDC, ctypes.c_int, ctypes.c_int)
SelectObject = _bind(gdi32, 'SelectObject', wintypes.HGDIOBJ, wintypes.HDC, wintypes.HGDIOBJ)
DeleteObject = _bind(gdi32, 'DeleteObject', wintypes.BOOL, wintypes.HGDIOBJ)
DeleteDC = _bind(gdi32, 'DeleteDC', wintypes.BOOL, wintypes.HDC)
GetDIBits = _bind(gdi32, 'GetDIBits', ctypes.c_int, wintypes.HDC, wintypes.HBITMAP,
                  wintypes.UINT, wintypes.UINT, ctypes.c_void_p, ctypes.c_void_p, wintypes.UINT)


def _checked(handle, operation):
    if not handle or handle in (-1, ctypes.c_void_p(-1).value):
        raise RuntimeError(f'{operation} failed')
    return handle


def window_image(hwnd):
    """The client area of one window, even when it is covered or in the background."""
    if IsHungAppWindow(hwnd):
        raise RuntimeError('window is not responding')
    rect = wintypes.RECT()
    if not GetClientRect(hwnd, ctypes.byref(rect)) or rect.right <= 0 or rect.bottom <= 0:
        raise RuntimeError('window has no client area (minimised or closed)')
    width, height = rect.right, rect.bottom
    screen = _checked(GetDC(None), 'GetDC')
    memory = bitmap = None
    try:
        memory = _checked(CreateCompatibleDC(screen), 'CreateCompatibleDC')
        bitmap = _checked(CreateCompatibleBitmap(screen, width, height), 'CreateCompatibleBitmap')
        previous = _checked(SelectObject(memory, bitmap), 'SelectObject')
        try:
            ok = PrintWindow(hwnd, memory, PW_CLIENTONLY | PW_RENDERFULLCONTENT)
        finally:
            _checked(SelectObject(memory, previous), 'SelectObject restore')
        if not ok:
            raise RuntimeError('PrintWindow failed')
        header = BITMAPINFOHEADER(ctypes.sizeof(BITMAPINFOHEADER), width, -height, 1, 32)
        pixels = ctypes.create_string_buffer(width * height * 4)
        if GetDIBits(memory, bitmap, 0, height, pixels, ctypes.byref(header), 0) != height:
            raise RuntimeError('GetDIBits failed')
        return Image.frombuffer('RGB', (width, height), pixels, 'raw', 'BGRX', 0, 1).copy()
    finally:
        if memory:
            DeleteDC(memory)
        if bitmap:
            DeleteObject(bitmap)
        ReleaseDC(None, screen)


def post_key(hwnd, action, hold, keys=None):
    """Send a key to one window without focusing it. Not every game reads posted keys."""
    if isinstance(action, int):
        virtual = action
    else:
        table = KEYS if keys is None else keys
        virtual = table[action]
    scan = MapVirtualKeyW(virtual, 0)
    PostMessageW(hwnd, WM_KEYDOWN, virtual, 1 | scan << 16)
    time.sleep(hold)
    PostMessageW(hwnd, WM_KEYUP, virtual, 1 | scan << 16 | 0xC0000000)


FRESH = 0.12                 # a capture this recent is reused, not taken again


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


class Window:
    """A live window can reuse a frame from the evidence thread."""
    clock = staticmethod(time.perf_counter)
    pause = staticmethod(time.sleep)

    def __init__(self):
        self.lock = threading.Lock()
        self.is_frozen = False
        self.frame = None           # (perf_counter at capture start, image)
        self.reused = 0             # captures taken from another thread's frame

    def grab(self, since=None):
        """A frame, or None while frozen (capturing a frozen window would hang).

        With `since`, another thread's capture is reused if it began at or after
        that time and is at most FRESH seconds old."""
        with self.lock:
            if self.is_frozen:
                return None
            stamp = time.perf_counter()
            if since is not None and self.frame is not None:
                taken, image = self.frame
                if taken >= since and stamp - taken <= FRESH:
                    self.reused += 1
                    return image
            image = self._grab()
            image.info['taken'] = stamp
            self.frame = (stamp, image)
            return image

    def describe(self):
        return {}

    @contextmanager
    def think(self, freezer):
        if freezer is None:
            yield
            return
        with self.lock:           # waits for any capture in progress
            self.is_frozen = True
        try:
            with freezer.frozen(self.pids()):
                yield
        finally:
            self.is_frozen = False


class GameWindow(Window):
    def __init__(self, desktop, proc, input_mode, frame_size=(320, 240), keys=None):
        super().__init__()
        self.desktop = desktop
        self.proc = proc
        self.input_mode = input_mode
        self.frame_size = tuple(frame_size)
        self.keys = dict(KEYS if keys is None else keys)
        self.latest = {}

    def hwnd(self):
        found = self.desktop.windows(self.proc)
        if not found:
            raise RuntimeError(f'no window, exit code {self.proc.poll()}')
        return found[0]

    def _grab(self):
        return window_image(self.hwnd()).resize(self.frame_size, Image.Resampling.LANCZOS)

    def describe(self):
        return dict(self.latest)

    def send(self, action, hold):
        if action == 'WAIT':
            time.sleep(hold)
        elif self.input_mode == 'post':
            post_key(self.hwnd(), action, hold, keys=self.keys)
        else:
            with INPUT_LOCK:
                self.desktop.key(self.proc, self.keys[action], hold)

    def pids(self):
        children = psutil.Process(self.proc.pid).children(recursive=True)
        return [self.proc.pid] + [child.pid for child in children]

    def alive(self):
        return self.proc.poll() is None


def press_play(desktop, proc, window, out, button):
    """Click the launcher's Play button, refusing a greyed-out one (no ROM accepted)."""
    launcher = window_image(window.hwnd())
    launcher.save(out / 'launcher.png')
    x, y = int(button[0] * 100), int(button[1] * 100)
    pixels = np.array(launcher.resize((100, 100))).astype(float)[y - 2:y + 2, x - 8:x + 8]
    if (pixels[:, :, 0] - pixels[:, :, 2]).mean() < 50:
        raise RuntimeError('Play not enabled. Verify ROM in launcher first.')
    with INPUT_LOCK:
        desktop.click(proc, *button)
