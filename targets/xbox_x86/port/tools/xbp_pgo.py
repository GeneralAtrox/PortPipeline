"""Optional original Xbox code layout, profile and link settings.
Nearest existing: xb_build_flags.py on Xbox 360. Keep scheduling, nonlocal
jumps, generated tables and instrumentation outside the ThinLTO partition.
"""
import argparse
from dataclasses import replace
import hashlib
import json
import os
from pathlib import Path
import re
import sys

import xbp_compile

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "port/tools"))
import guest_llvm  # noqa: E402

HOT_KIT = {"xbp_call.c", "xbp_mem.c", "xbp_nx.c", "xbp_xg.c", "xbp_math.c", "xbp_nm.c",
           "xbp_x87_wide.c", "xb_x87.c", "xb_x87_conv.c", "xb_x87_num.c", "xb_x87_trans.c"}
NONLOCAL = re.compile(r"\b(?:_?setjmp|longjmp|xb_sj_host|SwitchToFiber)\s*\(")
STRICT = ("/FIxbp_profile.h", "/clang:-fno-fast-math", "/clang:-ffp-model=strict",
          "/clang:-ffp-contract=off", "/clang:-fno-strict-aliasing", "/clang:-Werror=date-time")
# A changed control-flow hash or a new function is an ordinary unprofiled
# compilation. Keep /WX for every other diagnostic, including bad profiles.
STALE = ("/clang:-Wno-error=profile-instr-out-of-date", "/clang:-Wno-error=profile-instr-unprofiled")


def options(ap):
    guest_llvm.build_options(ap, msvc=False)
    ap.add_argument("--unit-timeout", type=int, default=xbp_compile.TIMEOUT_S, metavar="SECONDS",
                    help="timeout per compiler invocation (large units compile alone, default %(default)s)")
    ap.add_argument("--pgo-native", choices=("off", "on"), default="off",
                    help="extend the chosen clang-cl PGO/ThinLTO settings to game C and hot runtime helpers")
    ap.add_argument("--hot-layout", choices=("off", "on"), default="off",
                    help="group translated PCs from GAME_DIR/hot_functions.txt or hot.txt in .text$hot")


def settings(args):
    # Game drivers construct Kit with a partial namespace instead of running main.
    ap = argparse.ArgumentParser(add_help=False)
    options(ap)
    default = ap.parse_args([])
    return argparse.Namespace(**{k: getattr(args, k, v) for k, v in vars(default).items()})


def validate(ap, a):
    if a.unit_timeout <= 0:
        ap.error("--unit-timeout must be positive")
    optimize = a.pgo != "off" or a.thin_lto == "on"
    if (optimize or a.hot_layout == "on") and a.cmd not in ("build", "bringup"):
        ap.error("profiling and hot layout apply only to build and bringup")
    if a.pgo == "off" and a.pgo_profile:
        ap.error("--pgo-profile requires --pgo gen or use")
    if a.pgo == "use" and (not a.pgo_profile or not a.pgo_profile.is_file()):
        ap.error("--pgo use needs an indexed --pgo-profile")
    if optimize and a.guest_compiler == "msvc":
        ap.error("original Xbox PGO and ThinLTO require clang-cl")
    if a.pgo_native == "on" and not optimize:
        ap.error("--pgo-native needs --pgo or --thin-lto")
    if a.hot_layout == "on" and not a.game_dir:
        ap.error("--hot-layout needs --game-dir")


def clean_environment(env):
    # Drivers can append options behind the generator's back, including
    # /fp:fast, /fp:contract, -Ofast, linker ICF and response files.
    for key, value in env.items():
        if key.upper() in {"CL", "_CL_", "LINK", "_LINK_", "CCC_OVERRIDE_OPTIONS", "CLANG_CL"} and value.strip():
            if key.upper() == "CL" and re.fullmatch(r"/MP\d*", value.strip(), re.I):
                continue
            raise SystemExit(f"unset {key} before PGO or ThinLTO: injected driver flags are not reproducible")


