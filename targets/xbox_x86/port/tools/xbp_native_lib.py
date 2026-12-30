"""Native answers for matched, pure XDK library routines (gen_xbox_x86.py --native-lib off|on|check; game.json
"native_lib"). Runs last, on the final translated units.

Which routines: a row of the game's lib/xdk_functions.tsv in a math family (D3DX8, XGRAPHC, LIBCMT) whose match is
confident (not "ambiguous"), whose translation is "ok", and whose bytes, with every absolute image address masked,
hash to a body in xbp_native_lib.json: a library body seen and proven before. A body another XDK version compiled
differently hashes differently and stays translated until it is learned (`learn`, below) and proven by the check
build. Of those, only a leaf whose translated text uses nothing but registers, guest memory, backward jumps and the
x87 forms xbp_nx_ops.h answers: no call, trap, port, SSE or compare.

How: the unit's own final text is compiled twice. xb_tx_ADDR is the translation unchanged; xb_nx_ADDR is the same
text with every x87 instruction answered in host double (xbp_nx.h says when that is exact) and every guest write
logged, so a case it cannot answer rolls back and the translation answers instead. xb_fn_ADDR tries the native
answer first once it has measured both: the first calls of each path are timed and the faster is kept (xbp_nx.c),
so a routine whose body is too small to repay the native entry stays translated. Call bookkeeping happens at the call site, so every counter and hook stays as it was.
off returns the sources unchanged and adds no runtime file. check runs both on every call (xbp_nx.c); XBP_NATIVE_LIB
=native skips the measuring."""
import argparse
import hashlib
import json
import pathlib
import re

FAMILIES = ("D3DX8", "XGRAPHC", "LIBCMT")
CONFIDENT = ("unique", "resolved-by-calls", "resolved-by-order")
MODES = {"off": 0, "on": 1, "check": 2}
KNOWN = pathlib.Path(__file__).with_name("xbp_native_lib.json")
X87 = "fld32|fld64|fldst|fldc|fild|fst32|fst64|fstst|fist|fop_st|fop_m32|fop_m64|fpop|ffree|fxch|fchs|fabs"
SUBS = [
    (re.compile(r"\bxbp_m(rd|wr)(8|16|32)\(xbp_m_, "), r"nx_\1\2(xnx_, "),
    (re.compile(r"\bxbp_(rd|wr)(8|16|32)\("), r"nx_\1\2(xnx_, "),
    (re.compile(r"(?<![\w>.])(rd|wr)(8|16|32)\("), r"nx_\1\2(xnx_, "),
    (re.compile(r"\bXB_RD64\("), "nx_rd64(xnx_, "),
    (re.compile(r"\bxb_(%s)\(c\b" % X87), r"nx_\1(xnx_"),
    (re.compile(r"\bxbp_binary_store\(c, "), "nx_binary_store(xnx_, "),
    (re.compile(r"\bXB_TICK\(\)"), "NX_TICK()"),
]
ALLOWED = {"if", "while", "for", "switch", "sizeof", "return", "XB_ENTER", "XB_SAVE_G", "XB_SAVE", "NX_TICK",
           "xbp_mimg8", "xbp_mimg16", "xbp_mimg32", "xb_par", "xb_bsf", "xb_bsr"}
CALL = re.compile(r"\b([A-Za-z_]\w*)\s*\(")
FUNC = re.compile(r"^void xb_fn_([0-9a-f]{8})\(XbCpu \*c\)\n\{\n", re.M)


def parse(v):
    if v not in MODES:
        raise argparse.ArgumentTypeError("native-lib is off, on or check")
    return v


def rows(tsv):
    out = []
    for line in tsv.read_text(encoding="utf-8").splitlines()[1:]:
        f = line.split("\t")
        if len(f) >= 6 and f[0]:
            out.append({"addr": int(f[0], 16), "name": f[1], "library": f[2].split(":")[0], "object": f[3],
                        "length": int(f[4] or 0), "confidence": f[5]})
    return out


def body_hash(image, info, addr, length):
    """SHA-256 of the routine's bytes with every dword that points into the image masked, at any offset."""
    base, end = info["base"], info["base"] + info["image_size"]
    if length <= 0 or addr < base or addr + length > min(end, base + len(image)):
        raise ValueError(f"invalid XDK body range at 0x{addr:08x}")
    b = bytearray(image[addr - base:addr - base + length])
    mask = set()
    for o in range(max(0, len(b) - 3)):
        if base <= int.from_bytes(b[o:o + 4], "little") < end:
            mask.update(range(o, o + 4))
    for o in mask:
        b[o] = 0xAA
    return hashlib.sha256(bytes(b)).hexdigest()


