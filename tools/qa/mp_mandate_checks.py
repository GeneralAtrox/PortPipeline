"""Reject incomplete peer evidence and evaluate the manifest's two camera modes.

Nearest existing: log_and_audio_gate.py - checks one run without paired state,
camera or save evidence.
"""
import csv
import hashlib
import json
from itertools import combinations
import re

import numpy as np
from PIL import Image

# RGB levels (0..255). Require a change in the playfield too, not just HUD text.
MIN_DELTA = 8.0
MIN_CONTRAST = 6.0
BAD_EVENT = re.compile(
    r"\b(?:resync tick|planted RAM difference|went out of step|no host function|snapshot provider failed|"
    r"fatal error|access violation|unhandled exception|segmentation fault|hash mismatch|barrier failed)\b"
    r"|\b(?:resyncs?|desyncs?|faults?|crashes)\s*[=: ]\s*[1-9]\d*\b"
    r"|\b[1-9]\d* (?:faults?|crash(?:es)?|desyncs?|resyncs?)\b(?![ =:]\s*\d)"
    r"|(?:^|\]\s*|:\s*)(?:FAULT|CRASH|DESYNC)\b(?!\s*[=: ]\s*0\b)"
    r"|\b(?:a planted desync|detected desync|desync at|process crashed)\b", re.I | re.M)


def require(condition, reason):
    if not condition:
        raise ValueError(reason)


def dc_hashes(log, seat, stop, count=2, grace=0):
    hashes = re.findall(r"dc net: tick (\d+) hash ([0-9a-f]{16})\b", log)
    expected = list(range(60, stop + 1, 60))
    require([int(t) for t, _ in hashes] == expected, f"seat {seat} missing or duplicate checkpoint")
    require(all(int(h, 16) for _, h in hashes), f"seat {seat} zero hash")
    end = stop + grace
    require(any(f"EXIT: --stop-at reached after {n} vertical blanks" in log for n in (end, end + 1)),
            f"seat {seat} stopped early")
    peers = 1 if seat else count - 1
    mask = (1 << count) - 1
    stats = re.findall(r"dc net: seat (\d+) tick (\d+) peers (\d+) mask ([0-9a-f]+) matched (\d+) "
                       r"rollbacks \d+ resyncs 0\b", log)
    # The host may finish during a two-seat guest's final grace period.
    # Require the live pair at the last hash, all acknowledgements, and the
    # transport's clean close after that tick before accepting zero live peers.
    closed = (count == 2 and seat == 1 and grace and len(stats) >= 2
              and stats[-2][:4] == ("2", str(stop), "1", "3")
              and "network: link 0 up -> closed" in log.rpartition(f"dc net: tick {stop} hash ")[2])
    endings = [(str(seat+1), str(t), str(p), f"{mask:x}", str(len(hashes)*peers))
               for t in (end, end+1) for p in ([peers, 0] if closed else [peers])]
    require(stats and stats[-1] in endings, f"seat {seat} incomplete peer checks")
    for tick, actual, expected_hash in re.findall(
            r"restored before tick (\d+) hash (\w+) expected (\w+)", log):
        require(tick == "1" and actual == expected_hash, f"seat {seat} checkpoint repair at {tick}")
    return hashes


def summary_hash(log, seat, console, stop, count=2, boot=0):
    peers = 1 if seat else count - 1
    mask = (1 << count) - 1
    if console == "Saturn":
        require(f"{count} seats, player {seat+1}, first tick 1," in log, f"seat {seat} incorrect slot")
        require(re.search(r"\b0 fault\(s\)", log), f"seat {seat} missing clean fault summary")
        if boot and seat:
            require(f"restored host checkpoint {boot} + 0 blanks" in log, "wrong boot checkpoint")
        pattern = (rf"final tick {stop - boot} vb {stop} mask {mask:x} RAM ([0-9a-f]{{16}}) peers {peers} "
                   rf"rollbacks \d+ resyncs 0 checks {(stop-boot)*peers} end 0\b")
    elif console == "Xbox":
        require("EXIT: Xbox network run complete" in log, f"seat {seat} did not finish")
        pattern = (rf"xbox online: seat={seat} ticks={stop} hash=([0-9a-f]{{16}}) "
                   rf"checks={stop//60*peers} resyncs=0 jitter=\d+ barrier=1\b")
    else:
        raise ValueError(f"unsupported console {console}")
    result = re.findall(pattern, log)
    require(len(result) == 1 and int(result[0], 16), f"seat {seat} incomplete checks or failed barrier")
    return result[0]


