"""Run two isolated local peers per manifest title and collect paired evidence.

Nearest existing: tools/qa_sweep.py - lacks per-title multiplayer routes and
manifest-specific shared versus independent camera checks.

Set PHANGRADE_INTEGRATIONS or PHANGRADE_WORK for nonstandard workspace paths.
Override one build with PHANGRADE_MP_<ID>_EXE (uppercase ID).
Requires Python 3.12, Pillow and NumPy. Run the live jobs through tools/jobreg.py.
"""
import argparse
from datetime import datetime
import json
from pathlib import Path
import shutil
import sys
import tempfile
import time

from PIL import Image, ImageDraw, ImageFont, ImageOps

if __package__:
    from . import mp_mandate_checks as checks, mp_mandate_drivers as drivers
else:
    import mp_mandate_checks as checks
    import mp_mandate_drivers as drivers

MANIFEST = Path(__file__).with_name("mp_mandate_manifest.json")


def read_manifest():
    data = json.loads(MANIFEST.read_text(encoding="utf-8"))
    if data["schema"] != "phangrade.mp_mandate/1" or not data["titles"]:
        raise ValueError("unsupported or empty mandate")
    for title in data["titles"].values():
        mode = title["mode"]
        rules = data["modes"][mode]["requires"]
        camera = {"own_screen": "per_seat_fullscreen", "couch_coop": "shared_fixed"}[mode]
        if rules["camera"] != camera or rules["lockstep_hash_parity_pct"] != 100:
            raise ValueError(f"unsupported camera or lockstep requirement in {mode}")
    return data


def discover(titles):
    wired, reasons = {}, {}
    for game in titles:
        if game not in drivers.ROUTES:
            reasons[game] = "no loopback route"
            continue
        try:
            wired[game] = drivers.resolve(game)
        except (OSError, KeyError, ValueError) as exc:
            reasons[game] = str(exc)
    return wired, reasons


def list_games(data, wired, reasons):
    print(f"{'Title':18} {'Mode':11} {'Verified':9} {'Driver':10} Key rules")
    for game, title in data["titles"].items():
        mode = title["mode"]
        rules = data["modes"][mode]["requires"]
        notes = [rules["camera"], "100% hashes"]
        if title.get("custom_lobby_flow"):
            notes.append("custom lobby")
        if title.get("join_at_will"):
            notes.append("join at will")
        if checks.save_rules(title):
            notes.append("save rules")
        if title.get("multiplayer_adventure"):
            notes.append("Adventure")
        if game in reasons and game in drivers.ROUTES:
            notes.append("missing " + reasons[game])
        verified = {True: "yes", False: "no", None: "-"}[title.get("verified")]
        status = "WIRED" if game in wired else "NOT_WIRED"
        print(f"{game:18} {mode:11} {verified:9} {status:10} {', '.join(notes)}")
    print(f"{len(wired)}/{len(data['titles'])} wired. Verified is the manifest flag (- = unspecified).")
    print("Co-op saves:", json.dumps(data["coop_save_policy"]))


def evaluate(function, *args):
    try:
        return {"status": "PASS", **function(*args)}
    except (ValueError, OSError, RuntimeError, StopIteration) as exc:
        return {"status": "FAIL", "reason": str(exc) or type(exc).__name__}


def capture(driver, mode, seats, run):
    paths = [run / f"seat{i}.png" for i in range(2)]
    for seat, target in zip(seats, paths):
        shutil.copyfile(driver.frame(seat), target)
    return checks.visual(mode, paths, driver.size)


def run_game(game, title, driver, why, out):
    start = time.monotonic()
    folder = out / game
    folder.mkdir(exist_ok=True)
    # Never let a previous invocation's logs or frames satisfy a new gate.
    run = Path(tempfile.mkdtemp(prefix="run-", dir=folder))
    result = dict(game=game, mode=title["mode"], status="FAIL", title_rules=title,
                  evidence=run.relative_to(out).as_posix(), gates={})
    gates = result["gates"]
    if driver is None:
        result.update(status="NOT_WIRED", reason=why)
    else:
        result.update(console=driver.route.console, executable=str(driver.exe),
                      ticks=driver.route.stop, frame=driver.route.shot)
        seats = [run / f"seat{i}" for i in range(2)]
        try:
            for seat in seats:
                seat.mkdir()
            codes = drivers.play(driver, seats)
            result["exit_codes"] = codes
            logs = [(s / "run.log").read_text(errors="replace") if (s / "run.log").exists() else ""
                    for s in seats]
            gates["lockstep"] = evaluate(checks.lockstep, driver, logs, codes, seats)
            gates["visual"] = evaluate(capture, driver, title["mode"], seats, run)
            gates["save"] = evaluate(checks.save_gate, title, drivers.save_exports(driver, seats))
            failures = [f"{k} - {g['reason']}" for k, g in gates.items() if g["status"] == "FAIL"]
            if failures:
                result["reason"] = " / ".join(failures)
            else:
                result["status"] = "PASS"
        except Exception as exc:
            # A broken adapter must fail its own row and leave later games runnable.
            result["reason"] = f"{type(exc).__name__} - {exc}"
    result["seconds"] = round(time.monotonic() - start, 2)
    (run / "result.json").write_text(json.dumps(result, indent=2), encoding="utf-8")
    return result