def native_text(text):
    """The nx copy of a unit's function body, or (None, why)."""
    for pat, rep in SUBS:
        text = pat.sub(rep, text)
    bad = sorted({n for n in CALL.findall(text) if not n.startswith("nx_") and n not in ALLOWED})
    if bad:
        return None, bad
    if not re.search(r"\bnx_(?:%s|binary_store)\(" % X87, text):
        return None, ["no x87 work: the native copy would only add its guards"]
    text = text.replace("u8 *const xbp_m_ = xbp_mem;", "u8 *const xbp_m_ = xbp_mem;\n    (void)xbp_m_;", 1)
    return text, []


def cstr(s):
    return '"' + s[:80].replace("\\", "\\\\").replace('"', '\\"') + '"'


def rewrite(text, addr, name, mode):
    """The unit with xb_fn_ADDR split into the translation, the native answer and the wrapper; or (None, why)."""
    defs = FUNC.findall(text)
    if defs != [f"{addr:08x}"]:
        return None, ["unit holds %d functions" % len(defs)]
    m = FUNC.search(text)
    head, body = text[:m.start()], text[m.end():].rstrip()
    if not body.endswith("}"):
        return None, ["unit does not end its function"]
    body = body[:-1].rstrip("\n") + "\n"
    nx, why = native_text(body)
    if nx is None:
        return None, why
    a = f"{addr:08x}"
    # Registers stay in XB_ENTER locals until the speculative x87 state
    # commits. No register snapshot or restore is needed on failure.
    save = ""
    if "c->" in nx or "return" in nx:
        return None, ["unbuffered CPU access"]
    if "XB_ENTER" in nx or "XB_SAVE" in nx:
        save = "XB_SAVE(c);"
        if nx.count("XB_SAVE") != 1 or not nx.rstrip().endswith(save):
            return None, ["not a single commit point"]
        nx = nx.rstrip().removesuffix(save) + ";\n"
    tick = int("NX_TICK()" in nx)
    return (f'{head}#include "xbp_nx.h"\n\n'
            f"static void xb_tx_{a}(XbCpu *c)\n{{\n{body}}}\n\n"
            f"/* {a}: the same text, answered natively (xbp_native_lib.py) */\n"
            f"static int xb_nx_{a}(XbCpu *c, XbpNxStat *snx_, Nx *xnx_)\n{{\n"
            f"    snx_->calls++;\n"
            f"    if (!nx_begin(xnx_, c, {tick}u)) goto nx_abort;\n    {{\n{nx}"
            f"    if (!xbp_nx_end(xnx_, c)) goto nx_abort;\n    {save}\n    }}\n"
            f"    snx_->native++;\n    return 1;\nnx_abort:\n"
            f"    xbp_nx_abort(xnx_);\n    snx_->why[xnx_->bad]++;\n    return 0;\n}}\n\n"
            f"void xb_fn_{a}(XbCpu *c)\n{{\n"
            f"    static XbpNxStat s = {{.addr = 0x{a}u, .name = {cstr(name)}}};\n    Nx x;\n"
            f"    if (s.pick == NX_PICK_NATIVE) {{\n        if (!xb_nx_{a}(c, &s, &x)) xb_tx_{a}(c);\n        return;\n    }}\n"
            f"    if (s.pick == NX_PICK_TX) {{\n        xb_tx_{a}(c);\n        return;\n    }}\n"
            f"    xbp_nx_slow(c, &s, &x, xb_nx_{a}, xb_tx_{a}, {MODES[mode]});\n}}\n"), []


def survey(tx_c, ws, game, known, *, reserved=(), evidence=None, transform=None):
    """Every candidate row with its verdict: the selected units' new text, and counts for the report."""
    info = json.loads((ws / "image.json").read_text(encoding="utf-8"))
    image = (ws / "image.bin").read_bytes()
    units = {s.stem: s for s in tx_c}
    out, stats, refusals = {}, {}, {}
    seen = set()
    for r in rows(game / "lib" / "xdk_functions.tsv"):
        if r["library"] not in FAMILIES:
            continue
        st = stats.setdefault(r["library"], {"matched": 0, "confident": 0, "translated": 0, "known": 0, "native": 0})
        st["matched"] += 1
        if not r["confidence"].startswith(CONFIDENT) or "|" in r["name"]:
            continue
        st["confident"] += 1
        pc = r["addr"]
        if pc in seen:
            raise ValueError(f"duplicate XDK PC 0x{pc:08x}")
        seen.add(pc)
        unit = units.get(f"{pc:08x}")
        if not unit and pc not in reserved:
            continue
        h = body_hash(image, info, pc, r["length"])
        record = known.get(h) if known is not None else None
        hit = record and all(record[k] == r[k] for k in ("name", "library", "length"))
        if pc in reserved and (hit or known is None):
            raise ValueError(f"XDK collision with native_c or protected site at 0x{pc:08x}")
        if not unit:
            continue
        st["translated"] += 1
        if known is not None and not hit and evidence is None:
            continue
        text = unit.read_text(encoding="utf-8")
        new, why = rewrite(transform(text, unit) if transform else text, pc, r["name"], "on")
        if evidence is not None and (hit or new is not None):
            evidence.append(dict(r, addr=f"{pc:08x}", hash=h, known=bool(hit), eligible=new is not None, why=why))
        r.update(hash=h, unit=unit, eligible=new is not None, why=why)
        if known is not None and not hit:
            continue
        st["known"] += 1
        if new is None:
            for w in why:
                refusals[w] = refusals.get(w, 0) + 1
            continue
        st["native"] += 1
        out[r["addr"]] = r
    return out, stats, refusals