def peer_logs(driver, logs, codes, seats):
    count = len(seats)
    require(count in (2, 3, 4) and len(logs) == count, "missing or unsupported seat logs")
    require(codes == [0] * count, f"seat exit codes {codes}")
    for seat, log in enumerate(logs):
        console_log = seats[seat] / "stdout.log"
        event = BAD_EVENT.search(log)
        if not event and console_log.is_file():
            event = BAD_EVENT.search(console_log.read_text(errors="replace"))
        if event:
            raise ValueError(f"seat {seat} reported {event[0].strip()}")
        if driver.game == "deathrow":
            require(f"deathrow: fullscreen local view seat={seat}" in log, f"seat {seat} missing local view")
        if driver.game == "mechassault":
            require("Campaign co-op: Mission01.wdf P1=" in log, f"seat {seat} missed co-op mission")


def mode_b(driver, logs, codes, seats):
    """Retail XSession replicates over np_chan. There is no lockstep hash."""
    peer_logs(driver, logs, codes, seats)
    require(len(logs) == 2, "expected two XSession peers")
    sessions, stats = [], []
    for i, log in enumerate(logs):
        role = ("listening", "connecting")[i]
        creates = re.findall(r"XSession: create ([0-9a-f]{16}) flags (\w+)", log)
        require(len(creates) == 1 and creates[0][1] == ("0000002f", "0000002e")[i]
                and int(creates[0][0], 16), f"seat {i} missing or replaced XSession")
        sessions.append(creates[0][0])
        require("TH: Online navigation installed" in log and "event MultiplayerSoundStart" in log
                and "event MultiplayerSoundStop" in log, f"seat {i} missed Online")
        require(f"link 0 {role} -> up" in log and "link 0 up -> closed" in log
                and "not acknowledged" not in log, f"seat {i} link or reliable drain failed")
        require("loading start (world01.zzz.gz)" in log, f"seat {i} missed Hall of Heroes")
        stop = driver.route.stop if i == 0 else 7600
        require(f"EXIT: --stop-at reached after {stop} vertical blanks" in log, f"seat {i} stopped early")
        samples = re.findall(r"TH: sent=(\d+) received=(\d+) retransmits=(\d+) bad=(\d+) dropped=(\d+) planted=(\d+)", log)
        require(len(samples) == 1, f"seat {i} missing or multiple network summaries")
        sent, received, retries, bad, dropped, lost = map(int, samples[0])
        require(sent and received and retries and lost and "5% of packets lost" in log,
                f"seat {i} missing impaired traffic")
        require(not bad and not dropped and re.search(r"up -> closed .*bad 0,", log),
                f"seat {i} bad={bad}, dropped={dropped}")
        stats.append(dict(sent=sent, received=received, retransmits=retries, bad=bad, dropped=dropped, planted=lost))
    require(sessions[0] == sessions[1] and "player 2 connected" in logs[0], "unmatched peers")
    require(re.search(r"TH: directory [1-9]\d* rooms synthetic=0\b", logs[1])
            and re.search(r"XSession: search returned [1-9]\d* room", logs[1]), "no live Open Rooms result")
    require(any("network: closing the links" in log for log in logs), "missing local drain")
    return dict(session=sessions[0], slots=[0, 1], traffic=stats, loss_pct=5,
                source="XSession / np_chan", unacknowledged_warnings=0)


