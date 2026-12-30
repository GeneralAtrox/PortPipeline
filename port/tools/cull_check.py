"""The widescreen cull check, one command per game: is anything culled against the old 4:3 view in a wide frame?

  cull_check.py --qa GAME [--scene ID] [--exe PATH] [--out DIR] [--stop-at N] [--oracle auto|on|off] [--project DIR]

Runs the game's QA scene (tests/qa_scenes/GAME.json, the command line tools/qa_sweep.py builds for it, 16:9, headless,
fixed clock) with --wide-check, which records every perspective object each frame (objects.bin, docs/CULL_CHECK.md).
Then:
  - the one-run statistic (wide_cull_check.py scan): a hint, never the verdict on its own;
  - where the game or its console has a widened cull it can switch off (game.json wide_cull, the N64's G_CULLDL, the
    Saturn's SGL window), the two-run oracle: the same scene again with --wide-check-cull-off, and every object drawn
    in the wide run and missing in the 4:3 run, wholly in a side strip, is a cull. That count is the verdict;
  - the picture: up to three frames run again with --wide-check-shots, OFF beside ON, the missing objects boxed;
  - the verdict: OUT/cull_check.json (a stage result: stage, status, message, numbers, paths), the line GAPS.md gets
    (tools/AutoOnboard/onboard_cull.py) and, with --project, a copy at PROJECT/.work/onboard/cull_check.json, where
    AutoOnboard's gaps stage and the Game Monitor read stage results.
A wide_cull_search.py result in OUT (search.json) adds the functions that decide the culls to the line.
Once per game: the verdict carries a record (date, kit commit, scene or recording, aspect, the game.json wide_cull it ran
with). With --project, a record there for the same scene, recording and wide_cull is current, and the check is not run
again: its line is printed and its exit returned. --rerun runs it anyway.
Exit 0 clean, 1 culls found, 2 no verdict (no objects recorded, the run failed or too few events).

Nearest existing: tools/qa_sweep.py - builds and runs a game's QA scene but checks frames, sound and timing; it has no
second run with a switch flipped and no object data. Its Runner builds the command line here.
"""
import argparse
import json
import os
import shutil
import subprocess
import sys
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path[:0] = [str(HERE), str(ROOT)]
sys.path.append(str(ROOT / "tools"))
import own_stop  # noqa: E402
import wide_cull_check as W  # noqa: E402  the analysis: reads objects.bin only
import wide_cull_signals as S  # noqa: E402  the three-way verdict from a wide and a 4:3 run

ORACLE_MIN = 10  # objects missing in the strips before the oracle calls it a cull (the control run gave 0)


def runner(qa, scene_id, out, exe):
    from tools import qa_sweep
    game = json.loads((ROOT / "tests/qa_scenes" / f"{qa}.json").read_text(encoding="utf-8"))
    scenes = game["scenes"]
    scene = next(s for s in scenes if s["id"] == scene_id) if scene_id else \
        max((s for s in scenes if s.get("world")), key=lambda s: s["frame"], default=scenes[-1])
    paths = qa_sweep.resolve(game)
    if exe:
        paths["exe"] = Path(exe).resolve()
    (out / "temp").mkdir(parents=True, exist_ok=True)
    shutil.rmtree(out / "temp")
    return qa_sweep.Runner(game, scene, paths, out, 0), game, scene


# A console whose wide picture is an add-on, and the QA run turns add-ons off: the check turns that one back on. A
# game.json "wide_addon" names another (a game's own Hor+).
WIDE_ADDON = {"gamecube": "gc_widescreen", "xbox": "xbox_widescreen"}


def wide_addon(console, game_json):
    if game_json and Path(game_json).is_file():
        own = json.loads(Path(game_json).read_text(encoding="utf-8")).get("wide_addon")
        if own:
            return own
    return WIDE_ADDON.get(console)


