"""Stop a program and the ones it started, and nothing else. Windows gives an ended program's id to the next one, and a program
keeps the id of its parent after that parent has ended. So "every process whose parent id is N" (taskkill /T) can name programs
of somebody else: their real parent had the id N before ours did. Route check on a build laptop, 2026-12-28: a limiter that went by such
ids caught 265 foreign processes; the same mistake in a stop would have ended them.

The rule, for each process stopped:
- it is one asked for by id (the caller's own child, still held or named with its start time), or it matches a folder (in_folder);
- or its parent is already on the list, still runs with the start time it was listed with, and it started after that parent. The
  parent has held its id since before the child began, so the child is really its own;
- its id and start time are read again right before the kill, and the kill goes through psutil, which checks them once more.
Never this process or one above it. What will be stopped is said first: id, name, command line.

A program whose own parent has ended is not found through that parent; in_folder finds it when it names the folder.

The file is complete by itself (standard library and psutil), so its text can be sent to a build machine over ssh and run there.
A PowerShell script calls it as: py -3.12 own_stop.py PID STARTED (STARTED: the process's .StartTime.ToFileTimeUtc()).
The stops that still go by parent id alone are listed in docs/LESSONS.md, "Stops still by parent id": each is in a stamp.
Nearest existing: tools/bounded.py kill_tree - the time limit's kill, which now uses this; psutil's children(recursive=True) -
compares a grandchild with the root's start time only, not with its own parent's.
"""
import json
import os
import re
import stat
import sys
import time

SCANS = 6  # looks for what is left; a program can start another between the look and the stop
RUN = re.compile(r"^[A-Za-z]:/(?:[^/]+/)*\.work/rr/[0-9a-f]{5}$")  # the only folder clear() ever deletes (tools/route_left.py)


def slash(p):
    return str(p or "").replace("\\", "/").rstrip("/")


def say(line):
    print("  " + line, flush=True)


def table():
    """{pid: (start time, parent pid)} of the machine's processes now; one that cannot be read is left out, so never stopped."""
    import psutil
    out = {}
    for p in psutil.process_iter():
        try:
            with p.oneshot():
                out[p.pid] = (p.create_time(), p.ppid())
        except (psutil.Error, OSError):
            continue
    return out


def above():
    """This process and the ones it runs under."""
    import psutil
    me = psutil.Process()
    return {me.pid, *(p.pid for p in me.parents())}


def family(roots, procs=None):
    """[(pid, start time)] of roots ([(pid, start time)]) that still run, and what they started, top down (module rule)."""
    procs, spare = table() if procs is None else procs, above()
    kids = {}
    for pid, (at, parent) in procs.items():
        kids.setdefault(parent, []).append((pid, at))
    out, todo = [], [r for r in roots if r[0] in procs and procs[r[0]][0] == r[1]]
    while todo:
        pid, at = todo.pop(0)
        if (pid, at) in out or pid in spare or pid <= 4:
            continue
        out.append((pid, at))
        todo += [(k, t) for k, t in kids.get(pid, []) if t >= at and k != pid]
    return out


def stop(listed, log=say):
    """Stops each (pid, start time) that is still that same process. How many were."""
    import psutil
    held = []
    for pid, at in listed:
        try:
            p = psutil.Process(pid)
            if p.create_time() != at:
                continue
            try:
                line = " ".join(p.cmdline())[:200]
            except (psutil.Error, OSError):
                line = "command line not readable"
            held.append((p, at))
            log("stopping %d %s: %s" % (pid, p.name(), line))
        except (psutil.Error, OSError):
            continue
    n = 0
    for p, at in held:
        try:
            if psutil.Process(p.pid).create_time() == at:
                p.kill()
                n += 1
        except (psutil.Error, OSError):
            continue
    psutil.wait_procs([p for p, _ in held], timeout=10)
    return n


def tree(pid, created=None, names=None, log=say):
    """The program pid and what it started. How many were stopped. For an id the caller does not hold as its own child (read from
    a file or a list), one of these says it is still the same program, else nothing is stopped: created, its start time; names, a
    text its command line must hold (slashes and case alike)."""
    try:
        import psutil
    except ImportError:  # nothing can be checked: its children are left rather than guessed at
        if created is not None or names is not None:
            log("psutil is not installed here, so process %s cannot be checked: not stopped" % pid)
            return 0
        log("psutil is not installed here: only process %s itself is stopped, not what it started" % pid)
        os.kill(int(pid), 9)
        return 1
    try:
        p = psutil.Process(int(pid))
        at = p.create_time()
        if names is not None and slash(names).lower() not in slash(" ".join(p.cmdline())).lower():
            return 0
    except (psutil.Error, OSError):
        return 0
    if created is not None and abs(at - created) > 0.01:
        return 0
    n, roots = 0, [(int(pid), at)]
    for _ in range(SCANS):
        roots = family(roots)
        if not roots:
            break
        n += stop(roots, log)
    return n


