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

--nativise on|off|PASS[,PASS]: the Saturn nativiser's passes (targets/saturn_sh2/tools/nativise.py), run on the units just
written. On by default; off is the plain translation, the answer key for an A/B run and the input nativise.py --gen takes.
"""
import argparse
from collections import Counter
import json
import pathlib
import re
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
sys.path.insert(1, str(pathlib.Path(__file__).resolve().parents[2] / "targets" / "saturn_sh2" / "tools"))
import nativise  # noqa: E402  (--nativise: the passes on the units written here)
import sat_native_c  # noqa: E402
import scene_map  # noqa: E402
from gen_saturn_headers import write_headers  # noqa: E402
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
    sat_native_c.options(ap)
    ap.add_argument("--zero-hook", action="store_true", help="a game with no native_c package: build without the call hooks and report the zero counts")
    ap.add_argument("--nativise", type=nativise.parse_passes, default="on", help="on (default), off, or a comma-separated pass list")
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
    ovlfns = [functions(d) for _, d, _ in overlays]
    try:
        pkg = sat_native_c.load(a, whole, guards, overlays, allfns)
        header = sat_native_c.zero_hook(whole) if a.zero_hook and not pkg else []
    except (OSError, ValueError) as exc:
        ap.error(f"native_c: {exc}")
    entries = pkg.entries if pkg else {}
    # A flat row without guard words would always win a shared address.
    shared = set()
    for (tag, _, img), tx in zip(overlays, ovlfns):
        for pc, key in entries:
            if key == tag and pc not in tx:
                ap.error(f"native_c: no translation for {pc:08x}@{tag}")
        shared.update(x for x in allfns.keys() & tx.keys() if guard_words(x, [img])
                      and ((x, None) in entries or (x, tag) in entries))
    boot_rows = {x for x in shared if not guard_words(x, guards)}
    srcs = [(b, dt, [x for x in sorted(allfns) if guard_words(x, [(b, dt)])]) for b, dt in guards]
    if boot_rows:
        if any(not guard_words(x, [pkg.boot]) for x in boot_rows):
            ap.error("native_c: need boot image guard bytes for shared overlay addresses")
        srcs.append((*pkg.boot, sorted(boot_rows)))
    overlay_start = len(srcs)
    srcs += [(img[0], img[1], [x for x in sorted(tx) if guard_words(x, [img])]) for (_, _, img), tx in zip(overlays, ovlfns)]
    apart = tell_apart(srcs) if len(srcs) > 1 else {}
    sigs = {}  # a row's sat_sig_ok name: its words

    def sig_for(src, addr, tag):
        words = apart.get((src, addr))
        if not words:
            return None
        name = f"sat_sig_{addr:08x}_{tag}"
        if pkg:
            name += f"_{src}"  # an overlay tag may itself be IMG
        sigs[name] = words
        return name

    def prepare(addr, p, ovl=False, claimed=False):
        """(the function's text for the kit, its frame bound, computed). ovl: an overlay row (ovl_calls); the vblank_waits
        and main_loops rewrites name the image's code and are not applied to it."""
        text = p.read_text(encoding="utf-8")
        body = ENTRY_SP.sub("r15 = sat_entry_sp;", text, count=1)
        text = body.replace('#include "tc_rt.h"\n', "")
        text = WRAP_SP.sub("body(sat_entry_sp,", text)
        for h in HELPERS:
            text = text.replace(h, "")
        fb, computed = frame_bound(text.replace("r15 = sat_entry_sp;", ""))
        if claimed:  # preserve the source frame bound for interrupts and saved frames
            return None, fb, computed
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
        entry = entries.get((addr, None))
        text, fb, computed = prepare(addr, p, claimed=bool(entry))
        active = guards + [pkg.boot] if addr in boot_rows else guards
        src = next((i for i, g in enumerate(active) if guard_words(addr, [g])), None)
        sig = sig_for(src, addr, "IMG") if src is not None else None
        name = entry["symbol"] if entry else f"fn_{addr:08x}"
        rows.append(sat_native_c.Row(addr, name, fb, computed, guard_words(addr, active), sig, False, entry))
        if entry:
            continue
        text = guard(text, addr, active, sig)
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
        for addr, p in sorted(ovlfns[k].items()):
            words = guard_words(addr, [img])
            if words is None:
                continue  # not inside the file: nothing to tell its code from another's
            entry = entries.get((addr, tag))
            text, fb, computed = prepare(addr, p, ovl=True, claimed=bool(entry))
            sig = sig_for(overlay_start + k, addr, tag)
            name = entry["symbol"] if entry else f"fn_{addr:08x}_{tag}"
            rows.append(sat_native_c.Row(addr, name, fb, computed, words, sig, True, entry))
            novl += 1
            if entry:
                continue
            chunk.append(tagged(guard(text, addr, [img], sig), addr, tag))
            if len(chunk) == CHUNK:
                write_chunk(out, idx, chunk)
                chunk, idx = [], idx + 1
        if chunk:
            write_chunk(out, idx, chunk)
            idx += 1
    if pkg:
        try:
            sat_native_c.check_residency(rows, sigs)
        except ValueError as exc:
            ap.error(f"native_c: {exc}")
    rows.sort(key=lambda r: r.addr)  # stable: an address's translations keep their order (the image's first)
    write_extra(out, extra_texts)
    table = ['#include "tc_rt.h"', '#include "sat.h"', ""]
    table += [r.declaration() for r in rows]
    gw = [r for r in rows if r.guard]
    if gw:  # the guard words of each guarded function: the kit picks among an address's translations by them
        table += ["", "static const u32 sat_guard_words[][4] = {"]
        table += ["    {" + ", ".join(f"0x{x:08x}u" for x in r.guard) + "}," for r in gw]
        table += ["};"]
    if sigs:  # more words of a function's own file, where another file at its address starts it alike (tell_apart)
        table += [""] + [f"const u32 {n}[] = {{{len(w)}u, " + ", ".join(f"0x{a:08x}u, 0x{v:08x}u" for a, v in w) + "};"
                         for n, w in sorted(sigs.items())]
    indices = iter(range(len(gw)))
    table += ["", "const SatFn sat_fns[] = {"]
    table += [r.initializer(next(indices) if r.guard else None) for r in rows]
    table += ["};", f"const int sat_nfns = {len(rows)};", ""]
    (out / "sat_table.c").write_text("\n".join(table), encoding="utf-8")
    if not pkg:
        (out / sat_native_c.META).unlink(missing_ok=True)
    write_headers(cfg, a.game, out, pkg.header(out, cfg) if pkg else header)
    game_dir = pathlib.Path(a.game).resolve().parent  # scene_dump.json sits beside game.json; without it the dump has the kit's fields only
    (out / "scene_map.c").write_text(scene_map.scene_map_c({"dir": game_dir}, "", "", header=""), encoding="utf-8")
    (out / "sat_chunks.txt").write_text("\n".join(f"txchunk_{i:02d}.c" for i in range(idx)) + "\n", encoding="utf-8")
    counts = Counter()
    nativise.clear(out)
    if a.nativise:
        waited = nativiser_wait.TRANSFORM in native  # game.json's wait_loops has transformed the wait loops already
        try:
            counts = nativise.run(out, tuple(p for p in a.nativise if not (waited and p == "wait_poll")), waited)
        except ValueError as exc:
            ap.error(f"nativise: {exc}")
    print(f"{len(rows)} functions, {idx} chunks, {sum(1 for r in rows if r.computed)} with a computed frame"
          + (f", {novl} of them in {len(overlays)} overlay(s)" if overlays else "")
          + (f", {len(sigs)} told apart from code alike at their start" if sigs else "")
          + (f", wait_loops: {sum(r['taken'] for r in waits)} of {len(waits)} candidate loops taken" if native else "")
          + "; nativise " + (", ".join(f"{p} {counts[p]}" for p in a.nativise) or "off"))


if __name__ == "__main__":
    main()
