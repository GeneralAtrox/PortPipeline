"""Saturn port generator (game.json "saturn"): turns the translator's C for a game's functions into the files the Saturn
kit (port/saturn) builds with: chunked translation units, the sorted function table, and the game's constants header.

Nearest existing: gen_port.py / tx_port.py - they build the SH-4 (Dreamcast) port from the sp-input judged form and a
registry of readable C; the SH-2 translator has neither yet, so this one takes the judge-form C as it is. The one
change made to the text is the entry stack: the judge form starts each function at a fixed r15 (`r15 = 0x060fe000u`);
here it starts at the sp tc_call gives it (sat_entry_sp), so a function's stack arguments and its pushes sit where the
caller left room, and each call passes the caller's r15 (tc_call_sp), so a callee that takes more stack words than a
TcArgs holds reads the rest from the caller's stack. Nothing else in a function is touched, and the stub/verdict state is
reported at run time.

  gen_saturn.py --game game.json --tx DIR_OF_ADDR.C [--tx DIR ...] --out OUTDIR [--guard FILE@ADDR ...]

--guard FILE@ADDR: FILE's bytes are code the game puts at ADDR at run time, where other code can sit at another time (an
overlay, or a block a loader copies to work RAM low). Each function translated inside it starts with a check of its first
16 bytes in guest memory (sat_resident, port/saturn/sat_call.c) and is a STUB while they differ (sat_absent), so a
translation never runs over another overlay's code.

--overlay TAG=DIR@FILE@ADDR: DIR's ADDR.c files are a translation of FILE, a code file the game loads at ADDR at run time
over other code (Dragon Force's DF.BIN, the battle, and FIELD0..7.BIN all load over /0 at 06010000). Each function is
guarded with FILE's bytes and named fn_ADDR_TAG, so one address can have a translation per overlay; the table lists
them all with their guard words and the kit runs the one whose bytes are in memory (port/saturn/sat_call.c find).
Each overlay's functions are chunks of their own.
"""
import argparse
import json
import pathlib
import re
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import scene_map  # noqa: E402
import gen_saturn_menus  # noqa: E402
import gen_saturn_level  # noqa: E402
import gen_saturn_heads  # noqa: E402
import gen_saturn_image  # noqa: E402  (image_files, image_sha256, fallback)
import game_config  # noqa: E402  (SATURN_KEYS: the keys a saturn object may have)
import sp_calls  # noqa: E402
import nativiser_wait  # noqa: E402  (game.json native: wait_loops, the nativiser's transform for SH-2)
from gen_saturn_tx import (  # noqa: E402
    BODY_SELF, CHUNK, ENTRY_SP, HELPERS, JUMP, POPS_MARK, WRAP_SP, call_sites, callee_pops, exit_regs,
    frame_bound, functions, guard, guard_words, live_in, ovl_calls, parse_guard, parse_overlay, pass_call_sp,
    pr_returns, tagged, tell_apart, track_sp, vblank_waits, write_chunk, write_extra,
)


def check_keys(cfg, where):
    """Stop on a saturn key the contract does not list (port/CONTRACT.md "Saturn ports")."""
    unknown = sorted(set(cfg) - set(game_config.SATURN_KEYS))
    if unknown:
        sys.exit(f"{where}: unknown saturn key {', '.join(unknown)}; the known keys are "
                 f"{', '.join(sorted(game_config.SATURN_KEYS))} (port/CONTRACT.md \"Saturn ports\")")