def in_folder(folder, procs=None):
    """[(pid, start time)] of the programs that are folder's own: a Python whose command line names it (or whose GM_DATA is in
    it, the Game Monitor's private copy), or a program stored in it. A shell or an editor that only names it is not."""
    import psutil
    want, out = slash(folder).lower() + "/", []
    for pid, (at, _) in (table() if procs is None else procs).items():
        try:
            p = psutil.Process(pid)
            if p.name().lower().startswith("py"):
                line = " ".join(p.cmdline())
                mine = want in slash(line).lower() + "/" or (
                    "server.py" in line and want in slash(p.environ().get("GM_DATA")).lower() + "/")
            else:
                mine = slash(p.exe()).lower().startswith(want)
            if mine and p.create_time() == at:
                out.append((pid, at))
        except (psutil.Error, OSError):
            continue
    return out


def stop_folder(folder, log=say):
    """Everything in_folder finds and what it started, until a look finds none. (how many stopped, how many are left)."""
    n = 0
    for _ in range(SCANS):
        procs = table()
        found = family(in_folder(folder, procs), procs)
        if not found:
            return n, 0
        n += stop(found, log)
    return n, len(family(in_folder(folder)))


def _delete(folder):
    """folder deleted; a link inside it is removed as a link, so nothing behind it is touched. The first thing that would not go."""
    first = None
    for e in list(os.scandir(folder)):
        try:
            if e.is_junction() or e.is_symlink():
                (os.rmdir if e.is_dir() else os.unlink)(e.path)
            elif e.is_dir(follow_symlinks=False):
                first = _delete(e.path) or first
            else:
                try:
                    os.unlink(e.path)
                except PermissionError:  # a read-only file (git's)
                    if os.stat(e.path).st_nlink > 1:
                        raise  # a hard link to his disc file: its attributes are his too
                    os.chmod(e.path, stat.S_IWRITE)
                    os.unlink(e.path)
        except OSError as x:
            first = first or "%s: %s" % (slash(e.path), x.strerror or x)
    try:
        os.rmdir(folder)
    except OSError as x:
        first = first or "%s: %s" % (slash(folder), x.strerror or x)
    return first and first.replace("//?/", "")


def clear(folder, log=say):
    """A route's own folder: its programs stopped, then it is deleted. {"stopped", "left", "gone", "held"}."""
    folder = slash(folder)
    assert RUN.match(folder), "not a route's own folder: %s" % folder
    n, left = stop_folder(folder, log)
    held = "%d program(s) of it would not stop" % left if left else None
    for _ in range(3 if not left else 0):  # an ended program can hold a file for a moment
        held = _delete("\\\\?\\" + folder.replace("/", "\\") if os.name == "nt" else folder) if os.path.isdir(folder) else None
        if not held:
            break
        time.sleep(1)
    return {"stopped": n, "left": left, "gone": not os.path.exists(folder), "held": held}


def _main(params):
    """Run on a build machine from this file's text (tools/route_left.py): the log lines, then one OWN-STOP line."""
    out = {}
    try:
        import psutil  # noqa: F401
    except ImportError:  # -I leaves the user's own site folder out, where pip may have put it
        import site
        sys.path.append(site.getusersitepackages())
        try:
            import psutil  # noqa: F401
        except ImportError:
            print("OWN-STOP " + json.dumps({"fail": "psutil is not installed there, so nothing was stopped or deleted"}))
            return
    if params.get("remove"):
        try:
            os.unlink(params["remove"])
        except FileNotFoundError:
            pass
        except OSError as x:
            out["remove"] = str(x)
    if params.get("folder"):
        out.update(clear(params["folder"]))
    print("OWN-STOP " + json.dumps(out))


if __name__ == "__main__" and "OWN_STOP" in globals():
    _main(json.loads(globals()["OWN_STOP"]))
elif __name__ == "__main__" and len(sys.argv) == 3:  # own_stop.py PID STARTED (PowerShell's .StartTime.ToFileTimeUtc())
    tree(int(sys.argv[1]), created=int(sys.argv[2]) / 1e7 - 11644473600)
