"""gen_xbox.py's compile settings for the kit's own files (here for its 400-line cap)."""
import hashlib
import os

# Kit files built /O2 (with /fp:strict like the rest): the vertex conversion's loop, 45 ms of a Too Human gameplay frame at /O1 (2026-11-14). The
# rest of the kit stays at the judge's /O1 (docs/RUNTIME_TARGET.md)
O2_FILES = {"xb_vconv.c", "xb_d3d.c", "xb_gpu.c"}   # the draw path (kit code, not translated C) too: 2026-11-15


def runtime_signature(headers):
    """Identify the inline guest memory operations compiled into each translated unit."""
    return hashlib.sha256(b"\0".join(p.read_bytes() for p in headers)).hexdigest()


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
