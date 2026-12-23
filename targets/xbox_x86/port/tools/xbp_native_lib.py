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
    tick = int("NX_TICK()" in nx)
    return (f'{head}#include "xbp_nx.h"\n\n'
            f"static void xb_tx_{a}(XbCpu *c)\n{{\n{body}}}\n\n"
            f"/* {a}: the same text, answered natively (xbp_native_lib.py) */\n"
            f"static int xb_nx_{a}(XbCpu *c, XbpNxStat *snx_, Nx *xnx_)\n{{\n"
            f"    snx_->calls++;\n    memcpy(xnx_->sv, &c->eax, sizeof xnx_->sv);\n"
            f"    if (!nx_begin(xnx_, c, {tick}u)) goto nx_abort;\n    {{\n{nx}"
            f"    if (!xbp_nx_end(xnx_, c)) goto nx_abort;\n    }}\n"
            f"    snx_->native++;\n    return 1;\nnx_abort:\n"
            f"    memcpy(&c->eax, xnx_->sv, sizeof xnx_->sv);\n"
            f"    xbp_nx_abort(xnx_);\n    snx_->why[xnx_->bad]++;\n    return 0;\n}}\n\n"
            f"void xb_fn_{a}(XbCpu *c)\n{{\n"
            f"    static XbpNxStat s = {{0x{a}u, 0, {cstr(name)}}};\n    Nx x;\n"
            f"    if (s.pick == NX_PICK_NATIVE) {{\n        if (!xb_nx_{a}(c, &s, &x)) xb_tx_{a}(c);\n        return;\n    }}\n"
            f"    if (s.pick == NX_PICK_TX) {{\n        xb_tx_{a}(c);\n        return;\n    }}\n"
            f"    xbp_nx_slow(c, &s, &x, xb_nx_{a}, xb_tx_{a}, {MODES[mode]});\n}}\n"), []


def survey(tx_c, ws, game, known):
    """Every candidate row with its verdict: the selected units' new text, and counts for the report."""
    info = json.loads((ws / "image.json").read_text(encoding="utf-8"))
    image = (ws / "image.bin").read_bytes()
    units = {s.stem: s for s in tx_c}
    out, stats, refusals = {}, {}, {}
    for r in rows(game / "lib" / "xdk_functions.tsv"):
        if r["library"] not in FAMILIES:
            continue
        st = stats.setdefault(r["library"], {"matched": 0, "confident": 0, "translated": 0, "known": 0, "native": 0})
        st["matched"] += 1
        if not r["confidence"].startswith(CONFIDENT) or "|" in r["name"]:
            continue
        st["confident"] += 1
        unit = units.get(f"{r['addr']:08x}")
        if not unit:
            continue
        st["translated"] += 1
        h = body_hash(image, info, r["addr"], r["length"])
        new, why = rewrite(unit.read_text(encoding="utf-8"), r["addr"], r["name"], "on")
        r.update(hash=h, unit=unit, eligible=new is not None, why=why)
        if known is not None and h not in known:
            continue
        st["known"] += 1
        if new is None:
            for w in why:
                refusals[w] = refusals.get(w, 0) + 1
            continue
        st["native"] += 1
        out[r["addr"]] = r
    return out, stats, refusals


def sources(tx_c, ws, game, out, mode, report=None):
    if mode == "off" or not game:
        return tx_c
    known = json.loads(KNOWN.read_text(encoding="utf-8"))["bodies"] if KNOWN.exists() else {}
    picked, stats, refusals = survey(tx_c, ws, game, known)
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
    summary = {"mode": mode, "families": stats, "refused_by_helper": refusals,
               "native": [{"addr": f"{a:08x}", "name": r["name"], "library": r["library"]}
                          for a, r in sorted(picked.items())]}
    (report or out / "native_lib.json").write_text(json.dumps(summary, indent=1), encoding="utf-8")
    print("native library answers: " + ", ".join(f"{k} {v['native']}/{v['matched']}" for k, v in stats.items()))
    return result


def learn(args):
    """Record the eligible, confidently matched bodies of one game as known (the check build then proves them)."""
    ws, game = pathlib.Path(args.ws), pathlib.Path(args.game_dir)
    units = sorted(pathlib.Path(args.units).glob("*.c"))
    picked, stats, refusals = survey(units, ws, game, None)
    data = json.loads(KNOWN.read_text(encoding="utf-8")) if KNOWN.exists() else {"bodies": {}}
    title = json.loads((ws / "image.json").read_text(encoding="utf-8")).get("title", "")
    for r in picked.values():
        b = data["bodies"].setdefault(r["hash"], {"name": r["name"], "library": r["library"], "object": r["object"],
                                                  "length": r["length"], "seen_in": []})
        if title not in b["seen_in"]:
            b["seen_in"].append(title)
    KNOWN.write_text(json.dumps(data, indent=1, sort_keys=True) + "\n", encoding="utf-8")
    print(json.dumps({"families": stats, "refused_by_helper": dict(sorted(refusals.items(), key=lambda kv: -kv[1])[:25]),
                      "known_bodies": len(data["bodies"])}, indent=1))


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("cmd", choices=["learn"])
    ap.add_argument("--ws", required=True)
    ap.add_argument("--game-dir", required=True)
    ap.add_argument("--units", required=True, help="the final translated units (the build's opt folder)")
    learn(ap.parse_args())
