"""gen_xbox.py's compile settings for the kit's own files (here for its 400-line cap)."""
import hashlib
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

import xb_check_units

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "port/tools"))
from guest_llvm import LLVM, build_options, hot_list, llvm_build  # noqa: E402,F401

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


CHECK_HEADER = Path(__file__).resolve().parents[1] / "runtime/xb_check_resv.h"
HOT_HEADER = Path(__file__).resolve().parents[1] / "runtime/xb_hot.h"


def gen_setting():
    """How translated code is compiled: no /GS stack cookies unless XB_GEN_GS=1 (its host locals are vectors and call
    arguments indexed by constants; guest buffers are in guest memory, which a cookie does not guard), /O1 unless
    XB_GEN_OPT=O2 (an experiment: its loops poll guest memory through plain loads, which /O2 may keep in a register)."""
    return ("/GS" if os.environ.get("XB_GEN_GS") == "1" else "/GS-",
            "/O2" if os.environ.get("XB_GEN_OPT", "").strip("/").upper() == "O2" else "/O1")


def fence_flags():
    """XB_LWSYNC_FENCE=1: lwsync as a locked instruction again (tc_rt.h)"""
    return ["/DTC_LWSYNC_FENCE"] if os.environ.get("XB_LWSYNC_FENCE") == "1" else []


def check_units():
    """XB_CHECK_UNITS=1: a check build (its own --out folder). Units that can hold a serial run's turn in a call-free loop are found by
    xb_check_units.py and compiled with runtime/xb_check_resv.h. Play builds leave it unset and are unchanged."""
    return os.environ.get("XB_CHECK_UNITS") == "1"


CLANG_FLAGS = ("/O2", "/clang:-mavx2", "/clang:-mfma", "/clang:-fno-strict-aliasing", "/clang:-ffp-contract=off")


def guest_compiler(request, env, pgo="off"):
    """Leave checked builds, explicit /O1 and automatic PGO to MSVC."""
    if request == "msvc" or (request == "auto" and
            (check_units() or os.getenv("XB_GEN_OPT", "").strip("/").upper() == "O1" or pgo != "off")):
        return None
    from core import toolcfg
    path = toolcfg.guest_clang(env)
    if not path:
        print("guest compiler: clang-cl unavailable, using MSVC", flush=True)
    else:
        print(f"guest compiler: {path} (AVX2/FMA), MSVC /O1 for polling loops", flush=True)
    return path


def validate_options(ap, args):
    if args.pgo == "off" and args.pgo_profile:
        ap.error("--pgo-profile requires --pgo gen or use")
    if args.pgo != "off" or args.thin_lto == "on":
        if args.cmd not in ("build", "bringup"):
            ap.error("PGO and ThinLTO are build and bringup options")
        if args.thin_lto == "on" and args.guest_compiler != "clang-cl":
            ap.error("ThinLTO requires --guest-compiler clang-cl")
    if args.guest_compiler == "clang-cl" and args.pgo == "use" and (not args.pgo_profile or not args.pgo_profile.is_file()):
        ap.error("--pgo use requires --pgo-profile pointing to merged llvm-profdata output")


def guest_build(request, env, out, pgo="off", profile=None, thin="off"):
    clang = guest_compiler(request, env, pgo)
    if pgo == "off" or request == "clang-cl" or thin != "off":
        return clang, llvm_build(clang, env, pgo, profile, thin)
    pgd = (profile or out / "xbox_run.pgd").resolve()
    if pgd.suffix.lower() != ".pgd" or pgd.is_dir():
        raise SystemExit("MSVC PGO requires a .pgd file (use --guest-compiler clang-cl for LLVM profiles)")
    runtime = digest = ""
    if pgo == "gen":
        path = next((v for k, v in env.items() if k.upper() == "PATH"), "")
        cl = shutil.which("cl.exe", path=path)
        runtime = str(Path(cl).with_name("pgort140.dll")) if cl else ""
        if not Path(runtime).is_file():
            raise SystemExit("MSVC --pgo gen requires pgort140.dll on the VS PATH")
    else:
        if not pgd.is_file():
            raise SystemExit(f"MSVC --pgo use requires {pgd}")
        with pgd.open("rb") as f:
            digest = hashlib.file_digest(f, "sha256").hexdigest()
    link = ("/LTCG", f"/{pgo.upper()}PROFILE:PGD={pgd}")
    return None, LLVM(flags=("/GL",), digest=digest, msvc_link=link, pgort=runtime)


def link_command(cl, llvm, exe, objs, libs):
    """Keep /link outside cl's response file. LLD consumes COFF and LLVM bitcode directly."""
    rsp = exe.parent / "link.rsp"
    link = [f"/MAP:{exe.with_suffix('.map')}", "/LARGEADDRESSAWARE", "/STACK:67108864"]
    if llvm.linker:
        args = ["/nologo", f"/out:{exe}", *link, *objs, *libs]
        if llvm.runtime:
            args += [f"/libpath:{Path(llvm.runtime).parent}", llvm.runtime]
        cmd = [llvm.linker, f"@{rsp}"]
    else:
        args = ["/nologo", f"/Fe{exe}", *objs, *libs]
        cmd = [cl, f"@{rsp}", "/link", *link, *llvm.msvc_link]
    rsp.write_text("\n".join(subprocess.list2cmdline([str(a)]) for a in args), encoding="utf-8")
    return cmd