def command(r, folder, stop, extra, save=None):
    cmd = r.command(folder, wide=True, save_dir=save)
    if getattr(r, "addon", None):
        cmd += ["--addon", f"{r.addon}=on"]
    if getattr(r, "replay", None):  # a recording instead of the scene's scripted input
        for flag in ("--input", "--pad"):
            while flag in cmd:
                i = cmd.index(flag)
                del cmd[i:i + 2]
        cmd += ["--replay", str(r.replay)]
    for flag in ("--dump-frames", "--shot-frames", "--dump-dir"):  # the QA's 12 frames: not wanted here
        while flag in cmd:
            i = cmd.index(flag)
            del cmd[i:i + 2]
    while "--shot" in cmd:
        i = cmd.index("--shot")
        del cmd[i:i + 2]
    if getattr(r, "addon", None) == "gc_widescreen" and "--aspect" in extra:  # at native size the display pass is idle: 2x keeps it (and the cull data) running
        cmd += ["--internal-res", "2"]
    if getattr(r, "addon", None) == "gc_widescreen":  # the GameCube's display pass (and its cull data) runs only with a shot asked for
        cmd += ["--shot-frames", "1"]
    if stop:
        i = cmd.index("--frames" if "--frames" in cmd else "--stop-at")
        cmd[i + 1] = str(stop)
    return cmd + ["--wide-check", "--wide-check-dir", str(folder), "--wide-check-crops", "0", *extra]


def run(r, folder, stop, extra, timeout):
    folder.mkdir(parents=True, exist_ok=True)
    tmp = folder / "tmp"
    tmp.mkdir(exist_ok=True)
    save = None
    if "seed_saves" in r.scene:  # the scene's save files, a writable copy: without them the game takes its no-save path
        from tools import qa_sweep
        save = folder / "saves"
        shutil.rmtree(save, ignore_errors=True)
        shutil.copytree(qa_sweep.scene_path(r.scene["seed_saves"]), save)
    cmd = command(r, folder, stop, extra, save)
    (folder / "command.json").write_text(json.dumps(cmd, indent=1), encoding="utf-8")
    env = dict(os.environ, TEMP=str(tmp), TMP=str(tmp), SDL_AUDIO_DRIVER="dummy", SDL_AUDIODRIVER="dummy",
               PORT_DATA_DIR=str(folder))
    t = time.time()
    with open(folder / "stdout.txt", "w") as log:
        p = subprocess.Popen(cmd, cwd=str(Path(cmd[0]).parent), env=env, stdout=log, stderr=subprocess.STDOUT)
        try:
            code = p.wait(timeout=timeout)
        except subprocess.TimeoutExpired:  # this run's own process tree, by its PID
            own_stop.tree(p.pid)
            code = "timeout"
    shutil.rmtree(tmp, ignore_errors=True)
    if save:
        shutil.rmtree(save, ignore_errors=True)
    have = (folder / "objects.bin").is_file()
    return dict(exit=code, seconds=round(time.time() - t), objects=have)


def has_oracle(console, game_json):
    """The game or its console can keep its 4:3 cull while the frame is wide: --wide-check-cull-off means something."""
    if console == "n64":
        return True  # the kit widens G_CULLDL for every N64 game (n64_gbi.c outside)
    if game_json and Path(game_json).is_file():
        return bool(json.loads(Path(game_json).read_text(encoding="utf-8")).get("wide_cull"))
    return False


def pick(miss, n=3, apart=300):
    area = {}
    for m in miss:
        b = m["box"]
        area[m["frame"]] = area.get(m["frame"], 0) + (b[2] - b[0]) * (b[3] - b[1])
    out = []
    for f in sorted(area, key=lambda f: -area[f]):
        if all(abs(f - g) > apart for g in out):
            out.append(f)
        if len(out) == n:
            break
    return sorted(out)


