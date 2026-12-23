"""OS-level probes for perf_test_run.py: live-PID checks, jobreg.py active-job lock probing, foreign game detection,
and CPU/per-core load sampling. Uses psutil when available and real Windows ctypes/tasklist fallbacks otherwise.

Nearest existing: port/tools/perf_machine.py - reads CPU/process snapshots via psutil only and returns empty/0.0 when
psutil is absent; perf_test needs working fallbacks and active jobreg lock detection without mutating jobreg state.
"""
import csv
import ctypes
import json
import os
import pathlib
import subprocess
import sys
import tempfile
import time

NO_WINDOW = 0x08000000
CORE_BUSY_PCT = 75.0           # >= 2 cores sustained here means the host is not quiet
SINGLE_CORE_PEGGED_PCT = 90.0  # even 1 core sustained here means a busy thread
GAME_EXES = (
    "xbp_run.exe", "port.exe", "game.exe", "xenon_run.exe", "dc_run.exe",
    "gc_run.exe", "xbox_run.exe", "nhlhitz_port.exe", "n64_run.exe",
    "gba_port.exe", "ymir-qa.exe", "sweep.exe", "bbros_app.exe", "gain_ground_runtime.exe",
)


class _FILETIME(ctypes.Structure):
    _fields_ = [("lo", ctypes.c_uint32), ("hi", ctypes.c_uint32)]


def _ft_val(ft):
    return (ft.hi << 32) | ft.lo


def _win_k32():
    return ctypes.WinDLL("kernel32", use_last_error=True)


def _alive_win(pid, started=None):
    k32 = _win_k32()
    h = k32.OpenProcess(0x1000, False, pid)  # PROCESS_QUERY_LIMITED_INFORMATION
    if not h:
        return ctypes.get_last_error() == 5  # ERROR_ACCESS_DENIED: process exists
    try:
        code = ctypes.c_ulong()
        if not k32.GetExitCodeProcess(h, ctypes.byref(code)) or code.value != 259:  # STILL_ACTIVE
            return False
        if started is not None:
            ct, et, kt, ut = _FILETIME(), _FILETIME(), _FILETIME(), _FILETIME()
            if k32.GetProcessTimes(h, ctypes.byref(ct), ctypes.byref(et), ctypes.byref(kt), ctypes.byref(ut)):
                return (_ft_val(ct) / 1e7 - 11644473600.0) <= started + 5.0
        return True
    finally:
        k32.CloseHandle(h)


def alive(pid, started=None):
    """True when pid is running (and not reused when started is given). Uses ctypes/kill when psutil is absent."""
    try:
        pid = int(pid)
    except (TypeError, ValueError):
        return False
    if pid <= 0:
        return False
    try:
        import psutil
        if not psutil.pid_exists(pid):
            return False
        return psutil.Process(pid).create_time() <= started + 5.0 if started is not None else True
    except ImportError:
        pass
    except Exception:
        return os.name == "nt" and _alive_win(pid, started)
    if os.name == "nt":
        return _alive_win(pid, started)
    try:
        os.kill(pid, 0)
        return True
    except ProcessLookupError:
        return False
    except PermissionError:
        return True


def jobreg_folder():
    checkout = pathlib.Path(__file__).resolve().parent.parent.parent
    if str(checkout) not in sys.path:
        sys.path.insert(0, str(checkout))
    try:
        from tools import jobreg
        return jobreg.settings()[1]
    except Exception:
        base = os.environ.get("LOCALAPPDATA") or tempfile.gettempdir()
        if os.name != "nt":
            base = os.environ.get("XDG_STATE_HOME") or os.path.join(os.path.expanduser("~"), ".local", "state")
        return pathlib.Path(os.environ.get("DP_JOBS_DIR") or pathlib.Path(base) / "DecompPipeline" / "job_registry")


def probe_os_lock(path):
    """True when another process holds an OS lock on path (read-only probe; never creates or unlinks)."""
    try:
        fd = os.open(path, os.O_RDWR)
    except FileNotFoundError:
        return False
    except PermissionError:
        return True
    except OSError:
        return False
    try:
        if os.name == "nt":
            import msvcrt
            os.lseek(fd, 0, os.SEEK_SET)
            try:
                msvcrt.locking(fd, msvcrt.LK_NBLCK, 1)
            except OSError:
                return True
            msvcrt.locking(fd, msvcrt.LK_UNLCK, 1)
            return False
        import fcntl
        try:
            fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except OSError:
            return True
        fcntl.flock(fd, fcntl.LOCK_UN)
        return False
    finally:
        os.close(fd)


def active_jobreg_jobs():
    """Plain descriptions of currently locked jobreg.py jobs (from job_registry/running/*.lock)."""
    running_dir = jobreg_folder() / "running"
    if not running_dir.is_dir():
        return []
    out = []
    for lp in sorted(running_dir.glob("*.lock")):
        if not probe_os_lock(lp):
            continue
        try:
            rec = json.loads(lp.with_suffix(".owner").read_text(encoding="utf-8"))
            out.append(f"pid {rec.get('pid', '?')}: {rec.get('purpose') or rec.get('command') or lp.stem}")
        except (OSError, ValueError):
            out.append(lp.stem)
    return out


