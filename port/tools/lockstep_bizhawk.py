"""Lockstep check for a console whose reference emulator is BizHawk (the Saturn: its Saturnus core is Mednafen's ss).

BizHawk plays the disc from power-on, through the BIOS, with a scripted input (the port's --input syntax over the
Saturn pad's buttons) and lockstep_bizhawk.lua, which reads the watched state (the game's lockstep.spec) at every
frame. Recording starts at the boot anchor: the first frame after the CPU runs the game's entry (--anchor, the code
image's first instruction): the BIOS part is not the port's. A frame ends where the spec's counter item (the game's
own frame counter, flag counter) moves; the last frame's sample before the move is the state it left. The port
replays those frames (base/lockstep_vb.c: pad and clock from the paired frame, frames paired by label) and writes the
same words. The compare (tools/lockstep.py's) names the first frame and word that differ; --watch reruns the port to
name the guest function that wrote the word; the port's --lockstep-cover lists the functions the run entered.

    python tools/lockstep_bizhawk.py run --spec GAME/lockstep.spec --disc CUE --port-exe EXE --bizhawk EMUHAWK
        --frames 3600 [--input START@900,..] [--out DIR] [--functions FILE] [--anchor 06006000]
    steps: emu (BizHawk only), port (the port and the compare, from an existing OUT/emu.txt), compare, watch (--at
    W@N: names the function that wrote trace word W in trace line N), find (a new game: the counter and the words to
    watch, from raw RAM at a few frames; writes OUT/lockstep.spec.suggested)

The emulator half and the port half can run on different machines (BizHawk needs the BIOS): emu.txt is all the port
half needs. Every run is bounded (--seconds) and its process tree killed by the PID started here.

Nearest existing: tools/lockstep.py - it drives Flycast (Dreamcast frames by the SDK timer); this reuses its compare and
spec, with BizHawk as the emulator, frames by the game's counter, and the Saturn's pads, clock and RAM.
"""
import argparse
import datetime
import json
import os
import pathlib
import re
import subprocess
import sys
import time



TOOLS = pathlib.Path(__file__).resolve().parent
sys.path.append(str(TOOLS.parents[1] / "tools"))
import own_stop  # noqa: E402
# Saturn pad buttons: BizHawk's Saturnus names (P1 ...) and the port's base pad bits (base/base.h HOST_PAD_*, the
# default host button of each action, saturn/sat_input.c k_actions with game.json "controller": "saturn").
PAD = {"UP": ("Up", 0x10), "DOWN": ("Down", 0x20), "LEFT": ("Left", 0x40), "RIGHT": ("Right", 0x80),
       "START": ("Start", 0x8), "A": ("A", 0x4), "B": ("B", 0x2), "C": ("C", 0x20000), "X": ("X", 0x400),
       "Y": ("Y", 0x200), "Z": ("Z", 0x10000), "L": ("L", 0), "R": ("R", 0)}
PRESS = 10
HZ = 59.94
EPOCH = datetime.datetime(1950, 1, 1)  # base/lockstep_emu.c lockstep_rtc_date counts from here


def parse_input(text):
    """START@900,A@1500+30 -> [(vblank, name, length)] (vertical blanks from the anchor)."""
    out = []
    for part in filter(None, (text or "").split(",")):
        name, _, rest = part.partition("@")
        at, _, length = rest.partition("+")
        if name.upper() not in PAD:
            raise SystemExit(f"--input: unknown button {name} (have {' '.join(PAD)})")
        out.append((int(at), name.upper(), int(length) if length else PRESS))
    return out


def held(inputs, vb):
    return [n for at, n, length in inputs if at <= vb < at + length]


def kill_tree(proc):
    own_stop.tree(proc.pid)


