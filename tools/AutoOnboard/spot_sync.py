"""The server's side of spot_job.py: what changed since the last copy home, as one compressed stream, and the state of the runs there.

  python spot_sync.py send --since T [--home DIR]   a .tar.gz on standard output; its last member .spot/sent.json says it is whole
  python spot_sync.py list [--home DIR]             {game: {file: [size, sha256]}} of everything a copy home holds, as JSON

Safe while the runs go on. The state files are read first, then the harnesses and the rest: a function the copied state calls done was
written before that state was, so it is in this copy or an earlier one. Files are chosen by change time (a rename moves it),
from the start of the last copy that arrived whole, so one written during a copy travels again in the next. A prepare builds its harness and
packet in state/prepare_new (not copied) and renames the two folders into place, which moves the folders' times and not the files': there the
folder's time counts too. A copy cut off part way has no sent.json and moves nothing on. The files are onboard_move_ops's lean set: all that is needed to go
on elsewhere, less what is rebuilt.
<home>/.work/pulled-at gets the time of the last whole copy: spot_first.sh holds the idle stop while newer results wait.

Nearest existing: onboard_space.py pack (the "bring back"): one whole archive with a manifest at the end of a job, refused while anything runs
there, twice the room on the disk; onboard_s3results.py: every few minutes, but the small result files only, not enough to go on from.
"""
import argparse
import hashlib
import io
import json
import os
import pathlib
import sys
import tarfile
import time
from concurrent.futures import ThreadPoolExecutor

sys.path[:0] = [str(pathlib.Path(__file__).resolve().parents[n]) for n in (0, 1)]
import judge_platform  # noqa: E402
import onboard_move_ops as O  # noqa: E402

SKIP = ("build", "ghidra_slots", "bench_ghidra")  # of a disc's other programs (decomp-NAME), which O.REBUILT does not name
WORK = (".work/onboard", ".work/repair-pack", ".work/bench", ".work/analysis")


def games(home):
    d = pathlib.Path(home) / "games"
    return sorted(p for p in d.iterdir() if p.is_dir()) if d.is_dir() else []


def files(game):
    """[(relative name, path)] of a game's lean set."""
    parts = sorted(p.name for p in game.iterdir() if p.is_dir() and (p.name == "decomp" or p.name.startswith("decomp-")))
    return [(r, p) for r, p in O._files(game, [*parts, *WORK], lean=True) if r.split("/")[1] not in SKIP and "/state/prepare_new/" not in r]


def runs(home):
    """{game: {rc or None, running, log line, functions judged}} from spot_job.py's .work/analysis folder."""
    out = {}
    for g in games(home):
        a = g / ".work" / "analysis"
        if not (a / "pid").is_file():
            continue
        rc = (a / "rc").read_text().strip() if (a / "rc").is_file() else None
        try:
            alive = os.name != "nt" and os.path.isdir("/proc/%d" % int((a / "pid").read_text()))
        except ValueError:
            alive = False
        log = (a / "log").read_text(encoding="utf-8", errors="replace").strip().splitlines()[-1:] if (a / "log").is_file() else []
        judged = sum(len(judge_platform.verdicts(w)) for w in g.glob("decomp*") if w.is_dir())
        out[g.name] = {"rc": rc, "running": alive and rc is None, "log": "".join(log)[-200:], "judged": judged}
    return out


def send(home, since, out):
    t0, n, size = time.time(), 0, 0
    state_of = runs(home)  # before the files are listed: a run that ends during this copy is still "running" in it, so one more copy follows
    with tarfile.open(fileobj=out, mode="w|gz", compresslevel=1) as tar:
        def add(name, data, mtime):
            i = tarfile.TarInfo(name)
            i.size, i.mtime = len(data), mtime
            tar.addfile(i, io.BytesIO(data))
        for state in (True, False):  # the state first (the docstring says why)
            for g in games(home):
                for rel, p in files(g):
                    if ("/state/" in rel) != state:
                        continue
                    try:
                        st = p.stat()
                        d = p.parent.stat() if "/harness/" in rel or "/packets/" in rel else st
                        if max(st.st_ctime, st.st_mtime, d.st_ctime, d.st_mtime) < since:
                            continue
                        data = p.read_bytes()
                    except FileNotFoundError:  # replaced or retired since the walk: the next copy has what took its place
                        continue
                    add(f"{g.name}/{rel}", data, st.st_mtime)
                    n, size = n + 1, size + len(data)
        note = pathlib.Path(home) / ".work" / "spot-watch" / "note.json"
        taken = json.loads(note.read_text(encoding="utf-8")).get("state") if note.is_file() else None
        add(".spot/sent.json", json.dumps({"at": t0, "files": n, "bytes": size, "seconds": round(time.time() - t0, 1), "runs": state_of,
                                           "taken_back": taken}).encode(), t0)


def listing(home):
    def one(x):
        return x[0], [x[1].stat().st_size, hashlib.sha256(x[1].read_bytes()).hexdigest()]
    with ThreadPoolExecutor(8) as ex:
        return {g.name: dict(ex.map(one, files(g))) for g in games(home)}


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("cmd", choices=("send", "list"))
    ap.add_argument("--home", default=os.path.expanduser("~/dp"))
    ap.add_argument("--since", type=float, default=0.0)
    a = ap.parse_args()
    if a.cmd == "list":
        print(json.dumps(listing(a.home)))
        return
    if a.since:  # everything up to there is home
        mark = pathlib.Path(a.home) / ".work" / "pulled-at"
        mark.parent.mkdir(parents=True, exist_ok=True)
        mark.write_text(str(a.since))
        os.utime(mark, (a.since, a.since))
    send(a.home, a.since, sys.stdout.buffer)


if __name__ == "__main__":
    main()
