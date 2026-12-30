"""The wide view's model and sprite culls inside an SDK function (game.json wide_cull "sdk", Dreamcast, translator C).

Sega's Ninja library drops a model, or a sprite placed in the 3D scene, outside its 2D clip rectangle, four floats L,
T, R, B that are the 640x480 screen in a game that sets no other. In a wider frame those past the old edges go missing.
Other SDK functions read the same rectangle, for the 2D and TA clips among them, so it is never written: each of the
named function's own reads of L and R becomes one that returns the visible frame's edge (runtime/dc_wide_clip.c). T and
B stay as they are. At 4:3 the read returns the guest's word, so the function computes what it did.

A function is found by its code, never by an address: the relocation-masked fingerprint of dc_sdk_signatures.py (every
instruction and constant, and which pool words name the same thing) and the distances its own module fixes between the
things it names. An SDK name can stand for several functions (its static halves). None, a second one, or one that
matches in part stops the build, and so does a match that is not translator C in the build, or a read that is not where
the signature says it is.

The judged file is never edited: the function's wrapper includes a copy in the build folder (tx_wide/ADDR.c). It runs
before move_tables, so the copy's addresses move with the rest.

Nearest existing: wide_cull.py - wraps a listed function and grows a W, H, X, Y viewport in guest RAM for the call; here the
rectangle is L, T, R, B, belongs to other readers too, and the function is known by its SDK code.
"""
import hashlib
import re

from dc_sdk_signatures import fingerprint
from move_tables import INSN
from overlay_slots import COMMENT
from tx_sqfast import INCLUDE

LEFT, RIGHT = "nj_clip_left", "nj_clip_right"
HEADER = '#include "tc_rt.h"'
LOAD = re.compile(r"\bf?mov\S*\s+@")  # a load in a comment's instruction text
PRELUDE = """
/* tools/dc_wide_sdk.py: the clip rectangle's L and R as the visible frame's edges (runtime/dc_wide_clip.c). The word
 * stays an integer to the last step: a float returned by a real call would lose a signalling NaN's bits. */
u32 port_dc_wide_left(u32 left, u32 right_at);
u32 port_dc_wide_right(u32 right, u32 left_at);
static __forceinline f32 nj_clip_left(u32 at)
{
    union { u32 u; f32 f; } edge;
    edge.u = port_dc_wide_left(rd32(at), at + 8u);
    return edge.f;
}
static __forceinline f32 nj_clip_right(u32 at)
{
    union { u32 u; f32 f; } edge;
    edge.u = port_dc_wide_right(rd32(at), at - 8u);
    return edge.f;
}
"""

