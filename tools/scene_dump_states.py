"""The scene dumps' save states left for closed U entries (U142, Dragon Force's USER_FEEDBACK.md).

Copy agent prompt writes <id>.state beside the dump's .json, .ptrec and .bmp (port/base/scene_dump.c), so a fix card can
load the user's moment in seconds. The state is for the fix only: once the dump's U entry is closed (fixed and live, or
closed as not a fault) the card that closes it runs this with --delete. The .json, .ptrec and .bmp (or .png) stay as the
record. A state named by any entry that is still open is kept, and a state no entry names is listed, never deleted.

An entry is a "### Unnn" section of the repo's docs/USER_FEEDBACK.md; the dumps it names are the ids in its text
(YYYYMMDD-HHMMSS, or _N for a second dump in one second). It is closed when its last "- Status:" line starts with Done,
Live, Fixed or Closed (not "Done for ..." with "Partly", "Queued", "In progress", "Answered" and so on).

Closing an entry is not done until this has run: a state stays only while its report is open (the user, 2026-11-23:
"Its important we remove save states after: 1. We can pile them up with attached requests 2. We remove them so they dont
clutter/litter"). One state is about 2 MB compressed (Dragon Force: 1.96 MB, 5.2 MB unpacked), so 20 open reports hold
about 40 MB; orphans (a state no entry names) are listed too and kept for a person to name or delete.

The states are looked for in the repo's docs/user-feedback/dumps, <repo>/data/scene_dumps, <repo>/.work/*/data/scene_dumps
(the onboarding project's data folder, where the launcher's game writes its dumps), <repo>/port/build/*/data/scene_dumps (a
Dreamcast game built in place), <repo>/../play/<repo name>/data/scene_dumps (a Dreamcast game run by its console's launch.py),
Phangrade's own userdata (Base/dist/Games/<id>/userdata/scene_dumps, the id the one whose folder or repository in
Base/data/catalogue.json is the repo's name, found above the repo) and each --dumps DIR.

A dump is a bundle now (<id>-v<vblank>.zip, port/base/scene_bundle.h): its state is state/capture.state inside, counted at its
packed size, and --delete writes the bundle again without it. The rest of the bundle stays as the record.

usage: python tools/scene_dump_states.py --repo <game repo> [--dumps DIR ...] [--delete]
       python tools/scene_dump_states.py --bundle <bundle.zip or a folder of them> [--exe <port.exe>] [--disc <game media>] [--out DIR]
The first prints one line per state (closed, open or unnamed, and its size), then a total; exit code 0. The second takes each
bundle's state and recording out into a folder of their own (--out, else .work/scene_bundles here, which git ignores; the
caller deletes it) and prints the commands that reach its frame on this PC.
Nearest existing: tools/build_prune.py - it prunes superseded build folders by age and variant, not dump evidence by a ledger's entries.
"""
import argparse
import json
import os
import pathlib
import re
import sys
import zipfile

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1] / "port" / "tools"))
import scene_bundle  # noqa: E402

DUMP_ID = re.compile(r"\b(\d{8}-\d{6}(?:_\d+)?)\b")
CLOSED = re.compile(r"^(?:Done|Live|Fixed|Closed)\b", re.I)
WORK = pathlib.Path(__file__).resolve().parents[1] / ".work" / "scene_bundles"
STATE, RECORDING = "state/capture.state", "input/session.ptrec"


def entries(ledger):
    """{U id: (closed, {dump ids})} from a USER_FEEDBACK.md"""
    out, cur, text = {}, None, []

    def close():
        if cur:
            status = [ln.split(":", 1)[1].strip() for ln in text if ln.lstrip().startswith("- Status:")]
            last = status[-1] if status else ""
            out[cur] = (bool(CLOSED.match(last)) and not re.match(r"^partly", last, re.I), set(DUMP_ID.findall("\n".join(text))))

    for line in ledger.splitlines():
        m = re.match(r"^###\s+(U\d+)\b", line)
        if m or line.startswith("## "):
            close()
            cur, text = (m.group(1), []) if m else (None, [])
        elif cur:
            text.append(line)
    close()
    return out


def state_dirs(repo, extra):
    dirs = [repo / "docs" / "user-feedback" / "dumps", repo / "data" / "scene_dumps"]
    work = repo / ".work"
    if work.is_dir():
        dirs += sorted(p / "data" / "scene_dumps" for p in work.iterdir() if p.is_dir())
    build = repo / "port" / "build"
    if build.is_dir():
        dirs += sorted(p / "data" / "scene_dumps" for p in build.iterdir() if p.is_dir())
    dirs += [repo.parent / "play" / repo.name / "data" / "scene_dumps"] + launcher_dirs(repo)
    dirs += [pathlib.Path(d) for d in extra]
    seen, keep = set(), []
    for d in dirs:
        if d.is_dir() and d.resolve() not in seen:
            seen.add(d.resolve())
            keep.append(d)
    return keep


