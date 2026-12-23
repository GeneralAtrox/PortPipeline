"""gen_xbox.py's compile settings for the kit's own files (here for its 400-line cap)."""
import hashlib
import os
import re

# Kit files built /O2 (with /fp:strict like the rest): the vertex conversion's loop, 45 ms of a Too Human gameplay frame at /O1 (2026-11-14). The
# rest of the kit stays at the judge's /O1 (docs/RUNTIME_TARGET.md)
# The draw path (kit code, not translated C) too: 2026-11-15; and the code every guest call, wait, import and page write goes through: 2026-12-23
O2_FILES = {"xb_vconv.c", "xb_d3d.c", "xb_gpu.c", "tc_ppc.c", "xb_call.c", "xb_mem.c", "xb_state.c", "xb_flow.c", "xb_wait.c", "xb_imports.c",
            "xb_main.c"}


# XB_GEN_OPT=O2: a translated file above this many bytes keeps /O1. MSVC's /O2 time grows faster than a function's size, and a
# translated file is one function (Too Human's largest is 2.2 MB of C)
GEN_O2_MAX = 64 * 1024
# The same for a function of the game's hot list (games/<game>/hot.txt: the addresses that hold most of the sampler's time), few enough to wait for
HOT_O2_MAX = 512 * 1024
LOOP = re.compile(r"\b(?:do|while\s*\([^{};]*\)|for\s*\([^{}]*?;[^{}]*?;[^{}]*?\))\s*\{")
LOAD = re.compile(r"\brd(?:16|32|64|f32|f64)r?\(")
ORDERS = re.compile(r"\b(?:tc_\w+|xb_\w+|xv_st\w*|wr\w+|rd8)\(")   # a call, a store, a barrier or a volatile load: the compiler loads again after it


def _closed(text, at, pair):
    """The index after the bracket that closes the one before AT."""
    depth = 1
    while depth and at < len(text):
        depth += {pair[0]: 1, pair[1]: -1}.get(text[at], 0)
        at += 1
    return at


def polls(text):
    """Whether translated C has a loop that may wait for another thread's store through a plain load: no call, store or barrier in it, and a load
    from an address the loop does not change. /O2 may keep such a load in a register, so the function stays at /O1. The game's compiler moves
    an unchanging load out of a loop with no store, so one left inside was volatile there."""
    spans = []
    for m in LOOP.finditer(text):
        end = _closed(text, m.end(), "{}")
        tail = re.compile(r"\s*while\s*\(").match(text, end)
        if tail and text.startswith("0)", tail.end()):   # do { } while (0): a block the translator breaks out of, not a loop
            continue
        spans.append((m.start(), _closed(text, tail.end(), "()") if tail else end))
    labels = {m[1]: m.start() for m in re.finditer(r"\b(L\w*|loc_\w+)\s*:(?!:)", text)}
    spans += [(labels[m[1]], m.end()) for m in re.finditer(r"\bgoto\s+(\w+)\s*;", text) if labels.get(m[1], m.start()) < m.start()]
    for start, end in spans:
        body = text[start:end]
        if ORDERS.search(body):
            continue
        changed = set(re.findall(r"\b(\w+)\s*(?:[-+*/|&^]|<<|>>)?=(?!=)", body)) | set(re.findall(r"\b(\w+)(?:\+\+|--)", body))
        for m in LOAD.finditer(body):
            if not changed & set(re.findall(r"\b[a-z]\w*", body[m.end():_closed(body, m.end(), "()")])):
                return True
    return False


def hot_list(game):
    """The stems of the game folder's hot.txt, one address a line."""
    path = game / "hot.txt"
    return {f"fn_{a}" for a in path.read_text(encoding="ascii").split()} if path.exists() else set()


def gen_setting():
    """How translated code is compiled: no /GS stack cookies unless XB_GEN_GS=1 (its host locals are vectors and call
    arguments indexed by constants; guest buffers are in guest memory, which a cookie does not guard), /O1 unless
    XB_GEN_OPT=O2 (an experiment: its loops poll guest memory through plain loads, which /O2 may keep in a register)."""
    return ("/GS" if os.environ.get("XB_GEN_GS") == "1" else "/GS-",
            "/O2" if os.environ.get("XB_GEN_OPT", "").strip("/").upper() == "O2" else "/O1")


def fence_flags():
    """XB_LWSYNC_FENCE=1: lwsync as a locked instruction again (tc_rt.h)"""
    return ["/DTC_LWSYNC_FENCE"] if os.environ.get("XB_LWSYNC_FENCE") == "1" else []


def runtime_signature(headers):
    """Identify the inline guest memory operations, and the flags above, compiled into each translated unit."""
    parts = [p.read_bytes() for p in headers] + [" ".join((*gen_setting(), *fence_flags())).encode("ascii")]
    return hashlib.sha256(b"\0".join(parts)).hexdigest()


def translated(source):
    """A generated function, from gen/ or the nativiser's copy of it."""
    return source.name.startswith("fn_") and (source.parent.name == "gen" or source.parent.parent.name == "nativised")


def compile_groups(flags, stale, native, manifest, hot=frozenset()):
    """The compiler calls STALE needs: (flags, response file, sources), one a set of flags and one a native override. HOT: the game's hot list,
    /O2 with /Ob3 unless XB_GEN_HOT=0."""
    if os.environ.get("XB_GEN_HOT") == "0":
        hot = frozenset()
    def flags_for(source):
        if not translated(source):
            return ["/O2" if f == "/O1" and source.name in O2_FILES else f for f in flags]
        cookies, opt = gen_setting()
        opt, more = opt if source.stat().st_size <= GEN_O2_MAX else "/O1", []
        if source.stem in hot and source.stat().st_size <= HOT_O2_MAX and not polls(source.read_text(encoding="utf-8")):
            opt, more = "/O2", ["/Ob3"]
        return [opt if f == "/O1" else f for f in flags] + more + ([cookies] if cookies == "/GS-" else [])

    groups = {}
    for source in stale:
        if source not in native:
            groups.setdefault(tuple(flags_for(source)), []).append(source)
    calls = [(list(fl), f"cl_{n}.rsp" if n else "cl.rsp", part) for n, (fl, part) in enumerate(groups.items())]
    return calls + [(flags_for(s) + native_defines(s.stem, manifest), f"cl_{s.stem}.rsp", [s]) for s in stale if s in native]


def prof_flags():
    """A profile build (XB_PROF_NOINLINE=1): xb_d3d.c's helpers not inlined"""
    return ["/DXB_PROF_NOINLINE"] if os.environ.get("XB_PROF_NOINLINE") == "1" else []


def native_defines(stem, manifest):
    """Keep the translated body available to a game override as fn_ADDR_tx."""
    flags = [f"/D{stem}={stem}_tx"]
    addr = stem.removeprefix("fn_")
    entry = manifest.get(addr) if isinstance(manifest, dict) else None
    # The generated indirect thunk calls fn_ADDR in the same translation unit,
    # so the rename above sends indirect calls straight to the translation.
    # Games that supply their own thunk must also rename the generated one.
    if isinstance(entry, dict) and entry.get("thunk"):
        flags.append(f"/Dxg_{addr}=xg_{addr}_tx")
    return flags