def main(argv=None):
    ap = argparse.ArgumentParser()
    ap.add_argument("--game", required=True)
    ap.add_argument("--tx", required=True, action="append", help="a dir of ADDR.c files (more than one: their union)")
    ap.add_argument("--out", required=True)
    ap.add_argument("--extra", action="append", default=[], help="a dir of more ADDR.c files (functions the catalogue missed)")
    ap.add_argument("--guard", action="append", default=[], help="FILE@ADDR: code loaded at run time (see above)")
    ap.add_argument("--overlay", action="append", default=[], help="TAG=DIR@FILE@ADDR: a translation of an overlay (see above)")
    a = ap.parse_args(argv)
    guards = [parse_guard(g) for g in a.guard]
    overlays = [parse_overlay(o) for o in a.overlay]
    whole = json.loads(pathlib.Path(a.game).read_text(encoding="utf-8"))
    cfg, native, waits = whole["saturn"], nativiser_wait.saturn_native(whole.get("native")), []
    check_keys(cfg, a.game)
    regs = tuple(cfg.get("exit_regs", (4,)))
    out = pathlib.Path(a.out)
    out.mkdir(parents=True, exist_ok=True)
    fns = {}
    for d in a.tx:
        fns.update(functions(pathlib.Path(d)))
    more = {}
    for extra in a.extra:
        more.update(functions(pathlib.Path(extra)))
    fns = {k: v for k, v in fns.items() if k not in more}
    if not fns:
        sys.exit(f"no ADDR.c files in {', '.join(a.tx)}")
    rows, chunk, idx, extra_texts = [], [], 0, []
    allfns = {**fns, **more}
    srcs = [(b, dt, [x for x in sorted(allfns) if guard_words(x, [(b, dt)])]) for b, dt in guards]
    srcs += [(img[0], img[1], [x for x in sorted(functions(d)) if guard_words(x, [img])]) for _, d, img in overlays]
    apart = tell_apart(srcs) if len(srcs) > 1 else {}
    sigs = {}  # a row's sat_sig_ok name: its words

    def sig_for(src, addr, tag):
        words = apart.get((src, addr))
        if not words:
            return None
        name = f"sat_sig_{addr:08x}_{tag}"
        sigs[name] = words
        return name
    def prepare(addr, p, ovl=False):
        """(the function's text for the kit, its frame bound, computed). ovl: an overlay row (ovl_calls); the vblank_waits
        and main_loops rewrites name the image's code and are not applied to it."""
        text = p.read_text(encoding="utf-8")
        body = ENTRY_SP.sub("r15 = sat_entry_sp;", text, count=1)
        text = body.replace('#include "tc_rt.h"\n', "")
        text = WRAP_SP.sub("body(sat_entry_sp,", text)
        for h in HELPERS:
            text = text.replace(h, "")
        fb, computed = frame_bound(text.replace("r15 = sat_entry_sp;", ""))
        text = JUMP.sub(lambda m: "return tc_tail_sp(%s, r15);" % m.group(1), text)  # a call that ends the function is a jump: it runs in this frame
        text = exit_regs(text, regs)
        text = pr_returns(text)
        text = live_in(text)
        if not ovl:
            text = vblank_waits(text, cfg.get("vblank_flags", ()))
        if not ovl and f"0x{addr:08x}" in cfg.get("main_loops", ()):
            text = re.sub(r"(u32 fn_[0-9a-f]+\([^)]*\)\s*\{)", lambda m: m.group(1) + " sat_idle_turn();", text, count=1)
        text = pass_call_sp(text)
        if computed:
            text = track_sp(text)
        own = POPS_MARK.search(text)
        text = callee_pops(POPS_MARK.sub("", text), own and int(own.group(1)), tx=ovl)
        text = call_sites(text)
        if not ovl:
            text = sp_calls.mark(text, addr, a.game)  # port/sp_calls.txt: safe points for netplay
        text = BODY_SELF.sub(r"sat_body_out(body((sat_body_in(), r15),\1));", text)
        if ovl:
            text = ovl_calls(text)
        # a function that calls itself carries a file-local `static u32 body(...)`; a chunk holds many functions, so two
        # of them in one chunk clash (Saturn Bomberman: C2084). Each gets its own name; behaviour is unchanged.
        text = re.sub(r"\bbody\(", f"body_{addr:08x}(", text)
        if nativiser_wait.TRANSFORM in native:  # off: not called, the text is the same bytes
            text, res = nativiser_wait.transform(text, addr)
            waits.extend(res)
        return text, fb, computed

    for addr, p in sorted(allfns.items()):
        text, fb, computed = prepare(addr, p)
        src = next((i for i, g in enumerate(guards) if guard_words(addr, [g])), None)
        sig = sig_for(src, addr, "IMG") if src is not None else None
        text = guard(text, addr, guards, sig)
        rows.append((addr, f"fn_{addr:08x}", fb, computed, guard_words(addr, guards), sig, 0))
        if addr in more:
            extra_texts.append(text)
            continue
        chunk.append(text)
        if len(chunk) == CHUNK:
            write_chunk(out, idx, chunk)
            chunk, idx = [], idx + 1
    if chunk:
        write_chunk(out, idx, chunk)
        idx += 1
    novl = 0
    for k, (tag, d, img) in enumerate(overlays):
        chunk = []
        for addr, p in sorted(functions(d).items()):
            words = guard_words(addr, [img])
            if words is None:
                continue  # not inside the file: nothing to tell its code from another's
            text, fb, computed = prepare(addr, p, ovl=True)
            sig = sig_for(len(guards) + k, addr, tag)
            chunk.append(tagged(guard(text, addr, [img], sig), addr, tag))
            rows.append((addr, f"fn_{addr:08x}_{tag}", fb, computed, words, sig, 1))
            novl += 1
            if len(chunk) == CHUNK:
                write_chunk(out, idx, chunk)
                chunk, idx = [], idx + 1
        if chunk:
            write_chunk(out, idx, chunk)
            idx += 1
    rows.sort(key=lambda r: r[0])  # stable: an address's translations keep their order (the image's first)
    write_extra(out, extra_texts)
    table = ['#include "tc_rt.h"', '#include "sat.h"', ""]
    table += [f"u32 {r[1]}(u32 a0, u32 a1, u32 a2, u32 a3);" for r in rows]
    gw = [r for r in rows if r[4]]
    if gw:  # the guard words of each guarded function: the kit picks among an address's translations by them
        table += ["", "static const u32 sat_guard_words[][4] = {"]
        table += ["    {" + ", ".join(f"0x{x:08x}u" for x in r[4]) + "}," for r in gw]
        table += ["};"]
    if sigs:  # more words of a function's own file, where another file at its address starts it alike (tell_apart)
        table += [""] + [f"const u32 {n}[] = {{{len(w)}u, " + ", ".join(f"0x{a:08x}u, 0x{v:08x}u" for a, v in w) + "};"
                         for n, w in sorted(sigs.items())]
    gi = {id(r): i for i, r in enumerate(gw)}
    table += ["", "const SatFn sat_fns[] = {"]
    table += [f"    {{0x{r[0]:08x}u, {r[1]}, {r[2]}u" + (f", sat_guard_words[{gi[id(r)]}]" if r[4] else "")
              + (f", {r[5]}" if r[5] else (", 0" if r[6] else "")) + (", 1" if r[6] else "") + "}," for r in rows]
    table += ["};", f"const int sat_nfns = {len(rows)};", ""]
    (out / "sat_table.c").write_text("\n".join(table), encoding="utf-8")
    hdr = [
        "/* generated by gen_saturn.py from game.json: this game's constants for the Saturn kit */",
        f"#define SAT_IMAGE_BASE 0x{int(cfg['image_base'], 0):08x}u",
        f"#define SAT_GAME_NAME {json.dumps(cfg.get('name', 'Saturn game'))}",
        f"#define SAT_IMAGE_DEFAULT {json.dumps(cfg['image'])}",
        f"#define SAT_ENTRY_FN 0x{int(cfg['entry'], 0):08x}u",
        f"#define SAT_ENTRY_SP 0x{int(cfg['entry_sp'], 0):08x}u",
        f"#define SAT_ENTRY_GBR 0x{int(cfg.get('entry_gbr', cfg['entry_sp']), 0):08x}u",
        f"#define SAT_FRAME_HZ {int(cfg.get('frame_hz', 50))}u",
        f"#define SAT_NSOUND_CLEAR {len(cfg.get('sound_clear', []))}",
        "static const unsigned sat_sound_clear[] = {" + "".join(f"0x{int(x, 0):x}u, " for x in cfg.get("sound_clear", [])) + "0};",
    ]
    if cfg.get("product"):  # the disc header's product number (console_sat.c refuses another game's disc)
        hdr.append(f"#define SAT_PRODUCT {json.dumps(cfg['product'].ljust(10))}")
    if cfg.get("boot_dir"):  # the folder of the program the image starts at: the boot ROM's hand-over (sat_cd.c)
        hdr.append(f"#define SAT_BOOT_DIR {json.dumps(cfg['boot_dir'].strip('/'))}")
    hdr += gen_saturn_image.image_h(cfg)  # the code image made from the disc, and --fallback's default (a launcher's run)
    if cfg.get("slave_sp"):  # the slave SH-2's stack top: the game loads it from its own memory, which the translated slave program does not run
        hdr.append(f"#define SAT_SLAVE_SP 0x{int(cfg['slave_sp'], 0):08x}u")
    hdr += pad_h(cfg)
    sm = cfg.get("smpc_intback")  # the SMPC's INTBACK peripheral report as the hardware gives it (sat_smpc.c); absent: the older one
    if sm not in (None, False, "hardware"):
        sys.exit(f"game.json smpc_intback: {sm!r} is not \"hardware\" or false")
    if sm:
        hdr.append("#define SAT_SMPC_HARDWARE 1")
    if cfg.get("sound_cpu"):  # the 68000 runs the game's own sound driver (sat_scsp.c); the stand-ins below are then unused
        hdr.append("#define SAT_SOUND_CPU 1")
        if cfg.get("sound_thread", True):  # the frame's sound on a worker beside the next tick, exact by joins (sat_scsp.c)
            hdr.append("#define SAT_SOUND_THREAD 1")
    ws = cfg.get("widescreen")
    if ws:  # the picture composed wider in play runs (sat_wide.c); "rbg0": only pictures that show RBG0 (3D), not 2D screens
        if ws not in (True, "rbg0"):
            sys.exit(f"game.json widescreen: {ws!r} is not true or \"rbg0\"")
        hdr.append(f"#define SAT_WIDESCREEN {1 if ws is True else 2}")
    v2 = cfg.get("vdp2")
    if v2 not in (None, "soft", "gpu", "resolution"):
        sys.exit(f"game.json vdp2: {v2!r} is not \"soft\", \"gpu\" or \"resolution\"")
    if v2 == "gpu":  # VDP2's planes composed on the GPU by default (sat_v2p.c, --vdp2); soft until the game's proofs pass
        hdr.append("#define SAT_VDP2_GPU 1")
    if v2 == "resolution":  # a play run's planes on the GPU, sampled at the picture's size, while High Resolution is on (sat_v2s.c)
        hdr.append("#define SAT_VDP2_RES 1")
    v1 = cfg.get("vdp1")
    if v1 not in (None, "soft", "gpu"):
        sys.exit(f"game.json vdp1: {v1!r} is not \"soft\" or \"gpu\"")
    if v1 == "gpu":  # a play run's VDP1 on the GPU at the High Resolution picture's size while that is on (sat_v1g.c)
        hdr.append("#define SAT_VDP1_GPU 1")
    wc = cfg.get("wide_cull")
    if wc:  # SGL's work area and the functions that read its window: the culling widened with the picture (sat_wide.c)
        hdr += [f"#define SAT_WIDE_SGL 0x{int(wc['sgl'], 0):08x}u",
                "#define SAT_WIDE_CULL_AT {" + ", ".join(f"0x{int(x, 0):08x}u" for x in wc["at"]) + "}"]
    gs = cfg.get("ground_shadows")
    if gs:  # the game's floor-shadow quads, drawn before the rest of VDP1's list in play runs (sat_vdp1_list.c)
        hdr += [f"#define SAT_GROUND_SHADOW_PMOD 0x{int(gs['pmod'], 0):04x}u", f"#define SAT_GROUND_SHADOW_SRCA 0x{int(gs['srca'], 0):04x}u"]
    ss = cfg.get("sound_stream")
    if ss:  # the 68K driver's stream-progress report (sat_scsp.c): off when the game names none
        hdr += [
            "#define SAT_SOUND_STREAM 1",
            f"#define SAT_SS_START_ADDR 0x{int(ss['start_addr'], 0):x}u",
            f"#define SAT_SS_START_CMD 0x{int(ss['start_cmd'], 0):x}u",
            f"#define SAT_SS_STATUS_ADDR 0x{int(ss['status_addr'], 0):x}u",
            f"#define SAT_SS_STATUS_N {int(ss['status_count'])}u",
            f"#define SAT_SS_STATUS_STEP {int(ss.get('status_step', 1))}u",
            f"#define SAT_SS_BLOCK {int(ss['block'])}u",
            f"#define SAT_SS_RATE {int(ss['rate'])}u",
        ]
    hdr += twin_stick_h(cfg.get("twin_stick"))
    hdr += auto_load_h(cfg.get("auto_load"))
    hdr += movie_h(cfg.get("movie"))
    hdr += netplay_h(cfg.get("netplay"))
    hdr += team_fight_h(cfg.get("team_fight"))
    hdr += gen_saturn_level.level_edit_h(cfg.get("level_edit"), pathlib.Path(a.game).resolve().parent, step_c)
    hdr += gen_saturn_menus.menus_h(cfg)  # menus and menu_panel
    hdr += gen_saturn_heads.heads_h(cfg)  # new head types (sat_heads.c)
    hdr.append("")
    (out / "sat_game.h").write_text("\n".join(hdr), encoding="utf-8")
    (out / "sat_part_data.h").write_text(gen_saturn_heads.part_choice_h(cfg.get("part_choice")), encoding="utf-8")
    game_dir = pathlib.Path(a.game).resolve().parent  # scene_dump.json sits beside game.json; without it the dump has the kit's fields only
    (out / "scene_map.c").write_text(scene_map.scene_map_c({"dir": game_dir}, "", "", header=""), encoding="utf-8")
    (out / "sat_chunks.txt").write_text("\n".join(f"txchunk_{i:02d}.c" for i in range(idx)) + "\n", encoding="utf-8")
    print(f"{len(rows)} functions, {idx} chunks, {sum(1 for r in rows if r[3])} with a computed frame"
          + (f", {novl} of them in {len(overlays)} overlay(s)" if overlays else "")
          + (f", {len(sigs)} told apart from code alike at their start" if sigs else "")
          + (f", wait_loops: {sum(r['taken'] for r in waits)} of {len(waits)} candidate loops taken" if native else ""))


