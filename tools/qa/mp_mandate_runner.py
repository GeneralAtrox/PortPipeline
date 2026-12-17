"""Run 2-4 isolated local peers per manifest title and collect multiplayer evidence.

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
    from . import mp_mandate_x360 as x360
else:
    import mp_mandate_checks as checks
    import mp_mandate_drivers as drivers
    import mp_mandate_x360 as x360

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
        notes = [rules["camera"], "Mode B session" if game == "toohuman" else "100% hashes"]
        if game in wired:
            notes.append(f"up to {wired[game].route.max_seats} seats")
        if title.get("custom_lobby_flow"):
            notes.append("custom lobby")
        if title.get("join_at_will"):
            notes.append("join at will")
        if checks.save_rules(title):
            notes.append("save rules")
        if title.get("multiplayer_adventure"):
            notes.append("Adventure")
        if game == "lodoss" and game not in wired:
            notes.append("native CLI lacks unattended capture and checkpoint logs")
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
    paths = [run / f"seat{i}.png" for i in range(len(seats))]
    for seat, target in zip(seats, paths):
        shutil.copyfile(driver.frame(seat), target)
    result = checks.visual(mode, paths, driver.size)
    if driver.game == "toohuman":
        result["hud"] = x360.hud(paths)
    return result


def verify_solo(driver, seats, folder, gates):
    checks.require(gates["lockstep"]["status"] == "PASS", "multiplayer lockstep failed")
    sync = gates.get("campaign", gates.get("championship", gates["lockstep"]))
    checks.require(sync["status"] == "PASS", "save synchronization room failed")
    guest = seats[sync["slots"].index(1)]
    save = gates["save"]
    checks.require(save["status"] == "PASS", "no synced co-op save from this run")
    checks.require(len(set(save["sha256"])) == 1, "co-op save contents differ across peers")
    code = drivers.offline_load(driver, guest, folder)
    return dict(checks.solo_load(driver, folder, code),
                source=(guest / "saves").relative_to(folder.parent).as_posix())


def run_game(game, title, driver, why, out, count=2, verify_solo_load=False, check_perf=False):
    start = time.monotonic()
    folder = out / game
    folder.mkdir(exist_ok=True)
    # Never let a previous invocation's logs or frames satisfy a new gate.
    run = Path(tempfile.mkdtemp(prefix="run-", dir=folder))
    result = dict(game=game, mode=title["mode"], status="FAIL", title_rules=title,
                  seats=count, evidence=run.relative_to(out).as_posix(), gates={})
    gates = result["gates"]
    if driver is None:
        result.update(status="NOT_WIRED", reason=why)
    else:
        if check_perf:
            driver = drivers.timed_route(driver)
        result.update(console=driver.route.console, executable=str(driver.exe),
                      ticks=driver.route.stop - driver.route.boot, frame=driver.route.shot)
        seats = [run / f"seat{i}" for i in range(count)]
        try:
            for seat in seats:
                seat.mkdir()
            codes = drivers.play(driver, seats, check_perf)
            result["exit_codes"] = codes
            logs = [(s / "run.log").read_text(errors="replace") if (s / "run.log").exists() else ""
                    for s in seats]
            mode_b = driver.route.console == "Xbox360"
            if mode_b:
                gates["session"] = evaluate(checks.mode_b, driver, logs, codes, seats)
                gates["guest_skip"] = evaluate(checks.valkyrie, logs)
            else:
                gates["lockstep"] = evaluate(checks.lockstep, driver, logs, codes, seats)
            gates["visual"] = evaluate(capture, driver, title["mode"], seats, run)
            if check_perf:
                gates["perf"] = evaluate(checks.performance, logs, seats, x360.metrics if mode_b else checks.perf_metrics)
            if mode_b and gates["session"]["status"] == "PASS":
                repeat = [run / "host-start" / s.name for s in seats]
                for seat in repeat:
                    seat.mkdir(parents=True)
                codes = drivers.play(driver, repeat, check_perf, start_at=x360.start_press(logs[0]))
                result["host_start_exit_codes"] = codes
                logs = [(s / "run.log").read_text(errors="replace") for s in repeat]
                gates["start_session"] = evaluate(checks.mode_b, driver, logs, codes, repeat)
                gates["host_skip"] = evaluate(checks.valkyrie, logs, "host", "START")
                gates["start_visual"] = evaluate(capture, driver, title["mode"], repeat, run / "host-start")
                if check_perf:
                    gates["start_perf"] = evaluate(checks.performance, logs, repeat, x360.metrics)
            if verify_solo_load and game == "speeddevils" and gates["lockstep"]["status"] == "PASS":
                driver = drivers.championship(driver)
                seats = [run / "championship" / s.name for s in seats]
                for seat in seats:
                    seat.mkdir(parents=True)
                codes = drivers.play(driver, seats, pads=drivers.championship_inputs())
                logs = [(s / "run.log").read_text(errors="replace") for s in seats]
                gates["championship"] = evaluate(checks.lockstep, driver, logs, codes, seats)
            if verify_solo_load and game == "toycommander" and gates["lockstep"]["status"] == "PASS":
                driver = drivers.toy_campaign(driver)
                seats = [run / "campaign" / s.name for s in seats]
                for seat in seats:
                    seat.mkdir(parents=True)
                codes = drivers.play(driver, seats)
                logs = [(s / "run.log").read_text(errors="replace") for s in seats]
                gates["campaign"] = evaluate(checks.toy_campaign, driver, logs, codes, seats)
            gates["save"] = evaluate(checks.save_gate, title, drivers.save_exports(driver, seats))
            if verify_solo_load:
                if checks.coop_save(title):
                    gates["solo"] = evaluate(verify_solo, driver, seats, run / "solo", gates)
                else:
                    gates["solo"] = dict(status="N/A", reason="no shared co-op save rule")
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
    if row.get("console") == "Xbox360":
        return x360.proof(row, folder)
    count = row["seats"]
    height = 358 if count == 2 else 716
    image = Image.new("RGB", (1104, height), "#101721")
    draw = ImageDraw.Draw(image)
    normal = ImageFont.load_default(size=16)
    title = ImageFont.load_default(size=22)
    light = "#e9f1fc"
    muted = "#a8bdd5"
    slots = row["gates"].get("lockstep", {}).get("slots", range(count))
    for i, slot in enumerate(slots):
        x, y = 12 + 414 * (slot % 2), 358 * (slot // 2)
        draw.text((x, y + 14), f"SEAT {slot}   /   {'HOST' if i == 0 else 'GUEST'}", font=normal, fill=muted)
        try:
            with Image.open(folder / f"seat{i}.png") as frame:
                tile = ImageOps.pad(frame.convert("RGB"), (402, 302), color="#080d14")
                image.paste(tile, (x, y + 44))
        except (OSError, ValueError):
            draw.text((x + 100, y + 178), "Capture unavailable", font=normal, fill=muted)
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
             f"Save  {gates.get('save', {}).get('status', '-')}    Solo  {gates.get('solo', {}).get('status', '-')}",
             f"Frame  {row.get('frame', '-')}    Perf  {gates.get('perf', {}).get('status', '-')}"]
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
           "| Title | Seats | Exits | Result | Hashes | Final hash | Parity | Desyncs / resyncs | RGB delta | Save | Solo | Perf | Evidence |",
           "|---|---:|---|---|---:|---|---:|---|---:|---|---|---|---|"]
    tiles = [proof(row, out) for row in rows]
    sheet = Image.new("RGB", (1104, sum(tile.height + 4 for tile in tiles) - 4), "#364456")
    notes, y = [], 0
    timing = ["## Presentation and audio by seat", "",
              "| Title | FPS | Gaps | Underruns | Max interval (ms) |", "|---|---|---|---|---|"]
    for row, tile in zip(rows, tiles):
        sheet.paste(tile, (0, y))
        y += tile.height + 4
        game, path = row["game"], row["evidence"]
        gates = row["gates"]
        if row.get("console") == "Xbox360":
            notes.extend(x360.report(row))
        lock = gates.get("lockstep", {})
        count = lock.get("hashes", "-")
        parity = f"{lock['parity_pct']}%" if "parity_pct" in lock else "-"
        exits = ", ".join(map(str, row.get("exit_codes", []))) or "-"
        faults = f"{lock.get('desyncs', '-')} / {lock.get('resyncs', '-')}"
        delta = gates.get("visual", {}).get("mean_delta", "-")
        save = gates.get("save", {})
        solo = gates.get("solo", {}).get("status", "—")
        perf = gates.get("perf", {}).get("status", "—")
        doc.append(f"| {game} | {row['seats']} | {exits} | {row['status']} | {count} | "
                   f"`{lock.get('final_hash', '-')}` | {parity} | {faults} | "
                   f"{delta} | {save.get('status', '-')} | {solo} | {perf} | [proof]({path}/proof.png) · [logs]({path}/) |")
        if "championship" in gates and gates["championship"]["status"] == "PASS":
            notes.append(f"- **{game}** confirmed {gates['championship']['hashes']} matching checkpoints "
                         f"in the [Championship save run]({path}/championship/).")
        if gates.get("campaign", {}).get("status") == "PASS":
            notes.append(f"- **{game}** confirmed {gates['campaign']['hashes']} matching checkpoints "
                         f"in the [two-player campaign]({path}/campaign/).")
        if solo == "PASS":
            notes.append(f"- **{game}** reopened Seat 1's shared save [offline]({path}/solo/run.log) "
                         "with zero peers, no reported faults or corruption and exit code 0.")
        metrics = gates.get("perf", {}).get("seats", [])
        if metrics:
            values = [" / ".join(str(m[key]) if m else "—" for m in metrics)
                      for key in ("fps", "audio_gaps", "audio_underruns", "max_gameplay_freeze_ms")]
            timing.append(f"| {game} | " + " | ".join(values) + " |")
        reason = row.get("reason") or (save.get("reason") if checks.save_rules(row["title_rules"]) else None)
        if row.get("console") == "Xbox360" and reason:
            failed = [name for name, gate in gates.items() if gate["status"] == "FAIL"]
            if failed:
                reason = "Failed checks include " + ", ".join(failed) + f". See [details]({path}/result.json)."
        if reason:
            notes.append(f"- **{game}** — {reason}")
    sheet.save(out / "collage.png")
    if len(timing) > 4:
        doc.extend(["", *timing])
    doc.extend(["", *notes, "", "![Multiplayer evidence](collage.png)", "",
                "Dreamcast compares every 60-tick hash. Original Xbox and Saturn require full periodic check counts "
                "and a matching final state. Saturn also compares the RAM dumps.",
                "", f"Own-screen frames require a mean RGB difference above {checks.MIN_DELTA} across the "
                "frame and its center. Shared frames must match exactly. Camera checks are visual heuristics.",
                "", "A dash means the optional gate was not requested. Performance uses real time and a dummy "
                "audio device where supported. The target is 60 ± 0.2 FPS with zero gaps or underruns and "
                "no frame interval above 250 ms.",
                "", "Loopback covers lobby navigation only where noted. Campaign progression semantics "
                "and difficulty scaling need separate coverage. See "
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
    parser.add_argument("--seats", type=int, choices=(2, 3, 4), default=2)
    parser.add_argument("--verify-solo-load", action="store_true", help="reopen the guest's synced co-op save offline")
    parser.add_argument("--check-perf", action="store_true", help="use real time and require FPS, audio and freeze data")
    args = parser.parse_args()
    data = read_manifest()
    titles = data["titles"]
    selected = list(dict.fromkeys(g.strip() for g in args.game.split(","))) if args.game is not None else None
    wired, reasons = discover(selected if selected is not None else titles)
    if args.list:
        list_games(data, wired, reasons)
        return 0
    games = list(wired) if args.all_wired else selected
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
        row = run_game(game, titles[game], wired.get(game), reasons.get(game), out,
                       args.seats, args.verify_solo_load, args.check_perf)
        rows.append(row)
        count = row["gates"].get("lockstep", {}).get("hashes", 0)
        sync = "XSession / np_chan" if row.get("console") == "Xbox360" else f"{count} hashes"
        print(f"{game} {row['status']}  {sync}  {row.get('reason', '')}", flush=True)
    ok = report(rows, data, out)
    print(out / "REPORT.md")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