# SDK name -> the signatures of its functions that read the rectangle; the ones after the first lie at "after" from it, as
# in their object file. bytes: the extent with its pools; gaps: the half-open non-code ranges in it; prologue: its
# register saves, which find the candidates; code, digest: SHA-256 of the instructions alone, and dc_sdk_signatures'
# fingerprint; module: {slot: offset} of the pool words that name one block of the module's own data; callees: {slot:
# offset from the function} of its module's static functions; reads: (offset, helper) of each read of L or R.
SDK = {
    # Ninja njModel_ (Katana R9 and R10.1 hold the same function). Two culls use the rectangle: the bounding sphere's
    # test, and a copy handed to the vertex functions, whose AND of the vertices' clip flags drops the model.
    "njCalcModel": ({
        "bytes": 782,
        "gaps": ((82, 118), (426, 474), (730, 782)),
        "prologue": "e62fd62fc62fb62fa62ffbff",
        "code": "49b4795896d32ab7a435664fed739d4569f3c62ccfec037f10cd18f8be4f3c43",
        "digest": "fa46485760cf7b0f85a626115ab6835f1d480463e94399e25e4d57b4d5df501c",
        "module": {7: 0x04, 4: 0x10, 26: 0x14, 2: 0x18, 6: 0x1c, 28: 0x20, 27: 0x24},
        "callees": {16: -0xb62, 17: -0xa46, 18: -0x936, 19: -0x836, 20: -0x746, 21: -0x67a, 22: -0x512, 23: -0x3b6,
                    24: -0x26e, 25: -0x132},
        "reads": ((0x106, LEFT), (0x114, RIGHT), (0x216, LEFT), (0x21e, RIGHT)),
    },),
    # Ninja njModelF_ (R9 and R10.1 hold the same function): the model cull of njFastDrawModel and njFastDrawObject, the
    # same two tests as njCalcModel's. module: njGlobal_'s variables, from __nj_screen_; __nj_2d_clip_ is at 0x1c.
    "njFastCalcModel": ({
        "bytes": 662,
        "gaps": ((88, 130), (406, 450), (624, 662)),
        "prologue": "e62fd62fc62fb62fa62ffbff",
        "code": "c396a25653cb3178c9fdb225e1126aa281fa25943ca0b27440b9235e9dc763eb",
        "digest": "a69bc3c7fe6833f6a1fb4ea31bf57b2e3745ead86cc31830d4b184fd3cf7f815",
        "module": {1: 0x00, 2: 0x14, 11: 0x1c, 12: 0x2c, 13: 0x30, 7: 0x34, 8: 0x38, 10: 0x48, 0: 0x68, 14: 0x70},
        "callees": {16: -0x64a, 17: -0x55e, 18: -0x47e, 19: -0x3ae, 20: -0x26a, 21: -0x132},
        "reads": ((0x10e, LEFT), (0x11e, RIGHT), (0x1d4, LEFT), (0x1da, RIGHT)),
    },),
    # Ninja njCnkModelClip_ (R9 and R10.1 hold the same function): the bounding sphere's test of the chunk models (njCnk*).
    # Its callers skip the model when it returns 1.
    "njCnkModelClip": ({
        "bytes": 160,
        "gaps": ((134, 160),),
        "prologue": "087449f449f549f69df7fdf5",
        "code": "d62122a2cb4b136df481a6a4ab9792b9450d7e0983b17fb9099969e9237228c3",
        "digest": "2f601c2f2edd91ae9bd036156926d2190b1bec721f847a2e186e46194b81f9a4",
        "module": {2: 0x00, 5: 0x1c, 1: 0x2c, 0: 0x30, 3: 0x34, 4: 0x38},
        "callees": {},
        "reads": ((0x4a, RIGHT), (0x58, LEFT)),
    },),
    # Ninja njSprite_ (R9 and R10.1 hold the same functions): the two static functions njDrawSprite3D draws with, the plain
    # one and the NJD_SPRITE_SCALE one. Each drops a sprite whose four corners are past one edge, and reads the rectangle
    # for nothing else. module: njGlobal_'s variables, from __nj_screen_; __nj_2d_clip_ is at 0x1c.
    "njDrawSprite3D": ({
        "bytes": 658,
        "gaps": ((196, 208), (326, 340), (498, 520)),
        "prologue": "fbffebffdbffcbff962f862f2369f368",
        "code": "79c42305dc4b933ffe2c856ddd32e1eade7fe4a847ecb9d8ef340d2b3cf8a264",
        "digest": "eb55b0509dd64f1b13ccecb205188106db90ca0658f342be98b69827f4859c07",
        "module": {2: 0x00, 5: 0x1c, 1: 0x2c, 0: 0x30, 3: 0x34, 4: 0x38},
        "callees": {},
        "reads": ((0x18e, LEFT), (0x192, RIGHT)),
    }, {
        "after": 0x29c,
        "bytes": 822,
        "gaps": ((226, 232), (374, 384), (556, 580), (706, 716)),
        "prologue": "fbffebffdbffcbff962f862f2369f368",
        "code": "0e4056e37fa31a78d1f298ad0da6ce19fc35299db49e89f263ed45d29b2ddf74",
        "digest": "a0ce4f841169f674d0d468f92bdc90775232348b5565c7a9370f20e40f04126a",
        "module": {2: 0x00, 5: 0x1c, 1: 0x2c, 0: 0x30, 3: 0x34, 4: 0x38},
        "callees": {6: 0x33c},
        "reads": ((0x1ca, LEFT), (0x1ce, RIGHT)),
    }),
}


def config(names, err):
    """game.json wide_cull "sdk": the checked list of SDK functions, sorted."""
    if not isinstance(names, list) or not names or any(n not in SDK for n in names) or len(set(names)) != len(names):
        raise err(f'game.json wide_cull "sdk": a list of SDK functions the kit can widen ({", ".join(sorted(SDK))})')
    return sorted(names)


def code_digest(img, pc, sig):
    """SHA-256 of the instructions alone: what a near miss shares with the function."""
    h = hashlib.sha256()
    for at in range(0, sig["bytes"], 2):
        if not any(lo <= at < hi for lo, hi in sig["gaps"]):
            h.update(img.u16(pc + at).to_bytes(2, "little"))
    return h.hexdigest()


def layout_faults(pc, slots, sig):
    """What the function names that is not where its module puts it."""
    bases = {slots[i] - offset for i, offset in sig["module"].items()}
    bad = [] if len(bases) == 1 else ["its module's data is not one block"]
    return bad + [f"callee {slots[i]:08x} is not at {offset:+#x}" for i, offset in sig["callees"].items()
                  if slots[i] != pc + offset]


