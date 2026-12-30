"""Which compiler and system judged a function, when it was not the kit's own judge (MSVC on Windows).

The judge compiles the raw C and runs it, so a verdict can depend on the compiler: clang on a Linux server, or DP_JUDGE_CC=clang
on Windows (core/ccdriver.py). The judge stamp already keeps the two apart for the memos, but a verdict on its own did not say
which one gave it: PASS from a server looked like PASS from here. tools/translate_backlog.py now marks what it judged:
  each row and ledger attempt   "judged_by": "clang 19.1.1 on linux"
  state/judged_by.tsv           address, label: one line as each function is judged, so a run cut short has it too (the last line counts)
  the run's summary, GAPS.md    one line with the count and how to confirm it
MSVC on Windows writes nothing, so its files stay byte for byte what they were, and a function MSVC judges again loses its mark at that run's end.
It is not in core/: every core/*.py is part of the judge stamp, and a label must not make every kept verdict old.

usage: py -3.12 tools/judge_platform.py WS   the marks a workspace holds (exit 1 when some verdicts still wait for MSVC)

Nearest existing: core/ccdriver.Clang.identity - the stamp's line (path, size, mtime, flags of the compiler): exact for a hash,
different on every machine, and never written beside a verdict.
"""
import json
import pathlib
import re
import sys

CONFIRM = ("confirm on Windows: py -3.12 tools/translate_backlog.py --project WS --record --rejudge "
           "(no Ghidra; the harnesses are reused)")
_LABEL = {}


def label(cfg=None):
    """None for MSVC on Windows, else "<compiler> <version> on <system>"."""
    from core import ccdriver
    drv = ccdriver.get(cfg)
    if drv.name == "msvc":
        return None
    if drv.name not in _LABEL:
        m = re.search(r"version (\d+(?:\.\d+)*)", drv.identity(cfg) or "")
        _LABEL[drv.name] = f"{drv.name} {m.group(1) if m else '(version unknown)'} on {sys.platform}"
    return _LABEL[drv.name]


def note(state, pairs):
    """Appends (address, label or '') lines in one write: several judge processes share the file."""
    text = "".join(f"{addr}\t{who}\n" for addr, who in pairs)
    if text:
        with open(state / "judged_by.tsv", "ab", buffering=0) as f:
            f.write(text.encode())


def mark(cfg, att, state, addr):
    """The attempt, saying who judged it, noted before its verdict is recorded (nothing for MSVC on Windows)."""
    who = label(cfg)
    if who and att is not None:
        att["judged_by"] = who
        note(state, [(addr, who)])
    return att


def last(state):
    f = pathlib.Path(state) / "judged_by.tsv"
    rows = [ln.split("\t") for ln in f.read_text(encoding="utf-8").splitlines()] if f.is_file() else []
    return {r[0]: r[1] for r in rows if len(r) == 2}


def settle(state, rows):
    """At a run's end, with its verdicts recorded: a function whose new verdict has another judge, or MSVC, loses the old mark."""
    was = last(state)
    note(state, [(r["addr"], r.get("judged_by") or "") for r in rows if (r.get("judged_by") or "") != was.get(r["addr"], "")])


def of(rows):
    """{label: [addresses]} of rows not judged by MSVC."""
    out = {}
    for r in rows:
        if r.get("judged_by"):
            out.setdefault(r["judged_by"], []).append(r["addr"])
    return out


def held(ws):
    """{label: [addresses]} of a workspace's verdicts that still wait for MSVC."""
    return of({"addr": a, "judged_by": w} for a, w in sorted(last(pathlib.Path(ws) / "state").items()))


def verdicts(ws):
    """{address: latest verdict} of a workspace, a run cut short included: state/translator_verdicts.json is written at a run's end only,
    the rows file as each function ends. The newer file wins; a function the ledger holds as matched passed."""
    st, got = pathlib.Path(ws) / "state", []
    f, g, led = st / "translator_verdicts.json", st / "wave_game_translate.tsv", st / "ledger.json"
    if f.is_file():
        got.append((f.stat().st_mtime, json.loads(f.read_text(encoding="utf-8")).get("functions", {})))
    if g.is_file():
        rows = (ln.split("\t") for ln in g.read_text(encoding="utf-8", errors="replace").splitlines())
        got.append((g.stat().st_mtime, {r[0]: r[1] for r in rows if len(r) > 1}))
    out = {}
    for _, d in sorted(got, key=lambda x: x[0]):
        out.update(d)
    if led.is_file():
        out = {a: "PASS" for a, r in json.loads(led.read_text(encoding="utf-8")).get("functions", {}).items() if r.get("status") == "matched"} | out
    same = {"PASS at cap": "PASS", "NEEDS_INPUTS": "NOVECTORS"}  # the rows file's finer words for the same verdict
    return {a: same.get(v, v) for a, v in out.items()}


def lines(held):
    """One plain line per label of held()."""
    return [f"{len(addrs)} verdict(s) by {who}, not yet confirmed by MSVC; {CONFIRM}" for who, addrs in (held or {}).items()]


def main(argv):
    waiting = held(argv[0])
    print("\n".join(lines(waiting)) or "every verdict here is MSVC's")
    return 1 if waiting else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