def emu_run(spec, disc, exe, out, frames, inputs, anchor, seconds, config=None, find=None):
    """BizHawk with lockstep_bizhawk.lua until `frames` frames past the anchor (or `seconds`); emu.txt in out. find:
    power-on frame counts at which the script dumps raw work RAM instead (OUT/ram_FRAME.bin)."""
    exe, out = pathlib.Path(exe).resolve(), pathlib.Path(out).resolve()
    out.mkdir(parents=True, exist_ok=True)
    emu, lua, done = out / ("ram" if find else "emu.txt"), out / "emu.lua", out / "emu.done"
    for old in (emu, done):
        old.unlink(missing_ok=True)
    table = ",".join('{%d,"%s",%d}' % (at, PAD[n][0], length) for at, n, length in inputs)
    head = (f'LS_SPEC = "{pathlib.Path(spec).resolve().as_posix()}"\nLS_OUT = "{emu.as_posix()}"\n'
            f'LS_DONE = "{done.as_posix()}"\nLS_FRAMES = {frames}\nLS_ANCHOR = 0x{anchor}\nLS_INPUT = {{{table}}}\n')
    head += f"LS_FIND = {{{','.join(map(str, find))}}}\n" if find else ""
    lua.write_text(head + (TOOLS / "lockstep_bizhawk.lua").read_text(encoding="utf-8"), encoding="utf-8")
    cmd = [str(exe), f"--lua={lua}"] + ([f"--config={pathlib.Path(config).resolve()}"] if config else []) + [str(disc)]
    t0 = time.monotonic()
    proc = subprocess.Popen(cmd, cwd=str(exe.parent), stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                            stderr=subprocess.DEVNULL)
    try:
        while proc.poll() is None and not done.exists() and time.monotonic() - t0 < seconds:
            time.sleep(1)
        for _ in range(20):  # the script asked BizHawk to exit as it wrote emu.done
            if proc.poll() is not None:
                break
            time.sleep(0.5)
    finally:
        if proc.poll() is None:
            kill_tree(proc)
    return time.monotonic() - t0, done.read_text(encoding="ascii").strip() if done.exists() else None


def rtc_seconds(text):
    """The SMPC RTC's 7 BCD bytes (BizHawk's "SMPC RTC" domain, as hex) as seconds from 1950."""
    b = [int(text[i:i + 2], 16) for i in range(0, 14, 2)]
    d = lambda x: (x >> 4) * 10 + (x & 15)
    when = datetime.datetime(d(b[0]) * 100 + d(b[1]), b[2] & 15 or 1, d(b[3]) or 1, d(b[4]), d(b[5]), d(b[6]))
    return int((when - EPOCH).total_seconds())


def drive_file(items, emu, inputs, out, rtcs):
    """The port's --lockstep file: "label on r l x y rtc jump key..", one emulator frame per line: the buttons held
    at its sample's frame, the SMPC clock the sample read (emu.txt.rtc), and as jump the vertical blanks the frame
    lasted on the console (base/lockstep_vb.c holds the port's blanks to it)."""
    from lockstep_frames import layout
    keys = [(it, at) for it, at in layout(items, False) if "key" in it["flags"]]
    prev = None
    with open(out, "w", encoding="ascii") as f:
        for (label, vb, words), rtc in zip(emu, rtcs):
            w = words.split()
            on = sum(PAD[n][1] for n in held(inputs, vb))
            key = [w[at + j] if w[at + j] != "-" else "ffffffff" for it, at in keys for j in range(it["words"])]
            blanks = vb - prev if prev is not None else 0  # the console's blanks this frame lasted (0: not held)
            prev = vb
            f.write("%08x %x 0 0 0 0 %x %x %s\n" % (label, on, rtc_seconds(rtc), blanks, " ".join(key)))


def words_of(path):
    """Work RAM high then low from a find dump: {guest address: word}-like as two lists of big-endian words."""
    import struct
    raw = pathlib.Path(path).read_bytes()
    return struct.unpack(">262144I", raw[:0x100000]), struct.unpack(">262144I", raw[0x100000:0x200000])