def candidates(img, sig):
    """[(address, None or why it is not the function)] of everything in the image with the function's instructions."""
    found, at = [], -1
    prologue = bytes.fromhex(sig["prologue"])
    while (at := img.data.find(prologue, at + 1)) >= 0:
        pc = img.base_address + at
        if at & 1 or not img.in_image(pc, sig["bytes"]):
            continue
        got = fingerprint(img, pc, sig["bytes"], sig["gaps"])
        if got and got[0] == sig["digest"]:
            found.append((pc, "; ".join(layout_faults(pc, got[1], sig)) or None))
        elif code_digest(img, pc, sig) == sig["code"]:
            found.append((pc, "its constants or the things it names differ"))
    return found


def find(img, name):
    """[(address in 8 hex digits, signature)] of the SDK name's functions in the game's image; SystemExit unless there is
    exactly one of each, where the object file puts it."""
    found = []
    for sig in SDK[name]:
        got = candidates(img, sig)
        if len(got) != 1 or got[0][1]:
            what = ", ".join(f"{pc:08x} ({why or 'matches'})" for pc, why in got) or "nothing in the image has its code"
            raise SystemExit(f"wide_cull sdk {name}: not exactly one full match: {what}")
        addr = f"{got[0][0]:08x}"
        if found and got[0][0] != int(found[0][0], 16) + sig["after"]:
            raise SystemExit(f"wide_cull sdk {name}: {addr} is not at {sig['after']:+#x} from {found[0][0]}")
        if addr not in img.functions:
            raise SystemExit(f"wide_cull sdk {name}: {addr} is no function of the workspace's catalog")
        found.append((addr, sig))
    return found


def read_part(parts, first):
    """The index of the code that holds the read whose comment is just before parts[first], or None. The translator writes
    "fr3 = rdf32(...)" there, or folds the read into the statement of an instruction after it: then only comments lie
    between, and the read is the one load they name."""
    n = first
    while not parts[n].strip() and n + 2 < len(parts):
        n += 2
    loads = sum(len(LOAD.findall(c)) for c in parts[first - 1:n:2])
    ok = parts[n].count("rdf32(") == 1 and loads == 1 and (n > first or parts[n].count(" = rdf32(") == 1)
    return n if ok else None


def rewrite_text(text, func, reads):
    """text (translator C) with the reads of L and R at their instructions going through the helpers."""
    if text.count(HEADER) != 1 or LEFT in text:
        raise SystemExit(f"wide_cull sdk: {func}: not a translated file as the translator writes it")
    parts = COMMENT.split(text)
    after = {}  # instruction -> the index of the code after its comment
    for i in range(1, len(parts), 2):
        for insn in INSN.findall(parts[i]):
            after.setdefault(insn, []).append(i + 1)
    for offset, helper in reads:
        insn = f"{int(func, 16) + offset:08x}"
        at = after.get(insn, [])
        n = read_part(parts, at[0]) if len(at) == 1 else None
        if n is None:
            raise SystemExit(f"wide_cull sdk: {func}@{insn}: not one float read there")
        parts[n] = parts[n].replace("rdf32(", helper + "(")
    return "".join(parts).replace(HEADER, HEADER + PRELUDE)


def image(decomp):
    """The workspace's image and catalog (core/xmatch.Image), with the address its data starts at."""
    from dc_sdk_exact import matcher
    xmatch = matcher().xmatch
    img = xmatch.Image(decomp)
    img.base_address = xmatch.IMAGE_BASE
    return img


def apply(tx_texts, out, write_if_changed, names, img, used):
    """Points the wrapper of each named SDK function in {addr: text} at its rewritten copy. used: the functions the
    build takes from translator C. Returns {SDK name: its addresses}."""
    done = {}
    for name in names:
        for func, sig in find(img, name):
            m = INCLUDE.search(tx_texts.get(func, "")) if func in used else None
            if not m:
                raise SystemExit(f"wide_cull sdk {name}: {func} is not translator C in this build, so its cull cannot be widened")
            with open(m.group(1), encoding="utf-8") as f:
                text = f.read()
            copy = out / "tx_wide" / f"{func}.c"
            copy.parent.mkdir(parents=True, exist_ok=True)
            write_if_changed(copy, rewrite_text(text, func, sig["reads"]))
            tx_texts[func] = tx_texts[func][:m.start(1)] + copy.as_posix() + tx_texts[func][m.end(1):]
            done.setdefault(name, []).append(func)
    return done