PAD_BUTTONS = ("A", "B", "C", "X", "Y", "Z", "L", "R")  # the Saturn buttons a game's confirm and cancel can be


def pad_h(cfg):
    """sat_game.h's lines for the Saturn pad on the host's (sat_input.c): "controller": "saturn" (the layout), and "confirm"
    and "cancel", the game's own buttons that move on and back out (AutoOnboard's menu probe finds them), which the kit puts
    on the host's A and B (keyboard Z and X), the buttons they displace taking the host buttons confirm and cancel had."""
    hdr = []
    ctl = cfg.get("controller")  # the Saturn pad's layout on the host's pad (sat_input.c)
    if ctl not in (None, False, "saturn"):
        sys.exit(f"game.json controller: {ctl!r} is not \"saturn\" or false")
    if ctl:
        hdr.append("#define SAT_CONTROLLER_SATURN 1")
    for key in ("confirm", "cancel"):
        b = cfg.get(key)
        if b is None:
            continue
        if b not in PAD_BUTTONS:
            sys.exit(f"game.json {key}: {b!r} is not one of {' '.join(PAD_BUTTONS)}")
        hdr.append(f"#define SAT_{key.upper()} {json.dumps(b)}")
    if cfg.get("confirm") is not None and cfg.get("confirm") == cfg.get("cancel"):
        sys.exit(f"game.json confirm and cancel are both {cfg['confirm']!r}")
    return hdr