def find(out, runs, stack_from=0x060f0000, cap=4096):
    """From dumps at runs of consecutive frames ([[f, f+1, ..], ..]): the frame-counter candidates (a word that rises
    by one every frame, or every second frame, in every run, and never falls) and the words worth watching (those that
    change within a run, outside the stack and outside pages where most words change: buffers), as a suggested spec."""
    dumps = {fr: words_of(out / f"ram_{fr}.bin") for run in runs for fr in run}
    bases = (0x06000000, 0x00200000)
    counters, changing = [], []
    for r, base in enumerate(bases):
        cols = [[dumps[fr][r] for fr in run] for run in runs]
        for i in range(262144):
            seqs = [[c[k][i] for k in range(len(c))] for c in cols]
            steps = [b - a for s in seqs for a, b in zip(s, s[1:])]
            bios = base == 0x06000000 and i < 0x1000  # 06000000..06004000: the BIOS's work area on every Saturn
            if all(x in (0, 1) for x in steps) and sum(steps) >= len(steps) // 2 and seqs[0][0] < seqs[-1][0] and not bios:
                counters.append((base + 4 * i, sum(steps) / len(steps), [s[0] for s in seqs]))
            elif any(x for x in steps) and not (base == 0x06000000 and base + 4 * i >= stack_from):
                changing.append(base + 4 * i)
    pages = {}
    for a in changing:
        pages[a >> 12] = pages.get(a >> 12, 0) + 1
    keep = [a for a in changing if pages[a >> 12] <= 512][:cap]  # a page with over half its words moving: a buffer
    # the game's own loop counter first: the slowest steady one (a vertical blank counter, +1 every frame, pairs by
    # time, not by the game's work, and the port's vertical blanks need not fall where the console's do)
    counters.sort(key=lambda c: (c[1], c[0]))
    lines = []
    if counters:
        lines.append(f"counter 1 {counters[0][0]:08x} counter")
    run_start = prev = None
    for a in keep + [None]:
        if a is not None and prev is not None and a == prev + 4:
            prev = a
            continue
        if run_start is not None:
            lines.append(f"w{run_start:08x} {(prev - run_start) // 4 + 1} {run_start:08x}")
        run_start = prev = a
    (out / "lockstep.spec.suggested").write_text("# made by lockstep_bizhawk.py find: check the counter by hand\n"
                                                 + "\n".join(lines) + "\n", encoding="ascii")
    for a, rate, firsts in counters[:8]:
        print(f"counter candidate {a:08x}: +{rate:.2f} a frame, values at the runs' starts {firsts}")
    print(f"{len(changing)} changing words outside the stack, {len(keep)} kept in {len(lines) - 1} items "
          f"(buffer pages dropped: {sum(1 for v in pages.values() if v > 512)}); {out / 'lockstep.spec.suggested'}")