def _win_sys_times():
    idle, kernel, user = _FILETIME(), _FILETIME(), _FILETIME()
    if not _win_k32().GetSystemTimes(ctypes.byref(idle), ctypes.byref(kernel), ctypes.byref(user)):
        return None
    return _ft_val(idle), _ft_val(kernel), _ft_val(user)


def _win_per_core_times():
    n = os.cpu_count() or 1
    buf = (ctypes.c_int64 * (6 * n))()
    ret = ctypes.c_ulong()
    if ctypes.WinDLL("ntdll").NtQuerySystemInformation(8, buf, ctypes.sizeof(buf), ctypes.byref(ret)) != 0:
        return None
    return [(buf[6 * i], buf[6 * i + 1], buf[6 * i + 2]) for i in range(n)]


def sample_cpu(interval_s):
    """(whole-machine cpu %, per-core list or None) measured over interval_s, with Windows ctypes fallback."""
    try:
        import psutil
        per = psutil.cpu_percent(interval=interval_s, percpu=True)
        return (sum(per) / len(per) if per else 0.0), per
    except ImportError:
        pass
    if os.name == "nt":
        s1, p1 = _win_sys_times(), _win_per_core_times()
        time.sleep(interval_s)
        s2, p2 = _win_sys_times(), _win_per_core_times()
        span = (s2[1] - s1[1]) + (s2[2] - s1[2]) if (s1 and s2) else 0
        total = (100.0 * (span - (s2[0] - s1[0])) / span) if span > 0 else 0.0
        per = None
        if p1 and p2 and len(p1) == len(p2):
            per = [((100.0 * (((b[1] - a[1]) + (b[2] - a[2])) - (b[0] - a[0])) / ((b[1] - a[1]) + (b[2] - a[2])))
                    if ((b[1] - a[1]) + (b[2] - a[2])) > 0 else 0.0) for a, b in zip(p1, p2)]
        return total, per
    time.sleep(interval_s)
    return 0.0, None


def core_contention(per_core_samples):
    """Plain reason if cores are sustained busy across samples (catches 2 pegged cores on a 24-thread CPU), else ''."""
    valid = [s for s in per_core_samples if s]
    if not valid or len({len(s) for s in valid}) != 1:
        return ""
    sustained = [min(s[i] for s in valid) for i in range(len(valid[0]))]
    busy_two = sorted((v for v in sustained if v >= CORE_BUSY_PCT), reverse=True)
    if len(busy_two) >= 2:
        return f"{len(busy_two)} cores sustained busy ({', '.join(f'{v:.0f}%' for v in busy_two[:3])})"
    pegged = [v for v in sustained if v >= SINGLE_CORE_PEGGED_PCT]
    return f"a core is sustained busy ({max(pegged):.0f}%)" if pegged else ""


def proc_cpu_seconds(pid):
    """Total user+system CPU seconds of pid (and readable children via psutil), with Windows GetProcessTimes fallback."""
    try:
        import psutil
        p = psutil.Process(pid)
        t = p.cpu_times()
        total = t.user + t.system
        for c in p.children(recursive=True):
            try:
                ct = c.cpu_times()
                total += ct.user + ct.system
            except Exception:
                pass
        return total
    except ImportError:
        pass
    except Exception:
        return 0.0
    if os.name == "nt":
        k32 = _win_k32()
        h = k32.OpenProcess(0x1000, False, pid)
        if not h:
            return 0.0
        try:
            ct, et, kt, ut = _FILETIME(), _FILETIME(), _FILETIME(), _FILETIME()
            if k32.GetProcessTimes(h, ctypes.byref(ct), ctypes.byref(et), ctypes.byref(kt), ctypes.byref(ut)):
                return (_ft_val(kt) + _ft_val(ut)) / 1e7
        finally:
            k32.CloseHandle(h)
    return 0.0


def foreign_games(mine=()):
    """Names of running port/game executables not in mine. Uses tasklist/ps when psutil is absent."""
    mine_set = set(mine)
    try:
        import psutil
        return [p.info["name"] for p in psutil.process_iter(["pid", "name"])
                if (p.info["name"] or "").lower() in GAME_EXES and p.pid not in mine_set]
    except ImportError:
        pass
    if os.name == "nt":
        try:
            out = subprocess.run(["tasklist", "/FO", "CSV", "/NH"], capture_output=True, text=True, timeout=15,
                                 creationflags=NO_WINDOW).stdout
            found = []
            for row in csv.reader(out.splitlines()):
                if len(row) >= 2 and row[0].lower() in GAME_EXES:
                    try:
                        if int(row[1]) not in mine_set:
                            found.append(row[0])
                    except ValueError:
                        found.append(row[0])
            return found
        except (OSError, subprocess.SubprocessError):
            return []
    try:
        out = subprocess.run(["ps", "-eo", "pid=,comm="], capture_output=True, text=True, timeout=15).stdout
        return [p[1] for ln in out.splitlines() if len(p := ln.strip().split(None, 1)) == 2
                and p[1].lower() in GAME_EXES and (not p[0].isdigit() or int(p[0]) not in mine_set)]
    except (OSError, subprocess.SubprocessError):
        return []
