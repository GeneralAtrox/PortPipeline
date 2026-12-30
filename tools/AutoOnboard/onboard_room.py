"""The room a run gets, checked and set before any work: the length of the project folder's path, and the threads it may use.

Path length. The compiler, the linker, CMake's compiler test and the judge's runners cannot open a file whose path has 260
characters or more (Python can, where Windows' long paths are on, so nothing stopped earlier). Route check on a build laptop,
2026-12-28: a game folder of 151 characters cost a night; the junk check already loses its answers at 140 (tools/tool_fault.py).
longest() is the longest path the kit hands to such a program below the project folder, built from the names the code uses:
- core/junk_ram.oracle, under dp_judge.py's mirror: ...\\junk_ram\\oracle\\ADDR_KEY.tmpPID_THREAD\\zero.txt (Dreamcast);
- core/junk_ram._xemu_runner beside it: xemu_KEY.tmpPID_THREAD\\xe_ghmem.obj (Dreamcast);
- CMake's compiler test in port\\build\\onboard_gap: ...\\cmTC_xxxxx.dir\\intermediate.manifest (every console).
CMake shortens its own object paths (CMAKE_OBJECT_PATH_MAX). MARGIN covers a name grown a little since.

Threads. A build machine's kit copy may hold .work/threads.txt ("10-19" or "0,2,4"): autoonboard.py puts itself on those
threads at its start, and every process it starts inherits that (Windows and Linux), so nothing outside the run is touched.
The kit sizes its work to the threads it may use (core/admit.cpus). tools/route_check.py --threads writes the file.

Nearest existing: core/admit.cpus - reads the threads a process may use, sets none; tools/AutoOnboard/onboard_safename.py -
makes a name safe for the tools, knows nothing of where the project stands.
"""
import pathlib
import re

LIMIT, MARGIN = 259, 5  # Windows' MAX_PATH less its end mark
PID = "9" * 6 + "_" + "9" * 6
GAP_CMAKE = r"port\build\onboard_gap\CMakeFiles\CMakeScratch\TryCompile-xxxxxx\CMakeFiles\cmTC_xxxxx.dir\intermediate.manifest"
THREADS = "threads.txt"


def alnum(s):  # dp_judge.wsname
    return "".join(c for c in s if c.isalnum())


def workspaces(project, name):
    """[(workspace folder, its mirror's name)]: decomp, and the overlays' decomp-NAME (an 8-letter one when none is known yet)."""
    try:
        more = [d.name for d in pathlib.Path(project).glob("decomp-*") if d.is_dir()]
    except OSError:
        more = []
    return [("decomp", alnum(name))] + [(w, alnum(w)) for w in (more or ["decomp-OVERLAYS"])]


def longest(project, console):
    """The longest path below the project folder that a program with the 259 limit opens."""
    out = [GAP_CMAKE]
    if console == "dreamcast":
        name = re.split(r"[\\/]", str(project).rstrip("\\/"))[-1]
        for ws, mirror in workspaces(project, name):
            junk = rf"{ws}\translated_port\mirror\{mirror}\build\junk_ram"
            out += [rf"{junk}\oracle\{'8' * 8}_{'k' * 24}.tmp{PID}\zero.txt", rf"{junk}\xemu_{'k' * 16}.tmp{PID}\xe_ghmem.obj"]
    return max(out, key=len)


def problem(project, console, where=""):
    """The plain sentence when project's path leaves too little room, else None. A Linux path has no such limit."""
    p = str(project).rstrip("\\/")
    if p.startswith("/"):
        return None
    room = LIMIT - MARGIN - 1 - len(longest(project, console))
    if len(p) <= room:
        return None
    return (f"the game folder's path{where} is too long: {len(p)} characters, and at most {room} leave room for the files the "
            f"Windows compiler and test tools make inside it (their limit is {LIMIT + 1}). Folder: {p}. Move it to a shorter "
            f"one, for example {re.split(r'[\\/]', p)[0]}\\Projects\\{re.split(r'[\\/]', p)[-1]}, and start again. Nothing was started")


def parse(text):
    """"10-19" or "0,2,4-7" as a sorted list of thread numbers."""
    out = set()
    for part in re.split(r"[,\s]+", str(text).strip()):
        m = re.fullmatch(r"(\d+)(?:-(\d+))?", part)
        if not m:
            raise ValueError(f"not a thread list: {text!r} (use 10-19 or 0,2,4)")
        out |= set(range(int(m[1]), int(m[2] or m[1]) + 1))
    return sorted(out)


def threads(tool):
    """This process put on the kit copy's own thread list; the list, or None without one. A bad list stops the run: running
    on every thread is what the list is there to prevent."""
    f = pathlib.Path(tool) / ".work" / THREADS
    if not f.is_file():
        return None
    import psutil
    want = parse(f.read_text(encoding="utf-8"))
    psutil.Process().cpu_affinity(want)
    return want