def valkyrie(logs, source="guest", button="A"):
    host, guest = logs
    require(host.count("trace call 8262d580") == 1, "expected one authority revive")
    times = re.findall(r"TH: death exited frame \d+ after (\d+) ms", host)
    require(len(times) == 1 and int(times[0]) < 500, f"host skip times {times}")
    if source == "host":
        mask = {"A": "1000", "START": "0010"}[button]
        require(f"TH: skip {mask} " in host, f"missing host {button}")
        require(guest.count("trace call 825f9400") == 1, "missing replicated death exit")
        return dict(button=button, host_ms=int(times[0]))
    requests = re.findall(r"TH: requested skip scene (\d+)", guest)
    require(len(requests) == 1 and requests == re.findall(r"TH: guest skip scene (\d+)", host),
            "guest skip not replicated")
    presses = re.findall(r"input: scripted press (\w+) for player 1", guest.partition("TH: requested skip")[0])
    mask = {"A": "00000004", "START": "00000008"}[button]
    require(presses and presses[-1] == mask, f"missing guest {button} input")
    remote = re.findall(r"TH: guest death exited (\d+) ms after request", guest)
    require(len(remote) == 1 and int(remote[0]) < 500, f"guest skip times {remote}")
    return dict(button=button, host_ms=int(times[0]), guest_ms=int(remote[0]))


def lockstep(driver, logs, codes, seats):
    peer_logs(driver, logs, codes, seats)
    console, stop, count = driver.route.console, driver.route.stop, len(seats)
    # Guest processes can connect in a different order to their launch order.
    slots = []
    for i, log in enumerate(logs):
        if console == "Xbox":
            slot = i
        else:
            pattern = r"dc net: seat (\d+) tick" if console == "Dreamcast" else r"seats, player (\d+),"
            found = set(re.findall(pattern, log))
            require(len(found) == 1, f"seat {i} missing or inconsistent slot")
            slot = int(found.pop()) - 1
        slots.append(slot)
    require(slots[0] == 0 and sorted(slots) == list(range(count)), f"invalid seat assignments {slots}")
    if console == "Dreamcast":
        hashes = [dc_hashes(log, slot, stop, count, getattr(driver.route, "grace", 0))
                  for slot, log in zip(slots, logs)]
        for samples in zip(*hashes, strict=True):
            require(len(set(samples)) == 1, f"state mismatch at tick {samples[0][0]}")
        return dict(hashes=len(hashes[0]), parity_pct=100, final_hash=hashes[0][-1][1],
                    slots=slots, desyncs=0, resyncs=0, source="all seat tick logs")
    boot = getattr(driver.route, "boot", 0)
    final = [summary_hash(log, slot, console, stop, count, boot) for slot, log in zip(slots, logs)]
    require(len(set(final)) == 1, "final RAM hashes differ")
    if console == "Saturn":
        ram = [seat / f"ram_{stop:06}.bin" for seat in seats]
        host = ram[0].read_bytes()
        require(host and all(p.read_bytes() == host for p in ram[1:]), "final RAM dumps differ or are empty")
    return dict(hashes=stop - boot if console == "Saturn" else stop // 60, parity_pct=100, slots=slots,
                final_hash=final[0], desyncs=0, resyncs=0, source="peer check counts and final barrier")


