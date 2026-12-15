"""disk_hygiene.py: report, and on --apply delete, the rebuildable and expired files that fill the disc.

Sweeps: Xbox scratch partitions (hdd/partition3..5 and partition0.raw); the folders an onboarding move leaves behind
because they are rebuilt (onboard_move_ops.REBUILT), idle a day; runs under scratch_root older than 7 days or past
25 GiB; all but the newest requeued-* set-aside of a game; .ilk files; job registry logs older than 14 days or past
1 GiB. Nothing else is ever a candidate. A candidate is refused when it is inside, or holds, anything protected
(git worktrees, installed games' runtime files, saves, the sync and proof folders), holds a git checkout or a
junction, was just written, or is in use by a process. Reclaim counts a hard-linked file only when every one of its
links is being removed.

usage: py -3.12 tools/disk_hygiene.py [--dry-run | --apply] [--json]     (dry run is the default)

Nearest existing: core/build_prune.py and port/tools/build_gc.py - one prunes a workspace's judge builds, the other
one Dreamcast port's CMake folders; neither covers workspaces together, protected paths or hard links.
"""
import argparse
import collections
import json
import os
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
for sub in (ROOT, ROOT / "tools", ROOT / "tools/AutoOnboard", ROOT / "port/tools"):
    sys.path.insert(0, str(sub))
import scratch  # noqa: E402

GIB = 1 << 30
HOME = next((p for p in ROOT.parents if (p / "Integrations").is_dir() and (p / "Base").is_dir()), ROOT.parent)
KIT = HOME / "Tools/PortPipeline"
RUN_DAYS, RUN_CAP = 7, 25 * GIB
LOG_DAYS, LOG_CAP = 14, 1 * GIB
QUIET_H = {"hdd": 1, "rebuilt": 24, "runs": 1, "requeued": 72, "ilk": 1, "joblog": 1}
SYNC_DIRS = ("audio-stems", "saturn-mednafen-oracle", "saturn-100pct-all5", "saturn-audio-sweep",
             "saturn-df2-english", "md-sonic3-wide-right-fix")
KEPT_IN_WT = ("qa-baselines", "vcpkg_installed", "xdk_fp", "xdk_fp_x86", "qa-ares", "compiler_detect", "ff5")
SAVE_PARTS = {"userdata", "saves", "partition1"}


def norm(p):
    return os.path.normcase(os.path.abspath(str(p)))


def worktrees():
    """Every git worktree of the kit, the launcher and the external repositories."""
    found = []
    external = sorted((HOME / "External").iterdir()) if (HOME / "External").is_dir() else []
    for repo in [ROOT, KIT, HOME / "Base", *external]:
        if not (repo / ".git").exists():
            continue
        out = subprocess.run(["git", "-C", str(repo), "worktree", "list", "--porcelain"], capture_output=True,
                             text=True, timeout=60, check=True).stdout
        found += [line[9:] for line in out.splitlines() if line.startswith("worktree ")]
    return found


class Protected:
    """sealed: nothing in them or above them goes. kept: they and their parents stay, their insides are swept."""

    def __init__(self):
        import sync_installed_games as sync
        sealed, kept = [], worktrees()
        for game in sync.LIB.values():
            root, exe = game.get("root"), Path(game["exe"])
            sealed.append(exe)
            if root and norm(exe.parent) != norm(root):
                sealed.append(exe.parent)
            for key in ("source", "image", "gameDir", "shaderDir"):
                value = game.get(key)
                if value and root:
                    sealed.append(value if Path(value).is_absolute() else Path(root) / value)
        library = HOME / "Base/dist/Data/library.json"
        if library.is_file():
            for entry in json.loads(library.read_text(encoding="utf-8-sig")).values():
                exe = entry.get("installedExecutable") if isinstance(entry, dict) else None
                if exe:
                    sealed.append((HOME / "Base/dist" / exe).parent)
        join4 = KIT / ".work/join4"
        sealed += [HOME / "Saves", KIT / ".work/gm-save/wt", scratch.path("media_archive")]
        sealed += [join4 / name for name in SYNC_DIRS]
        for tree in (join4 / "wt", ROOT):
            sealed += [tree / ".work" / name for name in KEPT_IN_WT]
        self.sealed = {norm(p) for p in sealed}
        self.kept = {norm(p) for p in kept}
        # Every folder above a protected path holds it.
        self.holders = set()
        for p in self.sealed | self.kept:
            while os.path.dirname(p) != p:
                self.holders.add(p)
                p = os.path.dirname(p)

    def why(self, path):
        p = norm(path)
        if p in self.holders:
            return "is or holds a protected path"
        if SAVE_PARTS & set(p.lower().split(os.sep)):
            return "save data"
        while os.path.dirname(p) != p:
            if p in self.sealed:
                return "inside a protected path"
            p = os.path.dirname(p)
        return None