def port_run(exe, disc, spec, drive, trace, seconds, rdir, extra=()):
    rdir = pathlib.Path(rdir)
    rdir.mkdir(parents=True, exist_ok=True)
    cmd = [str(exe), "--disc", str(disc), "--seconds", str(seconds), "--log", str(rdir / "port.log"), "--headless",
           "--fixed-clock", "1", "--audio", "off", "--record", "off", "--settings", "none",
           "--lockstep-spec", str(spec), "--lockstep", str(drive), "--lockstep-trace", str(trace),
           "--lockstep-end", "exit", "--lockstep-cover", str(rdir / "cover.txt")] + list(extra)
    t0 = time.monotonic()
    proc = subprocess.Popen(cmd, cwd=str(rdir), stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try:
        rc = proc.wait(timeout=seconds + 60)
    except subprocess.TimeoutExpired:
        kill_tree(proc)
        rc = -1
    return rc, time.monotonic() - t0


def read_functions(path):
    """The translator's function map: a catalog JSON ({"functions": [{"addr": hex}]}) or one hex address per line."""
    text = pathlib.Path(path).read_text(encoding="utf-8", errors="replace")
    if text.lstrip().startswith("{"):
        return {int(f["addr"], 16) for f in json.loads(text)["functions"]}
    return {int(m, 16) for m in re.findall(r"^\s*(?:0x)?([0-9a-fA-F]{6,8})\b", text, re.M)}


def coverage(cover, functions, upto=None):
    """{entered, entered_before, in_map, map_entered, outside_map}: the functions the port run entered (before trace
    line upto: the part the zero-divergence result vouches for), against the translator's map."""
    rows = [line.split() for line in pathlib.Path(cover).read_text(encoding="ascii").splitlines()
            if line and not line.startswith("#")]
    first = {int(a, 16): int(n) for a, n in rows}
    before = {a for a, n in first.items() if upto is None or n <= upto}
    res = {"entered": len(first), "entered_matching": len(before)}
    if functions:
        res.update(in_map=len(functions), map_entered=len(before & functions), outside_map=len(before - functions),
                   figure=round(len(before & functions) / len(functions), 4) if functions else None)
    return res


def item_table(ls, items, emu, rows):
    """[(item, paired frames, frames where it differs, first label)] over the whole run, most differing first: what
    differs all along (a stack laid out apart, a clock) and what starts to differ at one point (a divergence)."""
    from lockstep_frames import layout
    elay, play = dict((it["name"], at) for it, at in layout(items, False)), layout(items, True)
    n, count, first = 0, {}, {}
    for label, gi, words in rows:
        if gi < 0:
            continue
        n += 1
        pw, ew = words.split(), emu[gi][2].split()
        for it, at in play:
            if "time" not in it["flags"] and ls.item_diffs(it, pw, at, ew, elay[it["name"]]):
                count[it["name"]] = count.get(it["name"], 0) + 1
                first.setdefault(it["name"], label)
    rows = [(it["name"], n, count.get(it["name"], 0), first.get(it["name"])) for it, _ in play]
    return sorted(rows, key=lambda r: (-r[2], r[0]))


def compare_step(spec, out, trace, functions=None):
    import lockstep as ls
    from lockstep_frames import build_frames, read_frames
    items = ls.parse_spec(spec)
    # the Saturn: no host heap (equal guest pointers are expected) and no FPU (no word is a float rounded apart)
    ls.is_ram = lambda w: False
    ls.float_gap = lambda *args, **kw: None
    emu = read_frames(out / "emu.txt")
    frames = build_frames(emu, [])
    unpaired = []

    def paired(rows):
        # a port frame compares only with the emulator frame of its own label: a label the console ran through within
        # one frame (two game loops in one vertical blank, as a load ends) has no sample, so it is set apart, counted
        at = 0
        for label, gi, words in rows:
            gi = next((m for m in range(at, min(at + 64, len(emu))) if emu[m][0] == label), -1)
            if gi < 0:
                unpaired.append(label)
            else:
                at = gi + 1
            yield label, gi, words
    res = ls.compare(items, emu, frames, paired(ls.iter_frames(trace)))
    rc = ls.report(res, emu)
    print(f"{len(unpaired)} port frames whose label the console never sampled (set apart, not compared)"
          + (f": first {', '.join('%x' % x for x in unpaired[:8])}" if unpaired else ""))
    per = item_table(ls, items, emu, paired(ls.iter_frames(trace)))
    unpaired.clear()
    for name, n, frames_with, first in per[:20]:
        print(f"item {name}: differs in {frames_with} of {n} paired frames" + (f", first at label {first:x}" if first is not None else ""))
    first_line = res["first"][0] if res["first"] else None
    cov_path = out / "cover.txt"
    if cov_path.exists():
        cov = coverage(cov_path, read_functions(functions) if functions else None,
                       first_line if first_line is not None else res["traced"])
        print("coverage: " + ", ".join(f"{k} {v}" for k, v in cov.items()))
        (out / "coverage.json").write_text(json.dumps(cov, indent=1), encoding="utf-8")
    verdict = {"rc": rc, "compared": res["frames"], "traced": res["traced"], "emu_frames": len(emu),
               "first": res["first"], "diffs": res["diffs"], "loads": res["loads"], "drawn": res["drawn"],
               "unpaired": len(unpaired)}
    (out / "verdict.json").write_text(json.dumps(verdict, indent=1), encoding="utf-8")
    return rc


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("step", choices=["run", "emu", "port", "compare", "watch", "find"])
    ap.add_argument("--spec", required=True)
    ap.add_argument("--disc", default=None)
    ap.add_argument("--bizhawk", default=None, help="EmuHawk.exe (emu step)")
    ap.add_argument("--config", default=None, help="BizHawk's config.ini (firmware, core settings)")
    ap.add_argument("--port-exe", default=None)
    ap.add_argument("--port-args", default="", help="more port arguments, one string (--image FILE, say)")
    ap.add_argument("--input", default="")
    ap.add_argument("--frames", type=int, default=3600, help="emulator frames past the anchor")
    ap.add_argument("--anchor", default="06006000", help="the game's entry (hex): recording starts as it runs")
    ap.add_argument("--seconds", type=int, default=840, help="each process's wall bound")
    ap.add_argument("--out", default=None, help="default: the spec's folder/build/lockstep_sat")
    ap.add_argument("--functions", default=None, help="the translator's function map (catalog JSON or hex list)")
    ap.add_argument("--at", default=None, help="watch: W@N, trace word W at trace line N")
    ap.add_argument("--find-at", default="2400,3000", help="find: power-on frames where runs of 6 dumps start")
    a = ap.parse_args(argv)
    spec = pathlib.Path(a.spec).resolve()
    out = pathlib.Path(a.out or spec.parent / "build" / "lockstep_sat").resolve()
    out.mkdir(parents=True, exist_ok=True)
    inputs = parse_input(a.input)
    if a.step == "find":
        runs = [[int(s) + k for k in range(6)] for s in a.find_at.split(",")]
        wall, done = emu_run(spec, a.disc, a.bizhawk, out, 0, inputs, a.anchor, a.seconds, a.config,
                             find=[fr for run in runs for fr in run])
        print(f"emulator: {done or 'did not finish'} in {wall:.0f} s")
        if done:
            find(out, runs)
            for run in runs:
                for fr in run:
                    (out / f"ram_{fr}.bin").unlink(missing_ok=True)
        return 0 if done else 2
    if a.step in ("run", "emu"):
        wall, done = emu_run(spec, a.disc, a.bizhawk, out, a.frames, inputs, a.anchor, a.seconds, a.config)
        from lockstep_frames import read_frames
        emu = read_frames(out / "emu.txt") if (out / "emu.txt").exists() else []
        print(f"emulator: {len(emu)} frames recorded in {wall:.0f} s ({done or 'did not finish'})")
        if a.step == "emu" or not done:
            return 0 if done else 2
    trace = out / "port_trace.txt"
    if a.step in ("run", "port", "watch"):
        import lockstep as ls
        from lockstep_frames import read_frames
        items = ls.parse_spec(spec)
        emu = read_frames(out / "emu.txt")
        drive_file(items, emu, inputs, out / "drive.txt", (out / "emu.txt.rtc").read_text(encoding="ascii").split())
        rdir = out / ("port_watch" if a.step == "watch" else "port")
        extra = (["--lockstep-watch", a.at] if a.step == "watch" else []) + a.port_args.split()
        rc, wall = port_run(a.port_exe, a.disc, spec, out / "drive.txt", rdir / "port_trace.txt" if a.step == "watch"
                            else trace, a.seconds, rdir, extra)
        print(f"port: exit {rc}, {wall:.0f} s; log {rdir / 'port.log'}")
        if a.step == "watch":
            log = (rdir / "port.log").read_text(encoding="utf-8", errors="replace").splitlines()
            hits = [x for x in log if x.startswith("lockstep watch:")]
            print("\n".join(hits[-12:]) or "no change of the word seen")
            return 0
        if (rdir / "cover.txt").exists():
            os.replace(rdir / "cover.txt", out / "cover.txt")
    return compare_step(spec, out, trace, a.functions)


if __name__ == "__main__":
    sys.exit(main())