def twin_stick_h(ts):
    """game.json twin_stick, the right stick turning in the game's fights (port/base/pad_twin.c), as the PortTwinStick
    sat_game.h gives: {"fight": a function the game runs only in a fight, "turn": [left, right], "strafe": [left, right]},
    the buttons by the console's action names."""
    if not ts:
        return []
    names = [json.dumps(n) for n in list(ts["turn"]) + list(ts["strafe"])]
    if len(names) != 4:
        sys.exit("gen_saturn: twin_stick turn and strafe each take two buttons, left then right")
    return [f"#define SAT_TWIN_STICK {{0x{int(ts['fight'], 0):08x}u, {{{names[0]}, {names[1]}}}, {{{names[2]}, {names[3]}}}}}"]
def netplay_h(np):
    """game.json netplay, online play for two (port/saturn/sat_net.c): {"pad": the game's pad the other player takes (1, the
    second, is the only one so far), "delay": frames of input delay (default 3), "hash_every": frames between desync checks
    (default 50), "port": the UDP port a host waits on (default 29720), "test_byte": a work-RAM address --net-test-desync
    flips}. Absent: the build has no online play."""
    if not np:
        return []
    if int(np.get("pad", 1)) != 1:
        sys.exit("gen_saturn: netplay pad: only 1 (the second pad) is supported")
    return ["#define SAT_NETPLAY 1", f"#define SAT_NET_DELAY {int(np.get('delay', 3))}",
            f"#define SAT_NET_HASH_EVERY {int(np.get('hash_every', 50))}", f"#define SAT_NET_PORT {int(np.get('port', 29720))}",
            f"#define SAT_NET_TEST_BYTE 0x{int(str(np.get('test_byte', '0')), 0):08x}u"] + gen_saturn_menus.net_menu_h(np)