def is_link(entry):
    return entry.is_symlink() or entry.is_junction()


def scan_roots():
    wanted = [HOME / "Integrations", HOME / "Base", KIT / ".work", ROOT]
    wanted += [scratch.path(k) for k in ("scratch_root", "qa_out", "qa_builds", "temp_dir")]
    roots = []
    for p in sorted({norm(p) for p in wanted if p.is_dir()}, key=len):
        if not any(p.startswith(r + os.sep) for r in roots):
            roots.append(p)
    return roots


def find(roots, rebuilt_names):
    """[(category, path)] from one walk that follows no junction and does not enter a candidate."""
    found, games = [], norm(HOME / "Integrations") + os.sep
    stack = list(roots)
    while stack:
        folder = stack.pop()
        try:
            entries = list(os.scandir(folder))
        except OSError:
            continue
        parent = os.path.basename(folder).lower()
        for e in entries:
            name = e.name.lower()
            if is_link(e) or name == ".git":
                continue
            if e.is_dir():
                low = norm(e.path).lower().replace("\\", "/")
                if parent == "hdd" and name in ("partition3", "partition4", "partition5"):
                    found.append(("hdd", e.path))
                elif norm(e.path).startswith(games) and low.endswith(rebuilt_names):
                    found.append(("rebuilt", e.path))
                elif parent == ".work" and name.startswith("requeued-") and norm(e.path).startswith(games):
                    found.append(("requeued", e.path))
                else:
                    stack.append(e.path)
            elif parent == "hdd" and name == "partition0.raw":
                found.append(("hdd", e.path))
            elif name.endswith(".ilk"):
                found.append(("ilk", e.path))
    return found


def measure(path):
    """(newest write, [(inode key, size, links)], what stops it going) of a file or a tree."""
    newest, files, blocker = 0.0, [], None
    stack = [path]
    while stack:
        item = stack.pop()
        try:
            st = os.stat(item, follow_symlinks=False)
            newest = max(newest, st.st_mtime)
            if not os.path.isdir(item):
                files.append(((st.st_dev, st.st_ino), st.st_size, st.st_nlink))
                continue
            for e in os.scandir(item):
                if is_link(e):
                    blocker = "holds a junction or link"
                elif e.name == ".git":
                    blocker = "holds a git checkout"
                else:
                    stack.append(e.path)
        except OSError:
            blocker = "cannot be read"
    return newest, files, blocker


def run_folders():
    root = scratch.path("scratch_root")
    return [e.path for e in os.scandir(root) if e.is_dir() and not is_link(e)] if root.is_dir() else []


def job_logs():
    import jobreg
    folder = Path(jobreg.settings()[1])
    running = {p.stem for p in (folder / "running").glob("*")}
    return [str(p) for p in (folder / "logs").glob("*.log") if p.stem not in running]


def expired(items, days, cap, now):
    """Of [(newest, size, item)]: everything older than days, then the oldest while the rest exceeds cap."""
    left = sum(size for _, size, _ in items)
    out = []
    for newest, size, item in sorted(items, key=lambda entry: entry[0]):
        if now - newest > days * 86400 or left > cap:
            out.append(item)
            left -= size
    return out


def pid_alive(folder):
    import psutil
    try:
        pid = json.loads((Path(folder) / scratch.STAMP).read_text(encoding="utf-8"))["pid"]
    except (OSError, ValueError, KeyError, TypeError):
        return False
    return psutil.pid_exists(pid)


def guard_of(category, path):
    """The folder whose use by a process keeps a candidate."""
    p = Path(path)
    if category == "hdd":
        return p.parent.parent
    games = HOME / "Integrations"
    if category in ("rebuilt", "requeued") and games in p.parents:
        return games.joinpath(*p.relative_to(games).parts[:2])
    return p


