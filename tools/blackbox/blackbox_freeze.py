"""Freeze a game process while the model thinks, and never leave it frozen.

Nearest existing: tools/bounded.py - kills a late process tree; this suspends one and resumes it.

Two layers: a try/finally around every freeze, and a small watchdog process that resumes
anything still frozen if this script dies (crash, hard kill, closed console).
"""
import ctypes
import subprocess
import sys
import threading
from contextlib import contextmanager
from ctypes import wintypes

PROCESS_SUSPEND_RESUME = 0x0800

# Suspend/resume and focus transfer share this lock, never held across inference.
INPUT_LOCK = threading.RLock()
_owners = {}
_failed_resume = set()


def thaw_foreground(pid):
    """Called with INPUT_LOCK before attaching a queue or changing focus."""
    owner = _owners.get(pid)
    if owner is not None:
        owner._thaw(pid)
    # A failed thaw must also block a later send retry while this PID
    # remains foreground. Never attach to a possibly suspended queue.
    if pid in _failed_resume:
        raise RuntimeError(f'could not thaw foreground pid {pid}')


kernel32 = ctypes.WinDLL('kernel32', use_last_error=True)
ntdll = ctypes.WinDLL('ntdll')
kernel32.OpenProcess.restype = wintypes.HANDLE
kernel32.OpenProcess.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
kernel32.CloseHandle.argtypes = [wintypes.HANDLE]
for _name in ('NtSuspendProcess', 'NtResumeProcess'):
    getattr(ntdll, _name).argtypes = [wintypes.HANDLE]
    getattr(ntdll, _name).restype = ctypes.c_long


def _call(pid, function):
    handle = kernel32.OpenProcess(PROCESS_SUSPEND_RESUME, False, pid)
    if not handle:
        raise ctypes.WinError(ctypes.get_last_error())
    try:
        status = function(handle)
        if status < 0:
            raise OSError(f'pid {pid}: NTSTATUS 0x{status & 0xffffffff:08x}')
    finally:
        kernel32.CloseHandle(handle)


def suspend(pid):
    _call(pid, ntdll.NtSuspendProcess)


def resume(pid):
    _call(pid, ntdll.NtResumeProcess)


class Freezer:
    def __init__(self):
        self.lock = threading.Lock()
        self.held = set()
        self.watchdog = subprocess.Popen(
            [sys.executable, '-I', __file__, '--watchdog'],
            stdin=subprocess.PIPE, text=True,
            creationflags=subprocess.CREATE_NO_WINDOW | subprocess.CREATE_NEW_PROCESS_GROUP)

    def _tell(self, op, pid):
        with self.lock:
            self.watchdog.stdin.write(f'{op} {pid}\n')
            self.watchdog.stdin.flush()

    def _thaw(self, pid):
        with INPUT_LOCK:
            if pid not in self.held:
                return True  # already released for a focus change
            try:
                resume(pid)
                _failed_resume.discard(pid)
                return True
            except OSError as error:
                _failed_resume.add(pid)
                print(f'resume failed: {error}', file=sys.stderr, flush=True)
                return False
            finally:
                self.held.discard(pid)
                _owners.pop(pid, None)
                self._tell('R', pid)

    @contextmanager
    def frozen(self, pids):
        if self.watchdog.poll() is not None:
            raise RuntimeError('freeze watchdog is not running; refusing to suspend')
        mine = []
        try:
            with INPUT_LOCK:
                for pid in dict.fromkeys(pids):
                    if pid in _owners:
                        raise RuntimeError(f'pid {pid} already frozen')
                    # Arm the watchdog first to cover a hard kill during suspend.
                    self._tell('S', pid)
                    try:
                        suspend(pid)
                    except BaseException:
                        self._tell('R', pid)
                        raise
                    mine.append(pid)
                    self.held.add(pid)
                    _owners[pid] = self
            yield
        finally:
            for pid in reversed(mine):
                self._thaw(pid)

    def close(self):
        for pid in list(self.held):
            self._thaw(pid)
        if self.watchdog.poll() is None:
            self.watchdog.stdin.close()
            self.watchdog.wait(10)


def _watch():
    """Child side: track frozen pids; resume them all when the parent's pipe closes."""
    held = set()
    for line in sys.stdin:
        op, pid = line.split()
        (held.add if op == 'S' else held.discard)(int(pid))
    for pid in held:
        try:
            resume(pid)
        except OSError:
            pass


if __name__ == '__main__' and sys.argv[1:] == ['--watchdog']:
    _watch()