def sources(tx_c, ws, game, out, mode, report=None, *, reserved=()):
    if mode == "off" or not game:
        return tx_c
    known = json.loads(KNOWN.read_text(encoding="utf-8"))["bodies"] if KNOWN.exists() else {}
    picked, stats, refusals = survey(tx_c, ws, game, known, reserved=reserved)
    out.mkdir(parents=True, exist_ok=True)
    result = []
    for s in tx_c:
        r = picked.get(int(s.stem, 16)) if re.fullmatch("[0-9a-f]{8}", s.stem) else None
        if not r:
            result.append(s)
            continue
        text, _ = rewrite(s.read_text(encoding="utf-8"), r["addr"], r["name"], mode)
        p = out / s.name
        if not p.exists() or p.read_text(encoding="utf-8") != text:
            p.write_text(text, encoding="utf-8")
        result.append(p)
    summary = {"mode": mode, "hook_count": 0, "patch_count": 0, "families": stats, "refused_by_helper": refusals,
               "native": [{"addr": f"{a:08x}", "name": r["name"], "library": r["library"]}
                          for a, r in sorted(picked.items())]}
    (report or out / "native_lib.json").write_text(json.dumps(summary, indent=1), encoding="utf-8")
    print("native library answers: " + ", ".join(f"{k} {v['native']}/{v['matched']}" for k, v in stats.items()))
    return result


def learn(args):
    """Stage candidates separately. Only a check build can qualify new signatures."""
    ws, game = pathlib.Path(args.ws), pathlib.Path(args.game_dir)
    units = sorted(pathlib.Path(args.units).glob("*.c"))
    known = json.loads(KNOWN.read_text(encoding="utf-8"))["bodies"]
    info = json.loads((ws / "image.json").read_text(encoding="utf-8"))
    from xbp_native_c import NativeC, manifest
    config = game / "game.json"
    guard = NativeC(None, "off", None, None)
    if config.is_file():
        guard.configured_sites(json.loads(config.read_text(encoding="utf-8-sig")))
    reserved = guard.hook_sites
    if args.protected:
        reserved.update(int(pc, 16) for pc in json.loads(args.protected.read_text(encoding="utf-8")))
    package = args.manifest or game / "native_c/manifest.json"
    if args.manifest or package.exists():
        spec = manifest.load(package, binary_sha256=info["xbe_sha256"], check_sources=False)
        reserved.update(manifest.address(pc)[0] for pc in spec["functions"])
    evidence = []
    transform = None
    if args.raw:
        import xbp_x87_block
        status = json.loads((args.units.parent / "translate.json").read_text(encoding="utf-8"))["rows"]
        units = [p for p in units if status.get(p.stem, {}).get("status") == "ok"]

        def transform(text, unit):
            return xbp_x87_block.optimize(text) if unit.stat().st_size <= xbp_x87_block.INLINE_LIMIT else text

    picked, stats, refusals = survey(units, ws, game, known, reserved=reserved, evidence=evidence, transform=transform)
    candidates = [r for r in evidence if not r["known"]]
    for r in candidates:
        if r["hash"] in known:
            raise ValueError(f"conflicting proven signature at {r['addr']}")
        if int(r["addr"], 16) in reserved:
            raise ValueError(f"learn collision at {r['addr']}")
    summary = dict(title=info["title"], xbe_sha256=info["xbe_sha256"], known_bodies=len(known),
                   families=stats, refused_by_helper=refusals, native=len(picked), candidates=len(candidates),
                   protected=len(reserved), hook_count=0, patch_count=0)
    if args.report.resolve() == KNOWN.resolve() or (args.report.exists() and args.report.samefile(KNOWN)):
        raise ValueError("learn cannot overwrite proven signatures")
    args.report.write_text(json.dumps(dict(summary, signatures=evidence), sort_keys=True) + "\n", encoding="utf-8")
    print(json.dumps(summary, indent=1))


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("cmd", choices=["learn"])
    ap.add_argument("--ws", required=True)
    ap.add_argument("--game-dir", required=True)
    ap.add_argument("--units", required=True, type=pathlib.Path, help="final translated units or tx/c with --raw")
    ap.add_argument("--raw", action="store_true", help="apply the default build optimizations in memory")
    ap.add_argument("--manifest", type=pathlib.Path, help="external native_c manifest")
    ap.add_argument("--protected", type=pathlib.Path, help="JSON list of reserved hex PCs")
    ap.add_argument("--report", required=True, type=pathlib.Path, help="separate evidence file, never the proven DB")
    learn(ap.parse_args())