class Plan:
    def __init__(self, args, clang, env, game, checked=False, folder=None):
        self.mode = args.pgo
        self.profile = args.pgo_profile
        self.inputs = {}
        self.native = args.pgo_native == "on"
        self.active = self.mode != "off" or args.thin_lto == "on"
        self.hot = set()
        if self.native and not self.active:
            raise SystemExit("--pgo-native needs --pgo or --thin-lto")
        if args.hot_layout == "on" and not game:
            raise SystemExit("--hot-layout needs --game-dir")
        if args.hot_layout == "on":
            self.hot = {p[3:] for p in guest_llvm.hot_list(game)}
        if self.active:
            if checked:
                raise SystemExit("PGO and ThinLTO require a release build without check-mode instrumentation")
            clean_environment(env)
        self.llvm = guest_llvm.llvm_build(clang, env, self.mode, args.pgo_profile, args.thin_lto)
        if folder and self.mode == "use":
            # All parallel compiles read the same immutable snapshot even if the
            # input artifact is replaced while this build runs.
            data = args.pgo_profile.read_bytes()
            if hashlib.sha256(data).hexdigest() != self.llvm.digest:
                raise SystemExit("profile changed during preflight")
            staged = folder / ("xbp-" + self.llvm.digest + ".profdata")
            if not staged.is_file() or staged.read_bytes() != data:
                staged.write_bytes(data)
            self.llvm = replace(self.llvm, flags=(*self.llvm.flags[:-1], f"/clang:-fprofile-instr-use={staged}"))
        self.flags = (*self.llvm.flags, *STRICT, *(STALE if self.mode == "use" else ())) if self.active else ()
        self.excluded = set()
        self.extra = set()

    def select(self, tx, kit, wrappers, sources):
        if not self.active:
            return

        def safe(unit, source):
            data = source.read_bytes()
            if NONLOCAL.search(data.decode("utf-8-sig")):
                return False
            self.inputs[unit.name] = hashlib.sha256(data).hexdigest()
            return True

        self.inputs.clear()
        self.excluded = {p for p in tx if not safe(p, p)}
        if self.native:
            self.extra = {p for p in kit if p.name in HOT_KIT and safe(p, p)}
            self.extra.update(p for p, src in zip(wrappers, sources, strict=True) if safe(p, src))
        if self.mode == "use":
            self.warn_drift()
        print(f"LLVM guest optimization: {len(tx)-len(self.excluded)} translated, "
              f"{len(self.extra)} native, {len(self.excluded)} nonlocal jump units kept separate")

    def warn_drift(self):
        # Clang discards individual CFG mismatches, but can stay silent if
        # another function in a shard still matches. A companion training
        # stamp adds diagnostics only. It must never affect code generation.
        sidecar = self.profile.with_suffix(".profdata.json")
        if not sidecar.is_file():
            print("warning: no training stamp alongside profile, only Clang checks for stale functions")
            return
        trained = json.loads(sidecar.read_bytes()).get("inputs", {})
        changed = sorted(k for k, value in self.inputs.items() if trained.get(k) != value)
        if changed:
            print(f"warning: {len(changed)} changed or new profile units, Clang ignores stale function hashes: "
                  + ", ".join(changed[:10]))

    def stamp(self, clang):
        if not (self.active or self.hot):
            return []
        identity = [(str(p), Path(p).stat().st_mtime_ns) for p in
                    (clang, self.llvm.linker, self.llvm.runtime) if p]
        # Old native objects had /FIassert.h but lacked the guest compiler's CPU and inlining flags.
        native_flags = ("/FIassert.h", *xbp_compile.CLANG_FLAGS) if self.extra else ""
        return [self.mode, self.flags, native_flags, self.llvm.digest, identity, sorted(self.hot),
                sorted(p.name for p in self.extra), sorted(p.name for p in self.excluded)]

    def groups(self, batches, guest):
        if not (self.active or self.hot):
            return batches
        result = []
        for files, options in batches:
            split = {}
            for p in files:
                flags = list(options)
                if (p in guest and p not in self.excluded) or p in self.extra:
                    flags.extend(self.flags)
                if p in self.extra:
                    flags.append("/FIassert.h")  # C11 static_assert used by MSVC game sources
                if p in guest and p.stem in self.hot:
                    flags.append("/FIxbp_hot.h")
                if self.mode == "gen" and p.name == "xbp_main.c":
                    flags.append("/DXBP_PGO_GEN")
                split.setdefault(tuple(flags), []).append(p)
            result.extend((group, list(flags)) for flags, group in split.items())
        return result

    def command(self, cl, exe, objs, libs, jobs, write_response):
        rsp = exe.parent / "link.rsp"
        link = [f"/MAP:{exe.with_suffix('.map')}", "/STACK:268435456"]
        if not self.llvm.linker:
            write_response(rsp, ["/nologo", f"/Fe{exe}", *objs, *libs])
            return [cl, f"@{rsp}", "/link", *link]
        # Preserve address identity even for identical translated leaves.
        args = ["/nologo", f"/out:{exe}", *link, "/Brepro", "/opt:noicf",
                f"/threads:{jobs or os.cpu_count() or 8}", *objs, *libs]
        if self.llvm.runtime:
            args.extend([f"/libpath:{Path(self.llvm.runtime).parent}", self.llvm.runtime])
        write_response(rsp, args)
        return [self.llvm.linker, f"@{rsp}"]

    def record(self, folder, digest):
        path = folder / "xbp_pgo.json"
        if not (self.active or self.hot):
            path.unlink(missing_ok=True)
            return
        data = {"mode": self.mode, "profile_sha256": self.llvm.digest, "flags_sha256": digest,
                "flags": self.flags, "inputs": self.inputs, "hot": sorted(self.hot), "native": sorted(p.name for p in self.extra),
                "excluded": sorted(p.name for p in self.excluded)}
        path.write_text(json.dumps(data, indent=2) + "\n", encoding="utf-8")
