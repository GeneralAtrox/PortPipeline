"""When the test tools fail, not the function under test: told apart from a verdict, and never remembered as one.

Route check on a build laptop, 2026-12-28: the game folder was 151 characters deep, so the judge's own test runner did not compile
(cl could not create an object file past 259 characters). 1,147 functions got the row ERROR, the boot stage built with the 23
others and said nothing. A little shorter (140) and the runner builds but cannot open its own files: every function passed
with the junk-memory check silently left out. Four GameCube games held 18,727 rows "config key 'vcvars' is not set" from a
machine with no compiler, all counted as judged, so no later pass took them up.

The rule:
- KIT: what every function needs (the shared runner, the compiler's settings, the judge's own files). It fails twice in a
  row: the pass stops at once, as a fault of the step, with the first real error.
- OWN: a file of one function's own build that could not be made (a full disk, a lock, a path too long). Tried once more;
  then its row says "tool fault: ...". MASS of them in one pass are a fault of the step; fewer are not.
- Everything else (no vectors, a refused parameter kind, a compile error in the C, a timeout) is a verdict, as before.
- A tool fault is never a verdict: such rows are taken out again (reopen: the translate pass, at its next start; boot: the
  port-form results, at once), so the functions are judged as soon as the cause is gone.

Nearest existing: tools/prepare_halt.py - the prepare's run-wide stops, by exception type; the judge's failures arrive as text
in a row (dp_judge.py, translate_backlog.py) and need their own rule. tools/ is in no judge stamp, so nothing is judged again
because of this file.
"""
import json
import os
import pathlib
import re
import shutil
import sys
import threading
import time

MASS = 8        # this many OWN faults in one pass are the machine's, not the functions'
SHARE = 0.05    # port-form ERROR rows of any other kind: a fault above MASS and this share of the rows
ROW, STOPPED = "tool fault: ", "stopped by a tool fault: "
KIT = re.compile(r"xemu runner build failed|could not load the Visual Studio environment|config key \\*'\w+\\*' is not set|"
                 r"JudgeChanged\(")
OWN = re.compile(r"C1083: Cannot open compiler (?:generated|intermediate) file|error C1085|LNK1104|LNK1168|LNK1181|LNK1201|"
                 r"LNK1318|error D80\d\d|unable to open output file|cannot open output file|No space left on device|"
                 r"\b(?:PermissionError|FileExistsError|NotADirectoryError|BlockingIOError|MemoryError|OSError)\(")
ERR = re.compile(r"^(?:tool fault: )?\w+Error: |fatal error|error (?:C|LNK|D|RC)\d+|: error|unable to open|cannot open|No space left")

_lock, _stop, _own = threading.Lock(), [], []


def of(text):
    """"kit", "own" or None: whose failure this error text is."""
    t = str(text or "")
    return "kit" if KIT.search(t) or t.startswith(ROW + "[kit]") else "own" if OWN.search(t) or t.startswith(ROW) else None


def first(text, cap=260):
    """The telling line of an error text (a repr's \\n counts as a line end): the compiler's own error, else the first line."""
    lines = [re.sub(r"['\"]\)$", "", ln.strip()).strip(" '\"") for ln in re.split(r"\\r\\n|\\n|\r?\n", str(text or "").replace("\\\\", "\\")) if ln.strip()]
    hit = next((ln for ln in lines if ERR.search(ln)), lines[0] if lines else "")
    return " ".join(hit.removeprefix(ROW).removeprefix("[kit] ").split())[:cap]


def system(e):
    """The text of an exception that is the machine's, not the function's: any operating-system error or no memory. A missing
    file is the harness's own (no vectors.txt), unless its path is too long for Windows."""
    if not isinstance(e, (OSError, MemoryError)):
        return None
    name = str(getattr(e, "filename", None) or "")
    if isinstance(e, FileNotFoundError) and len(name) < 260:
        return None
    return f"{ROW}{type(e).__name__}: {getattr(e, 'strerror', None) or e}{f': {name} ({len(name)} characters)' if name else ''}"


def in_row(r):
    """(kind, error text) of a judge row (dp_judge's, or an attempt's) that holds a tool fault, else (None, "")."""
    if r.get("verdict") in ("ERROR", "NOJUDGE"):
        return of(r.get("why")), str(r.get("why") or "")
    if r.get("verdict") == "FAIL" and r.get("stage") == "build":
        text = "\n".join(map(str, r.get("build") or []))
        return of(text), text
    return None, ""


# ------------------------------------------------------------------------------------- the translate pass
def attempt(new_probe, judge):
    """(probe, att, why) of judge(new_probe()): why is None, or why there is no verdict. A tool fault is tried once more."""
    for last in (False, True):
        probe, att, why = new_probe(), None, None
        try:
            att = judge(probe)
        except Exception as e:  # noqa: BLE001  one function the tester cannot handle must not end the run of the others
            why = system(e) or f"tester error: {e!r}"
        kind, text = in_row(att) if att else in_row({"verdict": "NOJUDGE", "why": why})
        if kind is None:
            return probe, att, why and why[:300]
        if not last:
            time.sleep(0.5)
    line = first(text.removeprefix("tester error: "))
    with _lock:
        (_stop if kind == "kit" else _own).append(line)
        if len(_own) >= MASS and not _stop:
            _stop.append(f"{len(_own)} functions, first: {_own[0]}")
    return probe, None, ROW + ("[kit] " if kind == "kit" else "") + line