def team_fight_h(tf):
    """game.json team_fight, a four-robot fight played two against two (port/saturn/sat_team.c), as the SAT_TEAM_FIGHT
    initialiser: the game's addresses and sizes in the order sat_team.c's TeamGame lists them. Keys: count (the robots in
    the fight, a word) and mode (the four-robot flag, a byte); flags [address, step, CPU byte, out byte] (each robot's
    flag bytes); pos [address, step] (x, y, z, 16.16); energy [address, robot step, full]; the functions control,
    pad_read, brain, setup, camera, hud, frames and sides [two]; gate [count address, after, or-flag address] (when the
    game takes a pad at all); bars {map, line, first_line, cells, table, cell_add, max, tables [side A, side B]}; ringout
    [the function that tests for robots out of the ring, the flag a ring-out sets to end the fight]; names {setup (the
    fight's HUD set-up, which draws two names), draw (the name routine: name, x, y, 0, a fifth argument 1), records (each
    robot's record number, halfwords), name (the first record's name), record (a record's size), map (the text map), x,
    len (the longest name)}; shared_camera {view (the per-view camera, view number), mode (each view's camera mode,
    halfwords), pair (the mode that frames robots 0 and 1 side-on), span (its two points apart, 16ths of the group's radius),
    warning (the ring-edge sign for a view's robot, view number), height (the game's camera height, 16.16, larger is
    higher), lift (added to it while the shared camera runs, 16ths of the camera's distance), near (its least half span,
    whole units)}."""
    if not tf:
        return []
    def a(v):
        return f"0x{int(str(v), 0):08x}u"
    fl, pos, en, gate, b, nm = tf["flags"], tf["pos"], tf["energy"], tf["gate"], tf["bars"], tf["names"]
    sc = tf["shared_camera"]
    if len(tf["sides"]) != 2 or len(b["tables"]) != 2:
        sys.exit("gen_saturn: team_fight sides and bars tables each take two")
    vals = [tf["count"], tf["mode"], fl[0], fl[1], fl[2], fl[3], pos[0], pos[1], en[0], en[1], en[2], tf["control"], tf["pad_read"],
            gate[0], gate[1], gate[2], tf["brain"], tf["setup"], tf["camera"], tf["hud"], tf["frames"], tf["sides"][0], tf["sides"][1],
            b["map"], b["line"], b["first_line"], b["cells"], b["table"], b["cell_add"], b["max"], b["tables"][0], b["tables"][1], tf["ringout"][0], tf["ringout"][1],
            nm["setup"], nm["draw"], nm["records"], nm["name"], nm["record"], nm["map"], nm["x"], nm["len"],
            sc["view"], sc["mode"], sc["pair"], sc["span"], sc["warning"], sc["height"], sc["lift"], sc["near"]]
    return ["#define SAT_TEAM_FIGHT {" + ", ".join(a(v) for v in vals[:21]) + ", {" + a(vals[21]) + ", " + a(vals[22]) + "}, "
            + ", ".join(a(v) for v in vals[23:30]) + ", {" + a(vals[30]) + ", " + a(vals[31]) + "}, " + ", ".join(a(v) for v in vals[32:]) + "}"]


