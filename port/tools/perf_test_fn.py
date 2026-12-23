"""perf_test.py's console hooks and function ranking: how each console's build is started headless for a test, the
top game and kit functions of one sampled run in ms per tick, and a sorting rule for what kind of cost each is.

Nearest existing: perf_report.py `analyse` (reads the same samples through `read_samples` and perf_map.Map, used here) -
it ranks a whole replay into the report's swap list with frame classes and gains; a test needs only the top 5 game and
top 5 kit functions of its gameplay window, self and with callees, with a plain kind and remedy for the page.
"""
import collections
import json
import pathlib
import re

import perf_report as pr
from perf_map import Map, RAW, READABLE, NATIVE

# Per console: how a headless test run is started (the base's options are the same on every console; only the disc
# option and the exe's name differ), and how the game's own functions are named in its map.
CONSOLES = {
    "xbox": {"disc": "--iso", "exe": "xbp_run.exe", "game_prefix": "xb_fn_", "pokes": "--qa-ram",
             "extra": ["--volume", "0", "--no-dialog", "--settings", "none", "--addons", "off"]},
    "dreamcast": {"disc": "--disc", "exe": "port.exe", "game_prefix": "tx_", "pokes": "--qa-ram",
                  "extra": ["--volume", "0", "--no-dialog", "--settings", "none"]},
}
IDLE = re.compile(r"sleep|pace|wait|idle|yield|ntdelay|zwdelay", re.I)

# The sorting rule: name patterns to a kind of cost and its usual remedy. First match wins. Not a diagnosis.
RULES = (
    (re.compile(r"call_enter|find_fn|call_lookup|dispatch|tc_call|xbp_call", re.I), "call dispatch",
     "translator work order: direct calls instead of look-ups"),
    (re.compile(r"written|ww_|write_watch|tex_cmp|texcmp|harvest", re.I), "texture compares",
     "write watch (only re-read textures the game wrote)"),
    (re.compile(r"draw|vert|gv_|vbuf|d3d|prim|pvr|ta_|render|shader", re.I), "draw / vertex",
     "GPU vertex path (move vertex work to the graphics card)"),
    (re.compile(r"x87|fpu|fld|fst|ftol|sqrt|sin|cos|atan|math|fmul|fadd", re.I), "x87 maths",
     "native maths, then a native rewrite"),
    (re.compile(r"adpcm|audio|sound|mix|xma|aica", re.I), "sound", "move the sound work off the game thread"),
    (re.compile(r"memcpy|memset|alloc|heap|free", re.I), "memory copies / allocation", "native library call or a pool"),
)
UNKNOWN = ("unknown", "needs a look (open the function; no rule matched)")


def classify(name, side, x87=()):
    """(kind, remedy) by the sorting rule. A game function in the game's native-maths list is x87 maths whatever its name."""
    addr = re.search(r"([0-9a-f]{6,8})\b", name or "", re.I)
    if side == "game" and addr and addr.group(1).lower().lstrip("0") in {a.lower().lstrip("0") for a in x87}:
        return "x87 maths (already on native maths)", "native rewrite of the function (work order)"
    for pat, kind, remedy in RULES:
        if pat.search(name or ""):
            return kind, remedy
    if side == "game":
        return "translated game code", "nativiser first, then a native rewrite if it stays on top"
    return UNKNOWN


def game_facts(game_dir):
    """The game's native-maths list from any game.json under its folder's .work (Xbox: native_x87_functions)."""
    out = set()
    for f in list(pathlib.Path(game_dir).glob("game.json")) + list(pathlib.Path(game_dir).glob(".work/*/game.json")):
        try:
            out |= set(json.loads(f.read_text(encoding="utf-8")).get("native_x87_functions") or [])
        except (OSError, ValueError):
            continue
    return sorted(out)


def rank(samples_file, map_file, start_tick, top=5, x87=(), frame_ms=0.0):
    """Top `top` game and kit functions of the game thread from tick start_tick: ms per tick by own time (self) and with
    what they call (inclusive: the host callers and the guest call stack). Idle and pacing are left out of the kit list."""
    smp = pr.read_samples(samples_file)
    mp = Map(map_file) if map_file and pathlib.Path(map_file).is_file() else None
    per = smp["period_us"] / 1000.0
    idx = [i for i, r in enumerate(smp["rows"]) if r[3] == 0 and r[1] >= start_tick]
    ticks = len({smp["rows"][i][1] for i in idx}) or 1

    def entry(off):
        e = mp.at(off) if mp else None
        return (e["name"], e) if e else (hex(off), None)

    selfc, inc, info = collections.Counter(), collections.Counter(), {}
    for i in idx:
        r = smp["rows"][i]
        n, e = entry(r[5])
        info.setdefault(n, e)
        selfc[n] += 1
        names = {n} | {entry(c)[0] for c in smp["callers"][i]}
        if mp:
            for g in r[7]:
                ge = mp.guest(g)
                names.add(ge["name"])
                info.setdefault(ge["name"], ge)
        for g in names:
            inc[g] += 1

    def side(n):
        e = info.get(n)
        if e and e["tier"] in (RAW, READABLE, NATIVE) and e["layer"] == "game logic" and e.get("addr") is not None:
            return "game"
        return "game" if re.match(r"^(xb_fn_|fn_|tx_|sub_)[0-9a-f]{6,8}", n, re.I) else "kit"

    out = []
    for want in ("game", "kit"):
        cands = [(n, v) for n, v in selfc.most_common() if side(n) == want and not (want == "kit" and IDLE.search(n))]
        for k, (n, v) in enumerate(cands[:top]):
            e = info.get(n) or {}
            s_ms, i_ms = v * per / ticks, inc[n] * per / ticks
            kind, remedy = classify(n + " " + str(e.get("object") or "").rsplit(":", 1)[-1], want, x87)  # the kit's object names its job (xb_x87.obj)
            out.append({"rank": k + 1, "side": want, "name": n,
                        "addr": hex(e["addr"]) if e.get("addr") is not None else (hex(e["rva"]) if e.get("rva") else ""),
                        "self_ms": round(s_ms, 3), "incl_ms": round(max(i_ms, s_ms), 3),
                        "share": round(s_ms / frame_ms, 3) if frame_ms else None, "kind": kind, "remedy": remedy})
    held = len(idx) * per / ticks
    return out, {"period_us": smp["period_us"], "samples": len(idx), "ticks": ticks, "sampled_ms_per_tick": round(held, 2),
                 "named": bool(mp)}


def work_order(game, test, f, result):
    """The text the page's "copy work order" button gives an agent for one row."""
    return (f"Work order ({game}, performance test '{test}'): function {f['name']} ({f['addr']}) costs {f['self_ms']:.2f} ms per tick "
            f"on its own and {f['incl_ms']:.2f} ms with what it calls, in the gameplay window (sampled run, ranking only). "
            f"Sorting rule says: {f['kind']}; usual remedy: {f['remedy']} (a rule of thumb, not a diagnosis: confirm by reading it). "
            f"Test result then: typical frame {result['p50_ms']} ms, p99 {result['p99_ms']} ms against the {result['bar_ms']} ms bar, "
            f"kit {result['kit']}. Prove a change with: py -3.12 port/tools/perf_test.py run --game \"{result['game_dir']}\" --test {test} "
            f"--exe <new build> --history off, and a replay with 0 differing frames against the live build.")