def picture(off, on, frames, miss, e, png):
    """OFF | ON per frame, the missing objects boxed in magenta, the 4:3 edges in yellow; the strip enlarged."""
    from PIL import Image, ImageDraw
    rows = []
    for f in frames:
        shots = [Image.open(d / f"shot_{f}.png").convert("RGB") if (d / f"shot_{f}.png").is_file() else None
                 for d in (off, on)]
        shots = [s for s in shots if s is not None]
        if not shots:
            continue
        w, h = shots[0].size
        m0, m1 = int(w * (1 - e) / 2), int(w * (1 + e) / 2)
        boxes = [m["box"] for m in miss if m["frame"] == f]
        for img in shots:
            d = ImageDraw.Draw(img)
            for x in (m0, m1):
                d.line([x, 0, x, h], fill=(255, 255, 0))
            for b in boxes:
                d.rectangle([(b[0] + 1) / 2 * w - 2, (1 - b[3]) / 2 * h - 2, (b[2] + 1) / 2 * w + 2,
                             (1 - b[1]) / 2 * h + 2], outline=(255, 0, 255), width=2)
        half = (w // 2, h // 2)
        row = Image.new("RGB", (half[0] * len(shots) + 6, half[1] + 18), "white")
        for k, img in enumerate(shots):
            row.paste(img.resize(half), (k * (half[0] + 6), 18))
        what = "4:3 cull kept (OFF) | widened (ON)" if len(shots) == 2 else "the run"
        ImageDraw.Draw(row).text((4, 2), f"frame {f}: {what}; magenta: objects drawn ON and missing OFF; yellow: 4:3 edge",
                                 fill=(0, 0, 0))
        rows.append(row)
    if not rows:
        return None
    out = Image.new("RGB", (max(r.width for r in rows), sum(r.height for r in rows)), "white")
    y = 0
    for r in rows:
        out.paste(r, (0, y))
        y += r.height
    out.save(png)
    return str(png)


def verdict(game, scan, orc, search, png, v=None):
    n = orc["missing_strip"] if orc else None
    if v and v["verdict"] != "not enough" and (orc is None or n < ORACLE_MIN):
        status = "fail" if v["verdict"] == "culls to 4:3" else "pass"
        how = (f"the 4:3 run's draws stop {v['cliff']}x sharply at {v['cliff_at']} of its view, and the wide run stops "
               f"{v['wide_drop']}x at {v['stops_at']} of the frame, inside its edge" if status == "fail" else
               f"no 4:3 cull edge inside the wide frame (cliff {v['cliff']}x)" if not v.get("wide_drop") else
               f"the wide run draws past the 4:3 cull edge (cliff {v['cliff']}x, wide {v['wide_drop']}x)") + \
              (f"; two-run oracle {n}" if orc else "")
    elif orc is not None:
        status = "fail" if n >= ORACLE_MIN else "pass"
        how = f"{n} object(s) missing in the side strips over {orc['frames_with_strip_miss']} frame(s) (two-run oracle)"
    elif scan["verdict"] == "too-few-events":
        status, how = "unknown", f"too few moving objects to judge ({scan['moving_strip'] + scan['moving_edge']} events)"
    else:
        status = "unknown"
        how = (f"no switchable cull, so no oracle; one-run statistic {scan['score']} (hint: "
               f"{'suspect' if scan['verdict'] == 'finding' else 'looks clean'})")
    word = {"fail": "MISSING OBJECTS", "pass": "CLEAN", "unknown": "NOT TESTABLE"}[status]
    top = ", ".join(c["fn"] for c in (search or {}).get("chosen", [])[:5])
    msg = f"Widescreen culling ({game}): {word}: {how}" + (f"; deciding functions: {top}" if top else "") + \
          (f"; picture {png}" if png else "")
    nums = {"wide culls": n if n is not None else "no oracle", "cull statistic": scan["score"],
            "cull cliff": v and v["cliff"], "cull wide drop": v and v.get("wide_drop"),
            "cull events": scan["moving_strip"] + scan["moving_edge"]}
    return dict(stage="cull_check", status=status, message=msg, numbers=nums, paths={"picture": png} if png else {},
                next=[] if status == "pass" else ["Add the deciding functions to game.json wide_cull (port/tools/"
                                                  "wide_cull_search.py names them), then one replay"])


def record_key(a, scene, game_json):
    """What makes a stored verdict current: the same scene or recording and the same wide_cull list."""
    cull = None
    if game_json and Path(game_json).is_file():
        cull = json.loads(Path(game_json).read_text(encoding="utf-8")).get("wide_cull")
    return {"qa": a.qa, "scene": scene["id"], "recording": a.replay, "stop_at": a.stop_at, "wide_cull": cull}


def kit_commit():
    try:
        return subprocess.run(["git", "rev-parse", "--short=12", "HEAD"], cwd=ROOT, capture_output=True, text=True,
                              timeout=30).stdout.strip() or None
    except (OSError, subprocess.SubprocessError):
        return None


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--qa", required=True, help="tests/qa_scenes/QA.json")
    p.add_argument("--scene", help="its scene id (default: the latest one in the game world)")
    p.add_argument("--exe", help="the build to run (default: the one qa_sweep resolves)")
    p.add_argument("--game-json", help="the game's game.json (its wide_cull says whether there is an oracle)")
    p.add_argument("--out", default=None)
    p.add_argument("--stop-at", type=int)
    p.add_argument("--replay", help="a recording (.ptrec) to play instead of the scene's input; give --stop-at too")
    p.add_argument("--oracle", choices=("auto", "on", "off"), default="auto")
    p.add_argument("--project", help="the game folder: the stage result is copied to its .work/onboard")
    p.add_argument("--timeout", type=int, default=840)
    p.add_argument("--extra", action="append", default=[], help="a port option added to the wide run only")
    p.add_argument("--rerun", action="store_true", help="run even when PROJECT holds a current record")
    p.add_argument("--keep", action="store_true", help="keep objects.bin (else deleted once the verdict is written)")
    a = p.parse_args()
    out = Path(a.out or ROOT / ".work" / "cull_check" / a.qa).resolve()
    r, game, scene = runner(a.qa, a.scene, out, a.exe)
    r.replay = a.replay
    r.addon = wide_addon(game["console"], a.game_json)
    key = record_key(a, scene, a.game_json)
    stored = Path(a.project) / ".work" / "onboard" / "cull_check.json" if a.project else None
    if stored and stored.is_file() and not a.rerun:
        old = json.loads(stored.read_text(encoding="utf-8"))
        if old.get("record", {}).get("key") == key:
            print(old["message"] + f" (recorded {old['record'].get('date')}, kit {old['record'].get('kit')}; --rerun to run again)")
            return {"pass": 0, "fail": 1}.get(old["status"], 2)
    oracle = a.oracle == "on" or (a.oracle == "auto" and has_oracle(game["console"], a.game_json))
    res = {"qa": a.qa, "scene": scene["id"], "console": game["console"], "on": run(r, out / "on", a.stop_at, a.extra, a.timeout)}
    if not res["on"]["objects"]:
        res["verdict"] = dict(stage="cull_check", status="unknown", numbers={}, paths={},
                              message=f"Widescreen culling ({game['title']}): no verdict: the run recorded no objects "
                                      f"(exit {res['on']['exit']}; is the console's --wide-check hook there?)")
    else:
        if oracle:
            res["off"] = run(r, out / "off", a.stop_at, ["--wide-check-cull-off"], a.timeout)
        res["narrow"] = run(r, out / "narrow", a.stop_at, ["--aspect", "4:3"], a.timeout)
        v = S.verdict(out / "on", out / "narrow") if res["narrow"]["objects"] else None
        res["three_way"] = v
        e = W.edge_of(out / "on")
        scan, _, scan_lines = W.scan(out / "on", e, game["title"])
        orc, miss, orc_lines = W.oracle(out / "off", out / "on", e, game["title"]) if oracle and res["off"]["objects"] \
            else (None, [], [])
        strip = [m for m in miss if m["where"] == "strip"]
        frames = pick(strip) if strip else []
        png = None
        if frames:  # the same scene again, the chosen frames written whole: the runs are deterministic
            for side, extra in (("off", ["--wide-check-cull-off"]), ("on", a.extra)):
                run(r, out / f"shots_{side}", a.stop_at, extra + ["--wide-check-shots", ",".join(map(str, frames))],
                    a.timeout)
            png = picture(out / "shots_off", out / "shots_on", frames, strip, e, out / "cull_check.png")
        search = json.loads((out / "search.json").read_text(encoding="utf-8")) if (out / "search.json").is_file() else None
        res.update(edge=e, scan=scan, oracle=orc, frames=frames, lines=(orc_lines or scan_lines)[:20])
        res["verdict"] = verdict(game["title"], scan, orc, search, png, v)
        if not a.keep:
            for d in ("on", "off", "narrow", "shots_on", "shots_off"):
                for f in ("objects.bin",):
                    (out / d / f).unlink(missing_ok=True)
    res["verdict"]["record"] = {"key": key, "date": time.strftime("%Y-%m-%d"), "kit": kit_commit(),
                                "aspect": "16:9", "oracle": res.get("oracle") and res["oracle"].get("missing_strip"),
                                "score": res.get("scan") and res["scan"].get("score"),
                                "functions": (json.loads((out / "search.json").read_text(encoding="utf-8")).get("chosen")
                                              if (out / "search.json").is_file() else None)}
    (out / "cull_check.json").write_text(json.dumps(res["verdict"], indent=1) + "\n", encoding="utf-8")
    (out / "cull_check_run.json").write_text(json.dumps(res, indent=1, default=str) + "\n", encoding="utf-8")
    if a.project:
        d = Path(a.project) / ".work" / "onboard"
        d.mkdir(parents=True, exist_ok=True)
        (d / "cull_check.json").write_text(json.dumps(res["verdict"], indent=1) + "\n", encoding="utf-8")
    print(res["verdict"]["message"])
    for ln in res.get("lines", [])[:5]:
        print(ln)
    return {"pass": 0, "fail": 1}.get(res["verdict"]["status"], 2)


if __name__ == "__main__":
    sys.exit(main())