def movie_h(mv):
    """game.json movie, the native movie player (port/saturn/sat_movie.c): {"call": the game's movie routine, "name_arg": the
    argument (0..3) holding the file's name, "skip_after_arg": the one holding how many pictures pass before START skips
    (absent: at once), "skipped": what the routine returns when skipped (0 when played out), "screen": [w, h] the screen
    the picture is centred in (absent: the last composed picture's), "open_blanks": the original's blanks from the call to
    the file's first read, "close_blanks": from the picture that took a skip to the return, "reset_call": the game's routine
    the original calls on A+B+C+START at that picture}."""
    if not mv:
        return []
    out = [f"#define SAT_MOVIE_FN 0x{int(mv['call'], 0):08x}u", f"#define SAT_MOVIE_NAME_ARG {int(mv.get('name_arg', 0))}",
           f"#define SAT_MOVIE_SKIPPED 0x{int(mv.get('skipped', -1)) & 0xffffffff:08x}u"]
    if "skip_after_arg" in mv:
        out.append(f"#define SAT_MOVIE_SKIP_AFTER_ARG {int(mv['skip_after_arg'])}")
    if "screen" in mv:
        out += [f"#define SAT_MOVIE_SCREEN_W {int(mv['screen'][0])}u", f"#define SAT_MOVIE_SCREEN_H {int(mv['screen'][1])}u"]
    for key in ("open_blanks", "close_blanks"):
        if key in mv:
            out.append(f"#define SAT_MOVIE_{key.upper()} {int(mv[key])}u")
    if "reset_call" in mv:
        out.append(f"#define SAT_MOVIE_RESET_CALL 0x{int(mv['reset_call'], 0):08x}u")
    return out + gen_saturn_menus.logos_h(mv)