def plan(now):
    """(candidates to remove, {reason: [paths]} skipped)."""
    import onboard_move_ops
    rebuilt = tuple("/" + r.lower() for r in onboard_move_ops.REBUILT)
    protected = Protected()
    found = find(scan_roots(), rebuilt)
    found += [("runs", p) for p in run_folders()] + [("joblog", p) for p in job_logs()]
    skipped, ready = collections.defaultdict(list), []
    for category, path in found:
        why = protected.why(path)
        if why:
            skipped[why].append(path)
            continue
        newest, files, blocker = measure(path)
        item = dict(category=category, path=path, newest=newest, files=files, size=sum(s for _, s, _ in files))
        if blocker:
            skipped[blocker].append(path)
        elif category not in ("runs", "joblog", "requeued") and now - newest < QUIET_H[category] * 3600:
            skipped["written recently"].append(path)
        else:
            ready.append(item)
    out = [c for c in ready if c["category"] in ("hdd", "rebuilt", "ilk")]
    for category, days, cap in (("runs", RUN_DAYS, RUN_CAP), ("joblog", LOG_DAYS, LOG_CAP)):
        group = [(c["newest"], c["size"], c) for c in ready if c["category"] == category]
        gone = [c for c in expired(group, days, cap, now)
                if now - c["newest"] >= QUIET_H[category] * 3600 and not (category == "runs" and pid_alive(c["path"]))]
        out += gone
    set_asides = collections.defaultdict(list)
    for c in ready:
        if c["category"] == "requeued":
            set_asides[os.path.dirname(c["path"])].append(c)
    for group in set_asides.values():
        group.sort(key=lambda c: os.path.basename(c["path"]), reverse=True)      # names carry their time
        out += [c for c in group[1:] if now - c["newest"] >= QUIET_H["requeued"] * 3600]
    # A candidate inside another candidate goes with it.
    paths = {norm(c["path"]) for c in out}
    out = [c for c in out if not any(norm(parent) in paths for parent in Path(c["path"]).parents)]
    return in_use(out, skipped), skipped


def in_use(candidates, skipped):
    import build_gc
    import psutil
    guards = {guard_of(c["category"], c["path"]) for c in candidates if c["category"] != "joblog"}
    busy = build_gc.users(psutil, list(guards))
    free = []
    for c in candidates:
        why = busy.get(guard_of(c["category"], c["path"])) if c["category"] != "joblog" else None
        if why:
            skipped[f"in use by {why}"].append(c["path"])
        else:
            free.append(c)
    return free


def account(candidates):
    """Per category: count, logical bytes, and the bytes really freed once hard links are allowed for."""
    links = collections.Counter(key for c in candidates for key, _, _ in c["files"])
    totals = collections.defaultdict(lambda: dict(count=0, files=0, logical=0, freed=0))
    counted = set()
    for c in candidates:
        row = totals[c["category"]]
        row["count"] += 1
        row["files"] += len(c["files"])
        row["logical"] += c["size"]
        for key, size, nlink in c["files"]:
            if key not in counted and links[key] >= nlink:
                counted.add(key)
                row["freed"] += size
    return dict(totals)


def apply(candidates):
    import build_gc
    removed, refused = 0, []
    for c in candidates:
        p = Path(c["path"])
        try:
            if build_gc.remove(p):
                removed += 1
            else:
                refused.append(c["path"])
        except OSError:
            refused.append(c["path"])
    return removed, refused


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    mode = ap.add_mutually_exclusive_group()
    mode.add_argument("--dry-run", action="store_true", help="report only (the default)")
    mode.add_argument("--apply", action="store_true", help="delete what the report lists")
    ap.add_argument("--json", action="store_true")
    args = ap.parse_args(argv)
    start = time.time()
    candidates, skipped = plan(start)
    totals = account(candidates)
    biggest = sorted(candidates, key=lambda c: -c["size"])[:8]
    report = dict(mode="apply" if args.apply else "dry-run", categories=totals,
                  freed=sum(r["freed"] for r in totals.values()),
                  skipped={why: dict(count=len(v), examples=v[:3]) for why, v in skipped.items()},
                  biggest=[dict(category=c["category"], bytes=c["size"], path=c["path"]) for c in biggest])
    if args.apply:
        report["removed"], report["refused"] = apply(candidates)
    report["seconds"] = round(time.time() - start)
    if args.json:
        print(json.dumps(report, indent=1))
        return 0
    print(f"disk_hygiene {report['mode']}: {report['freed'] / GIB:.2f} GiB to free in {len(candidates)} items "
          f"({report['seconds']} s)")
    for name, r in sorted(totals.items(), key=lambda kv: -kv[1]["freed"]):
        print(f"  {name:9} {r['count']:6} items {r['files']:8} files {r['freed'] / GIB:8.2f} GiB freed "
              f"({r['logical'] / GIB:.2f} GiB logical)")
    for why, v in sorted(skipped.items()):
        print(f"  kept, {why}: {len(v)}, e.g. {v[0]}")
    for c in biggest:
        print(f"  big: {c['size'] / GIB:6.2f} GiB {c['category']:8} {c['path']}")
    if args.apply:
        print(f"  removed {report['removed']}, refused {len(report['refused'])}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
