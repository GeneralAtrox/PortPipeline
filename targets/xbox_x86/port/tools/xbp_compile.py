"""Compile pool for the xbox_x86 build: every stale unit compiled with all cores busy and no batch barrier.

Nearest existing: gen_xbox_x86.py's old loop, one `cl /MP` call per batch of 400 or 1500 units. Each batch waited for
its slowest unit, so a two-minute /O2 unit left most cores idle at every batch end, and a batch of the largest units
could outlast its time limit. Measured on NHL Hitz 2003 (2026-12-20, 24 threads): the clean build's first 400-unit /O2
batch took 744 s at join4 e7fe5f33, with 4 of 24 compilers still running near its end. No other compile pool exists;
core/paths.run_bounded (bounded run, tree kill) and core/admit (real available memory) are reused.

Flags are unchanged apart from /MP, so every object is the same code as before. Units are grouped in chunks of small
files (one cl process each); a unit of BIG bytes or more compiles alone. The costliest chunks start first, a chunk
starts only while real available memory stays above the machine's kept buffer plus its reserve, and each chunk is
bounded by --unit-timeout seconds (TIMEOUT_S by default).
"""
import hashlib
import json
import re
import sys
import threading
import time
from concurrent.futures import ThreadPoolExecutor

CHUNK_BYTES = 256 * 1024
CHUNK_FILES = 48
BIG = 64 * 1024
# Reserve per chunk, MB: measured /O2 peaks were 0.27 to 0.92 GB for 140 to 160 KB units (2026-12-20).
RESERVE_MB = {True: 1536, False: 512}
TIMEOUT_S = 3000


def chunks(batches):
    """[(cost, [sources], options)], costliest first; /O2 units count double."""
    out = []
    for files, options in batches:
        weight = 2 if "/O2" in options else 1
        cur, size = [], 0
        for f in sorted(files, key=lambda s: -s.stat().st_size):
            n = f.stat().st_size
            if n >= BIG:
                out.append((n * weight, [f], options))
                continue
            cur.append(f)
            size += n
            if size >= CHUNK_BYTES or len(cur) >= CHUNK_FILES:
                out.append((size * weight, cur, options))
                cur, size = [], 0
        if cur:
            out.append((size * weight, cur, options))
    return sorted(out, key=lambda c: -c[0])


def tx_flags_digest(common_flags, header_paths, extra_flags=()):
    """SHA-256 of compiler flags and translated-unit header contents that affect non-base .obj output."""
    h = hashlib.sha256()
    h.update(json.dumps({"common": list(common_flags), "extra": list(extra_flags)}, separators=(",", ":")).encode("utf-8"))
    for p in sorted(header_paths, key=lambda x: x.name):
        h.update(f"\nH:{p.name}\n".encode("utf-8"))
        h.update(p.read_bytes())
    return h.hexdigest()


def check_tx_flags(stamp_path, obj_dir, digest, sources, optimized=False):
    """Migrate unmarked legacy objects only on the default path. Never assume they contain LLVM bitcode."""
    if not stamp_path.exists() and not (optimized or stamp_path.with_name("xbp_pgo.json").exists()):
        stamp_path.write_text(digest + "\n", encoding="ascii")
        return False
    if stamp_path.exists() and stamp_path.read_text(encoding="utf-8", errors="replace").strip() == digest:
        return False
    for s in sources:
        (obj_dir / (s.stem + ".obj")).unlink(missing_ok=True)
    stamp_path.write_text(digest + "\n", encoding="ascii")
    return True


def guest_compiler(mode, env, checked=False):
    if mode == "msvc" or (mode == "auto" and checked):
        return None
    from core import toolcfg
    clang = toolcfg.guest_clang(env)
    if not clang and mode == "clang-cl":
        sys.exit("clang-cl.exe not found for --guest-compiler clang-cl")
    return clang


CLANG_FLAGS = ["/Ob3", "/GS-", "-mavx2", "-mfma", "/clang:-fno-strict-aliasing", "/clang:-ffp-contract=off"]


def run(cl, flags, batches, variant, cwd, env, jobs, total, write_response, clang=None, guest=(), native=(),
        unit_timeout=TIMEOUT_S):
    """Compile batches [(sources, options)]; returns the compiler warnings. Exits on the first failed chunk."""
    from core import admit, paths
    import os
    flags = [f for f in flags if not str(f).startswith("/MP")]
    work = chunks([b for b in batches if b[0]])
    rsp_dir = variant / "cl_rsp"
    rsp_dir.mkdir(exist_ok=True)
    for old in rsp_dir.glob("*.rsp"):
        old.unlink()
    lock, t0 = threading.Lock(), time.time()
    state = {"done": 0, "running": 0, "failed": None, "shown": 0.0, "warns": []}
    total_mb, _ = admit.memory()
    keep = admit.keep_mb(total_mb) if total_mb else 0

    def admit_chunk(need):
        while True:
            with lock:
                if state["failed"]:
                    return False
                _, avail = admit.memory()
                if state["running"] == 0 or avail is None or avail - need >= keep:
                    state["running"] += 1
                    return True
            time.sleep(1.0)

    def one(item):
        k, (cost, sources, options) = item
        if not admit_chunk(RESERVE_MB[len(sources) == 1 and sources[0].stat().st_size >= BIG]):
            return
        rsp = rsp_dir / f"{k:05d}.rsp"
        use_llvm = clang and (sources[0] in guest or sources[0] in native)
        opts = [*options, *CLANG_FLAGS] if use_llvm else options
        write_response(rsp, [*flags, *opts, *sources])
        rc, log, reason = paths.run_bounded([clang if use_llvm else cl, f"@{rsp}"], unit_timeout, cwd=cwd, env=env)
        with lock:
            state["running"] -= 1
            state["warns"] += [ln for ln in log.splitlines() if re.search(r"warning C\d+|warning: .*profile", ln, re.I)]
            with (variant / "build.log").open("a", encoding="utf-8") as f:
                f.write(log)
            if rc != 0 or reason:
                errs = [ln for ln in log.splitlines() if re.search(r"error C\d+|fatal error", ln)]
                state["failed"] = state["failed"] or ("compile failed: " + (reason or "") + "\n" +
                                                      "\n".join(errs[:25] or log.splitlines()[-20:]))
                return
            state["done"] += len(sources)
            now = time.time()
            if now - state["shown"] >= 30 or state["done"] == total:
                state["shown"] = now
                print(f"  compiled {state['done']}/{total} ({now - t0:.0f} s)", flush=True)

    with ThreadPoolExecutor(max_workers=jobs or os.cpu_count() or 8) as pool:
        list(pool.map(one, enumerate(work)))
    if state["failed"]:
        sys.exit(state["failed"])
    return state["warns"]