def stopped():
    return bool(_stop)


def end(rows=()):
    """The end of a pass (or of its merged parts): ends the run when the tools failed, naming the first real error."""
    own = [r for r in rows if str(r.get("why") or "").startswith(ROW)]
    if _stop or len(own) >= MASS:
        sys.exit(f"translate_backlog: {STOPPED}{_stop[0] if _stop else f'{len(own)} functions, first: ' + first(own[0]['why'])}. "
                 "No function is blamed: they are judged again at the next run once this is fixed")


def reopen(run):
    """wave_game's start: rows an earlier pass left for a tool fault are taken out, so their functions are judged now."""
    from core import filelock
    f = run.ws / "state" / "wave_game_translate.tsv"
    if not f.is_file():
        return
    with filelock.locked(f):
        lines = f.read_text(encoding="utf-8", errors="replace").splitlines(keepends=True)
        latest = {p[0]: p for p in (ln.rstrip("\n").split("\t") for ln in lines) if len(p) > 4}
        gone = {a: p[4] for a, p in latest.items() if p[1] in ("NOJUDGE", "ERROR") and of(p[4])
                or p[1] == "FAIL" and p[2] == "build" and of(p[4])}
        if not gone:
            return
        tmp = f.with_suffix(".tool_fault.tmp")
        tmp.write_text("".join(ln for ln in lines if ln.split("\t", 1)[0] not in gone), encoding="utf-8", newline="\n")
        os.replace(tmp, f)
    run.st["translated"] = [a for a in run.st.get("translated") or [] if a not in gone]
    run.st["steps"].pop("translate", None)
    run.save()
    run.log(f"translate: {len(gone)} function(s) had no verdict because the test tools failed ({first(next(iter(gone.values())))}): "
            "judged now")


# ------------------------------------------------------------------------------------- the boot's port-form judge
def empty_answers(txd):
    """The junk check's answer folders whose zero.txt is empty, when at least half of the newest 200 are (MASS or more): the
    original's runner could not open its files, so the check was left out of every PASS. A few are normal (8 of 11,960 in
    Dynamite Cop: the original itself hangs on the first vector)."""
    dirs = [d for o in pathlib.Path(txd).glob("mirror/*/build/junk_ram/oracle") for d in os.scandir(o) if d.is_dir()]
    dirs = sorted(dirs, key=lambda d: d.stat().st_mtime, reverse=True)[:200]

    def empty(d):
        try:
            return os.stat(os.path.join(d.path, "zero.txt")).st_size == 0
        except OSError:
            return False
    out = [pathlib.Path(d.path) for d in dirs if empty(d)]
    return out if len(out) >= MASS and len(out) * 2 >= len(dirs) else []


def boot(results, txd, memo="memo.jsonl"):
    """(fault or None, note or None) of a port-form results file. Tool-fault rows leave the file (no row: judged again)."""
    try:
        rows = json.loads(pathlib.Path(results).read_text(encoding="utf-8"))
    except (OSError, ValueError, TypeError):
        return None, None
    bad = [(r["addr"], text) for r in rows for kind, text in [in_row(r)] if kind]
    odd = [r for r in rows if r.get("verdict") == "ERROR" and not in_row(r)[0]]
    blank = empty_answers(txd)
    gone = {a for a, _ in bad} | {d.name.split("_")[0] for d in blank}
    if gone:
        tmp = pathlib.Path(results).with_suffix(".tool_fault.tmp")
        tmp.write_text(json.dumps([r for r in rows if r["addr"] not in gone], indent=1), encoding="utf-8")
        os.replace(tmp, results)
    for d in blank:
        shutil.rmtree(d, ignore_errors=True)
    if blank:  # their kept PASSes were made without the junk check
        (pathlib.Path(txd) / memo).unlink(missing_ok=True)
    judged = sum(1 for r in rows if r.get("verdict") in ("PASS", "FAIL", "ERROR"))
    if len(bad) >= MASS or bad and len(bad) * 2 >= judged:
        return f"{len(bad)} of {len(rows)} functions were not judged because the test tools failed: {first(bad[0][1])}", None
    if blank:
        return (f"the junk-memory check was left out of {len(blank)} functions: its runner could not open its own files "
                f"(empty answer files, first {blank[0] / 'zero.txt'})"), None
    if len(odd) > max(MASS, SHARE * len(rows)):
        return f"the judge itself failed on {len(odd)} of {len(rows)} functions: {first(odd[0].get('why'))}", None
    said = [f"{len(bad)} function(s) not judged, the test tools failed on them ({first(bad[0][1], 120)}): tried again next time"] if bad else []
    said += [f"{len(odd)} function(s) the judge cannot test ({first(odd[0].get('why'), 120)})"] if odd else []
    return None, "; ".join(said) or None