def divider(frame):
    """Look near the midpoint for solid separator lines between textured regions."""
    for axis, pixels in (("horizontal", frame), ("vertical", frame.transpose(1, 0, 2))):
        n = len(pixels)
        for i in range(n // 2 - n // 20, n // 2 + n // 20 + 1):
            row = pixels[i]
            colour = np.median(row, axis=0)
            if (np.abs(row - colour).max(axis=1) <= 5).mean() < .90:
                continue
            width = n // 24
            sides = (pixels[i-width:i], pixels[i+1:i+1+width])
            if all(np.abs(side - colour).mean() > 12 for side in sides):
                return f"{axis} divider at {i}"
    return None


def visual(mode, paths, size):
    require(len(paths) in (2, 3, 4), "expected 2-4 seat frames")
    frames = []
    for seat, path in enumerate(paths):
        with Image.open(path) as image:
            require(image.format == "PNG" and image.size == size,
                    f"seat {seat} expected {size} PNG, got {image.size} {image.format}")
            frame = np.asarray(image.convert("RGB"), dtype=np.float32)
        require(frame.std(axis=(0, 1)).mean() > MIN_CONTRAST, f"seat {seat} blank frame")
        if mode == "own_screen":
            seam = divider(frame)
            require(not seam, f"seat {seat} {seam}")
            h, w = frame.shape[:2]
            for half in (frame[:h//2], frame[h//2:], frame[:, :w//2], frame[:, w//2:]):
                require(half.std(axis=(0, 1)).mean() > MIN_CONTRAST, f"seat {seat} empty half-frame")
        frames.append(frame)
    pairs = []
    for i, j in combinations(range(len(frames)), 2):
        diff = np.abs(frames[i] - frames[j])
        delta = float(diff.mean())
        h, w = diff.shape[:2]
        center = float(diff[h//4:3*h//4, w//4:3*w//4].mean())
        if mode == "own_screen":
            require(min(delta, center) > MIN_DELTA,
                    f"seats {i}/{j} insufficient camera difference, mean {delta:.2f}, center {center:.2f}")
        elif mode == "couch_coop":
            require(not diff.any(), f"seats {i}/{j} shared frames differ, mean RGB delta {delta:.4f}")
        else:
            raise ValueError(f"unknown camera mode {mode}")
        pairs.append(dict(seats=[i, j], mean_delta=round(delta, 4), center_delta=round(center, 4)))
    return dict(mean_delta=min(p["mean_delta"] for p in pairs), pairs=pairs, resolution="%dx%d" % size)


def save_rules(title):
    return [key for key, value in title.items() if value and ("save" in key or "keep_quest" in key)]


def save_gate(title, paths):
    if not save_rules(title):
        return dict(status="N/A", reason="no title save rule")
    if paths is None:
        return dict(status="N/A", reason="route exports no save")
    require(len(paths) in (2, 3, 4), "expected 2-4 save paths")
    sizes = []
    for seat, path in enumerate(paths):
        require(path is not None and path.is_file(), f"seat {seat} missing save")
        data = path.read_bytes()
        require(data and any(data) and data.count(255) != len(data), f"seat {seat} empty or erased save")
        sizes.append(len(data))
    require(not any(a.samefile(b) for a, b in combinations(paths, 2)), "seats reference the same save")
    return dict(paths=list(map(str, paths)), bytes=sizes,
                sha256=[hashlib.sha256(p.read_bytes()).hexdigest() for p in paths])


def coop_save(title):
    return any("coop" in rule and "save" in rule for rule in save_rules(title))


def toy_campaign(driver, logs, codes, seats):
    result = lockstep(driver, logs, codes, seats)
    require("Online: starting 2/4 mode 2" in logs[0] and "Online: joining room" in logs[1],
            "missing campaign room")
    for log in logs:
        require("Campaign: mission 1,7 players=2 originals=1 copies=1 views=2" in log
                and "boss 135 health 15000/15000 for 2 players" in log, "missing co-op boss encounter")
        require(len(set(re.findall(r"Campaign: COP checkpoint (\d+) saved", log))) >= 2,
                "missing campaign save confirmations")
    return result


def solo_load(driver, folder, code):
    require(code == 0, f"offline exit code {code}")
    log = (folder / "run.log").read_text(errors="replace")
    output = log + "\n" + (folder / "stdout.log").read_text(errors="replace")
    problem = BAD_EVENT.search(output) or re.search(
        r"\b(?:corrupt(?:ed)?[-_ ]save|save(?: data| file)? (?:is )?(?:corrupt(?:ed)?|invalid|damaged)|"
        r"(?:save[-_ ]?)?load[-_ ]error|invalid save|save(?:game)?[-_ ](?:error|corrupt)|"
        r"(?:failed|unable) to (?:load|read) (?:the )?save|save load failed|[1-9]\d* fault\(s\)|"
        r"(?:peers|split)\s*[=: ]\s*[1-9]\d*|dc net: seat|xbox online: seat)\b", output, re.I)
    require(not problem, f"offline error: {problem[0] if problem else ''}")
    if driver.game == "toycommander":
        # The offline probe reports the local roster instead of a network summary.
        require("load TOY_COMM.COP: ok" in log and "dc net:" not in log and "coop: player 2" not in log,
                "missing offline COP load or still networked")
        require(re.search(r"scene=\(1,7\)\s+mode=0 views=1 mask=1 active=0", log)
                and re.search(r"other id=135 .*health=10000/10000", log), "wrong solo roster or boss HP")
        require(f"EXIT: --stop-at reached after {driver.route.stop} vertical blanks" in log, "solo ended early")
        return dict(exit_code=code, peers=0, views=1, boss_hp=10000, log="solo/run.log")
    require(re.search(r"\bpeers\s*[=: ]\s*0\b", log), "missing offline peers=0 evidence")
    if driver.route.console == "Dreamcast":
        end = driver.route.stop + driver.route.grace
        require(any(f"EXIT: --stop-at reached after {n} vertical blanks" in log for n in (end, end+1)),
                "offline run stopped early")
    receipts = {"hydrothunder": "Hydro solo load:", "penpen": "loaded solo VMU",
                "speeddevils": "SD Championship load result=1"}
    if driver.game in receipts:
        require(receipts[driver.game] in log, "missing offline save receipt")
    else:
        require(re.search(r"\b(?:loaded|restored|resumed)\b.*\b(?:save|campaign|profile|VMU)\b", log, re.I),
                "missing offline save receipt")
    if driver.game != "penpen":
        require(re.search(r"\b(?:humans|players|active_players)\s*[=: ]\s*1\b", log),
                "missing single-player evidence")
    require(not re.search(r"\b(?:humans|players|active_players)\s*[=: ]\s*(?:[2-9]|[1-9]\d+)\b", log),
            "extra players detected offline")
    if driver.game in ("hydrothunder", "speeddevils"):
        require(re.search(r"peers=0 .*?humans=1 split=0", log), "missing solo race or garage")
    return dict(exit_code=code, peers=0, log="solo/run.log")


def perf_metrics(log, trace=None):
    """Use the port's measured rates, never the requested --fps from argv."""
    require(not re.search(r"--fixed-clock (?:1|on)|--xbox-deterministic 1|--audio off|"
                          r"headless: no sound device", log), "fixed clock or disabled audio")
    gaps, underruns, freezes, rates = [], [], [], []
    for line in log.splitlines():
        gaps.extend(map(int, re.findall(r'\baudio[_ ]gaps"?[ :=]+(\d+)', line, re.I)))
        if re.search(r"audio(?:_frame)?(?: verdict)?:|Hydro clock|GW audio|output open,", line, re.I):
            gaps.extend(map(int, re.findall(r"\bgaps[ :=]+(\d+)", line, re.I)))
            gaps.extend(map(int, re.findall(r"\b(\d+) gaps\b", line)))
        gaps.extend(map(int, re.findall(r"played silence mid-(?:sound|music) (\d+) times", line)))
        underruns.extend(map(int, re.findall(r'\b(?:audio[_ ])?underruns?"?[ :=]+(\d+)', line, re.I)))
        underruns.extend(map(int, re.findall(r"\b(\d+) underruns?\b", line, re.I)))
        underruns.extend(map(int, re.findall(r"queue ran dry .*?mid-sound (\d+) times", line)))
        # The host waits for a peer at blank 1 before the first frame.
        # Preserve all measured frame gaps, including boot and loading.
        if not re.search(r"tick gap: .* at vertical blank 1,", line):
            freezes.extend(map(float, re.findall(
                r'\b(?:max_gameplay_freeze_ms|worst_ms|longest tick gap|longest gap|tick gap)"?[ :=]+([\d.]+)', line)))
        if "Hydro clock" in line or "SD shown" in line:
            freezes.extend(map(float, re.findall(r"\bmax_ms=([\d.]+)", line)))
        if "play summary:" in line:
            freezes.extend(map(float, re.findall(r"\bframe_ms [\d.]+/[\d.]+/([\d.]+)", line)))
        if "arguments:" not in line:
            rates.extend(map(float, re.findall(
                r'\b(?:shown_fps|gameplay_fps|real_fps|avg_fps|fps)"?\s*[:=]\s*([\d.]+)', line, re.I)))
    # These title probes read SoundSnapshot.gaps, the same atomic device
    # starvation counter that gfx_audio.c labels "total ... underruns".
    snapshots = re.findall(r"(?:GW audio:|Hydro clock|SD shown|Pen Pen:|SC (?:window|total):).*?\b(?:audio_)?gaps[ =]+(\d+)", log)
    gaps.extend(map(int, snapshots))
    underruns.extend(map(int, snapshots))
    # Starvation of a Dreamcast audio_out queue is logged as a cumulative
    # underrun count. That counter is the device's own audio_out_gaps().
    totals = list(map(int, re.findall(r"audio: .*?\btotal (\d+) underruns?\b", log)))
    if totals:
        gaps.extend(totals)
    # The summary describes presented frames, including repeats. Some 30 Hz
    # renderers expose the 60 Hz game clock separately in their title logs.
    summary = re.findall(r"play summary: shown_fps ([\d.]+)", log)
    if summary:
        rates = [float(summary[-1])]
    if trace and trace.is_file():
        with trace.open(newline="") as stream:
            rows = list(csv.DictReader(stream))
        require(len(rows) > 1 and "gap_us" in rows[0] and "t_us" in rows[0], "invalid frame trace")
        freezes.append(max(int(row["gap_us"]) for row in rows) / 1000)
        if not rates:
            span = int(rows[-1]["t_us"]) - int(rows[0]["t_us"])
            require(span > 0, "invalid frame timestamps")
            rates = [(len(rows) - 1) * 1e6 / span]
    if trace:
        # Some direct rooms only publish the cumulative SoundSnapshot in
        # their scene dump. Do not credit an unopened device's zero counters.
        for path in (trace.parent / "scene").glob("*.json"):
            sound = json.loads(path.read_text(encoding="utf-8")).get("telemetry", {}).get("sound", {})
            if sound.get("queued_ms", 0) > 0 and sound.get("peak", 0) > 0:
                gaps.append(int(sound["gaps"]))
                underruns.append(int(sound["underruns"]))
    for name, values in (("FPS", rates), ("audio gaps", gaps), ("underruns", underruns), ("freeze", freezes)):
        require(values, f"missing {name} telemetry")
    return dict(fps=round(sum(rates) / len(rates), 3), audio_gaps=max(gaps),
                audio_underruns=max(underruns), max_gameplay_freeze_ms=max(freezes))


def performance(logs, seats, metrics=perf_metrics):
    require(len(logs) == len(seats) and 2 <= len(seats) <= 4, "missing performance logs")
    results, errors = [], []
    for i, (log, seat) in enumerate(zip(logs, seats)):
        try:
            m = metrics(log, seat / "frames.csv")
            results.append(m)
            # Match the Giga Wing timing check's 0.2 Hz measurement tolerance.
            if not 59.8 <= m["fps"] <= 60.2 or m["audio_gaps"] or m["audio_underruns"] or m["max_gameplay_freeze_ms"] > 250:
                errors.append(f"seat {i} outside limits: {m}")
        except (ValueError, OSError, csv.Error) as exc:
            errors.append(f"seat {i} {exc}")
            results.append(None)
    return dict(seats=results, **({"status": "FAIL", "reason": " / ".join(errors)} if errors else {}))