def proof(row, out):
    folder = out / row["evidence"]
    image = Image.new("RGB", (1104, 358), "#101721")
    draw = ImageDraw.Draw(image)
    normal = ImageFont.load_default(size=16)
    title = ImageFont.load_default(size=22)
    light = "#e9f1fc"
    muted = "#a8bdd5"
    for i, x in enumerate((12, 426)):
        draw.text((x, 14), f"SEAT {i}   /   {'HOST' if i == 0 else 'GUEST'}", font=normal, fill=muted)
        try:
            with Image.open(folder / f"seat{i}.png") as frame:
                tile = ImageOps.pad(frame.convert("RGB"), (402, 302), color="#080d14")
                image.paste(tile, (x, 44))
        except (OSError, ValueError):
            draw.text((x + 100, 178), "Capture unavailable", font=normal, fill=muted)
    status = row["status"]
    color = "#67e3b1" if status == "PASS" else "#ff998c"
    draw.rounded_rectangle((850, 44, 1088, 94), 8, fill=color)
    draw.text((969, 69), status, fill="#101721", font=title, anchor="mm")
    draw.text((852, 116), row["game"], font=title, fill=light)
    gates = row["gates"]
    lock = gates.get("lockstep", {})
    visual = gates.get("visual", {})
    delta = visual.get("mean_delta")
    lines = [row.get("console", "No driver"), row["mode"].replace("_", " "),
             f"{lock.get('hashes', 0)} matched hashes",
             f"RGB delta  {delta:.2f}" if delta is not None else "Visual gate incomplete",
             f"Save gate  {gates.get('save', {}).get('status', '-')}", f"Frame  {row.get('frame', '-')}"]
    for i, text in enumerate(lines):
        draw.text((852, 154 + i * 30), text, font=normal, fill=muted)
    image.save(folder / "proof.png")
    image.save(folder.parent / "proof.png")
    return image


def report(rows, data, out):
    ok = bool(rows) and all(r["status"] == "PASS" for r in rows)
    summary = dict(passed=ok, manifest=data["schema"], coop_save_policy=data["coop_save_policy"],
                   modes=data["modes"], games=rows)
    (out / "summary.json").write_text(json.dumps(summary, indent=2), encoding="utf-8")
    doc = ["# Local multiplayer mandate", "", "Overall **" + ("PASS" if ok else "FAIL") + "**", "",
           "| Title | Mode | Result | Hashes | RGB delta | Save | Evidence |",
           "|---|---|---|---:|---:|---|---|"]
    sheet = Image.new("RGB", (1104, 362 * len(rows) - 4), "#364456")
    notes = []
    for i, row in enumerate(rows):
        sheet.paste(proof(row, out), (0, i * 362))
        game, path = row["game"], row["evidence"]
        gates = row["gates"]
        count = gates.get("lockstep", {}).get("hashes", "-")
        delta = gates.get("visual", {}).get("mean_delta", "-")
        save = gates.get("save", {})
        doc.append(f"| {game} | {row['mode']} | {row['status']} | {count} | {delta} | "
                   f"{save.get('status', '-')} | [proof]({path}/proof.png) · [logs]({path}/) |")
        reason = row.get("reason") or save.get("reason")
        if reason:
            notes.append(f"- **{game}** — {reason}")
    sheet.save(out / "collage.png")
    doc.extend(["", *notes, "", "![Two-seat evidence](collage.png)", "",
                "Dreamcast compares every 60-tick hash. Xbox and Saturn require full periodic check counts "
                "and a matching final state. Saturn also compares the RAM dumps.",
                "", f"Own-screen frames require a mean RGB difference above {checks.MIN_DELTA} across the "
                "frame and its center. Shared frames must match exactly. Camera checks are visual heuristics.",
                "", "A pass covers this gameplay route and applicable file writes. Lobby navigation, progression "
                "semantics and reopening saves in single-player need separate coverage. See "
                "[summary.json](summary.json) for the manifest rules, save policy and gate details."])
    (out / "REPORT.md").write_text("\n".join(doc) + "\n", encoding="utf-8")
    return ok


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--list", action="store_true")
    mode.add_argument("--game", metavar="ID[,ID...]")
    mode.add_argument("--all-wired", action="store_true")
    parser.add_argument("--out", type=Path)
    args = parser.parse_args()
    data = read_manifest()
    titles = data["titles"]
    wired, reasons = discover(titles)
    if args.list:
        list_games(data, wired, reasons)
        return 0
    games = list(wired) if args.all_wired else list(dict.fromkeys(g.strip() for g in args.game.split(",")))
    if not games:
        parser.error("no wired titles found")
    for game in games:
        if game not in titles:
            parser.error(f"unknown title {game!r}, see --list")
    out = (args.out or drivers.ROOT / ".work/qa/mp-mandate" / datetime.now().strftime("%Y%m%d-%H%M%S")).resolve()
    out.mkdir(parents=True, exist_ok=True)
    rows = []
    for game in games:
        print(f"Running {game} on loopback", flush=True)
        row = run_game(game, titles[game], wired.get(game), reasons.get(game), out)
        rows.append(row)
        count = row["gates"].get("lockstep", {}).get("hashes", 0)
        print(f"{game} {row['status']}  {count} hashes  {row.get('reason', '')}", flush=True)
    ok = report(rows, data, out)
    print(out / "REPORT.md")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