def step_c(st):
    """one AutoLoadStep initialiser (port/base/autoload.h) from {"enter" or "leave", "press", "poke", "call"}"""
    fn, leave = (st["leave"], 1) if "leave" in st else (st["enter"], 0)
    poke = st.get("poke", [0, 0])
    press = json.dumps(st["press"]) if st.get("press") else "NULL"
    call = st.get("call", [0, 0])
    return (f"{{0x{int(fn, 0):08x}u, {leave}, {press}, 0x{int(str(poke[0]), 0):08x}u, {int(str(poke[1]), 0)}u, "
            f"0x{int(str(call[0]), 0):08x}u, {int(str(call[1]), 0)}u}}")


def auto_load_h(al):
    """game.json auto_load, the game's own load path driven at boot when its save file is there (port/base/autoload.c,
    port/saturn/sat_bup.c), as the defines sat_game.h gives: the file's 11-character name and one AutoLoadStep per step,
    {"enter" or "leave": function, "press": button or "UP+A", "poke": [address, 16-bit value], "call": [function,
    argument]}: a step with call runs the game's own function once when it ends (its poke is set only for the call)."""
    if not al:
        return []
    name = al["file"]
    if len(name) != 11:
        sys.exit(f"gen_saturn: auto_load file {name!r} is not the 11 characters a backup file name has")
    steps = [step_c(st) for st in al["steps"]]
    return [f"#define SAT_AUTO_LOAD_FILE {json.dumps(name)}", "#define SAT_AUTO_LOAD_STEPS {" + ", ".join(steps) + "}"]


if __name__ == "__main__":
    main()