def runtime_signature(headers, clang=None, llvm=LLVM(), hot=(), occupied=()):
    """Identify the inline guest memory operations, and the flags above, compiled into each translated unit."""
    parts = [p.read_bytes() for p in headers] + [" ".join((*gen_setting(), *fence_flags())).encode("ascii")]
    parts.append(repr(sorted(occupied)).encode("ascii"))  # adding or retiring an owner changes generated inputs
    if check_units():
        parts.append(b"check units" + CHECK_HEADER.read_bytes())
    if clang:
        parts.append(f"{clang} {os.stat(clang).st_mtime_ns} {CLANG_FLAGS}".encode("utf-8"))
    if llvm.linker or llvm.msvc_link:
        parts.append(repr(llvm).encode("utf-8"))
        parts.extend(str(os.stat(p).st_mtime_ns).encode() for p in (llvm.linker, llvm.runtime) if p)
    if hot:
        layout = HOT_HEADER.read_bytes() if os.environ.get("XB_HOT_LAYOUT") != "0" else b""
        parts += [layout, " ".join(sorted(hot)).encode("ascii")]
    return hashlib.sha256(b"\0".join(parts)).hexdigest()


def translated(source):
    """A generated function, from gen/ or the nativiser's copy of it."""
    return source.name.startswith("fn_") and (source.parent.name == "gen" or source.parent.parent.name == "nativised")


def compile_groups(flags, stale, native, manifest, hot=frozenset(), units=(), clang=None, llvm=LLVM()):
    """The compiler calls STALE needs: (flags, response file, sources), one a set of flags and one a native override. HOT: the game's hot list,
    /O2 with /Ob3 unless XB_GEN_HOT=0."""
    if os.environ.get("XB_GEN_HOT") == "0":
        hot = frozenset()
    cluster = os.environ.get("XB_HOT_LAYOUT") != "0"
    checked = set()
    if check_units():
        guest = [s for s in stale if s.name.startswith("fn_") or s in units]
        checked = {p for p, kinds in xb_check_units.units(guest).items() if xb_check_units.holds(kinds)}
        print(f"check build: {len(checked)} of {len(guest)} units hand the turn on in a call-free wait", flush=True)

    def flags_for(source):
        return own_flags(source) + ([f"/FI{CHECK_HEADER}"] if str(source) in checked else [])

    def own_flags(source):
        if source in units:
            return [{"/O1": "/O2", "/W3": "/W4"}.get(f, f) for f in flags] + ["/WX"]
        if units and source.name in ("xb_main.c", "console_x360.c"):
            return ["/O2" if f == "/O1" else f for f in flags] + ["/DXB_NATIVE_C"]
        if llvm.runtime and source.name == "xb_prof.c":
            return flags + ["/DXB_PGO_GEN"]
        if not translated(source):
            return ["/O2" if f == "/O1" and source.name in O2_FILES else f for f in flags]
        layout = [f"/FI{HOT_HEADER}"] if cluster and source.stem in hot else []
        cookies, opt = gen_setting()
        if clang or llvm.msvc_link:
            if polls(source.read_text(encoding="utf-8")):
                return flags + layout + ([cookies] if cookies == "/GS-" else [])
            if llvm.msvc_link:
                return ["/O2" if f == "/O1" else f for f in flags] + [*llvm.flags, cookies, *layout]
            # These are C files. Keep /fp:strict and all target definitions.
            drop = {"/O1", "/std:c++20", "/EHsc", "/permissive-", "/MP"}
            return [f for f in flags if f not in drop] + [*CLANG_FLAGS, cookies, *llvm.flags, *layout]
        opt, more = opt if source.stat().st_size <= GEN_O2_MAX else "/O1", []
        if source.stem in hot and source.stat().st_size <= HOT_O2_MAX and not polls(source.read_text(encoding="utf-8")):
            opt, more = "/O2", ["/Ob3"]
        return [opt if f == "/O1" else f for f in flags] + more + layout + ([cookies] if cookies == "/GS-" else [])

    groups = {}
    for source in stale:
        if source not in native:
            groups.setdefault(tuple(flags_for(source)), []).append(source)
    calls = [(list(fl), f"cl_{n}.rsp" if n else "cl.rsp", part) for n, (fl, part) in enumerate(groups.items())]
    return calls + [(flags_for(s) + native_defines(s.stem, manifest), f"cl_{s.stem}.rsp", [s]) for s in stale if s in native]


def compile_batches(out, cl, clang, groups):
    """MSVC runs /MP internally. Bound each serial LLVM invocation separately."""
    for flags, name, part in groups:
        llvm = "/clang:-mavx2" in flags
        size = 64 if llvm else 3000
        rsp = out / (("clang_" if llvm else "") + name)
        for at in range(0, len(part), size):
            args = flags + [str(s) for s in part[at:at + size]]
            rsp.write_text("\n".join(subprocess.list2cmdline([arg]) for arg in args), encoding="utf-8")
            yield [clang if llvm else cl, f"@{rsp}"]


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