def launcher_dirs(repo):
    """Phangrade's userdata scene_dumps for this game: the catalogue above the repo names its id"""
    for up in repo.resolve().parents:
        cat = up / "Base" / "data" / "catalogue.json"
        if cat.is_file():
            try:
                games = json.loads(cat.read_text(encoding="utf-8")).get("games", [])
            except (OSError, ValueError):
                return []
            return [up / "Base" / "dist" / "Games" / g["id"] / "userdata" / "scene_dumps" for g in games
                    if repo.name in (g.get("folder"), g.get("repository")) and g.get("id")]
    return []


def state_size(path):
    """A loose state's bytes, or a bundle's state as packed in it; None: the bundle holds none (or is not one)"""
    if path.suffix != ".zip":
        return path.stat().st_size
    try:
        with zipfile.ZipFile(path) as z:
            return z.getinfo(STATE).compress_size
    except (OSError, KeyError, zipfile.BadZipFile):
        return None


def drop_state(path):
    """Delete a loose state, or write the bundle again without its own"""
    if path.suffix != ".zip":
        path.unlink()
        return
    tmp = path.with_suffix(".zip.tmp")
    with zipfile.ZipFile(path) as old, zipfile.ZipFile(tmp, "w") as new:
        for i in old.infolist():
            if i.filename != STATE:
                new.writestr(i, old.read(i))
    os.replace(tmp, path)


def survey(repo, extra=()):
    """[(path, verdict, entries)] for every <id>.state and every bundle with a state: verdict 'closed' (every entry naming it is closed), 'open' or 'unnamed'"""
    ledger = repo / "docs" / "USER_FEEDBACK.md"
    es = entries(ledger.read_text(encoding="utf-8")) if ledger.exists() else {}
    rows = []
    for d in state_dirs(repo, extra):
        for st in sorted(d.glob("*.state")) + [z for z in sorted(d.glob("*.zip")) if state_size(z) is not None]:
            dump = DUMP_ID.search(st.stem)
            named = sorted(u for u, (_, ids) in es.items() if st.stem in ids or (dump and dump.group(1) in ids))
            if not named:
                verdict = "unnamed"
            elif all(es[u][0] for u in named):
                verdict = "closed"
            else:
                verdict = "open"
            rows.append((st, verdict, named))
    return rows


def reach(bundle, exe, disc, out):
    """The commands that reach each bundle's frame here; exit code 0 if every one can be reached"""
    src = pathlib.Path(bundle)
    bundles = sorted(src.glob("*.zip")) if src.is_dir() else [src]
    missed = not bundles
    if missed:
        print(f"no bundles in {src}")
    for b in bundles:
        work = pathlib.Path(out or WORK) / b.stem
        print(f"{b.name}: unpacked into {work}")
        try:
            cmds = scene_bundle.unpack(b, work, exe, disc, only=(STATE, RECORDING, "capture.json"))
        except scene_bundle.BundleError as e:
            print(e)
            cmds = []
        else:
            scene_bundle.print_commands(cmds)
        missed |= not cmds
    return 1 if missed else 0


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--bundle", help="a dump's .zip, or a folder of them: print the commands that reach its frame")
    ap.add_argument("--exe", help="with --bundle: this PC's port.exe")
    ap.add_argument("--disc", help="with --bundle: this PC's game media")
    ap.add_argument("--out", help="with --bundle: unpack here")
    ap.add_argument("--repo", help="the game's repository (holds docs/USER_FEEDBACK.md)")
    ap.add_argument("--dumps", action="append", default=[], help="another folder of scene dumps")
    ap.add_argument("--delete", action="store_true", help="delete the states of closed entries")
    a = ap.parse_args(argv)
    if a.bundle:
        return reach(a.bundle, a.exe, a.disc, a.out)
    if not a.repo:
        ap.error("--repo or --bundle is needed")
    repo = pathlib.Path(a.repo)
    if not (repo / "docs" / "USER_FEEDBACK.md").exists():
        print(f"no docs/USER_FEEDBACK.md in {repo}")
        return 2
    rows = survey(repo, a.dumps)
    gone = freed = 0
    for st, verdict, named in rows:
        size = state_size(st)
        act = ""
        if verdict == "closed" and a.delete:
            drop_state(st)
            gone, freed, act = gone + 1, freed + size, " deleted"
        print(f"{verdict:8} {','.join(named) or '-':12} {size / 1e6:6.2f} MB {st}{act}")
    closed = sum(1 for _, v, _ in rows if v == "closed")
    orphans = sum(1 for _, v, _ in rows if v == "unnamed")
    total = sum(state_size(st) or 0 for st, _, _ in rows if st.exists()) + freed
    print(f"{len(rows)} state(s), {total / 1e6:.2f} MB: {closed} for closed entries, {orphans} named by no entry (orphans: "
          f"name their dump in an entry, or delete them by hand)" + (f"; {gone} deleted ({freed / 1e6:.2f} MB)" if a.delete else
                                                                     "; run with --delete to remove the closed ones" if closed else ""))
    return 0


if __name__ == "__main__":
    sys.exit(main())
