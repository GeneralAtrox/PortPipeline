"""GameCube incremental MSVC build, split from gen_gc.py."""
import hashlib
import json
import pathlib
import re
import shutil
import subprocess
import sys
import time

import gc_nativise


def guest_tool(request, variant, env, cl):
    """Keep host code and diagnostic builds on the MSVC toolchain."""
    if request == "msvc" or (request != "clang-cl" and variant != "release"):
        return cl
    if variant != "release":
        sys.exit("--guest-compiler clang-cl requires a release build")
    from core import toolcfg
    clang = toolcfg.guest_clang(env)
    if not clang and request != "clang-cl":
        return cl
    if not clang:
        sys.exit("--guest-compiler clang-cl requested but clang-cl.exe was not found")
    return clang


def build(self, BASE, RUNTIME, GC, REPO, KIT_RUNTIME, SHARED_RUNTIME, CXX_FLAGS, BASE_LIBS, jobs=None):
    from core import check as core_check, paths
    sys.path.insert(0, str(REPO / "port" / "tools"))
    import build_saturn
    cfg = paths.config()
    env = core_check.msvc_env(cfg)
    cl = shutil.which("cl.exe", path=next((v for k, v in env.items() if k.upper() == "PATH"), ""))
    if not cl:
        sys.exit("cl.exe not found in the Visual Studio environment")
    exe = self.out / "gc_run.exe"
    sdl = build_saturn.sdl3(exe, "x64-windows")
    base = sorted(BASE.glob("*.c")) + sorted(BASE.glob("*.cpp")) + sorted(BASE.glob("third_party/*.cpp"))
    import scene_map  # the base's scene-dump tables, from the game folder's scene_dump.json (empty without one)
    text, sm = scene_map.scene_map_c({"dir": self.game}, "", "", header=""), self.gen / "scene_map.c"
    if not sm.exists() or sm.read_text(encoding="utf-8") != text:  # rewritten only when changed
        sm.write_text(text, encoding="utf-8")
    from gc_port_rels import write_boot_config
    write_boot_config(self.gen, self.ws.project, self.gj)
    gen_c = sorted(self.gen.glob("*.c"))
    from gc_compile_shards import group_sources
    gen_c, shard_deps = group_sources(self.gen, gen_c)
    kit_sources = [RUNTIME / n for n in KIT_RUNTIME]
    # Each add-on has its own addon.c. Private wrapper names avoid cl /Fo basename collisions.
    kit_c = kit_sources + SHARED_RUNTIME
    import gc_lua
    lua_units, lua_sources, lua_flags = gc_lua.prepare(self, REPO, RUNTIME, shard_deps)
    kit_c.extend(lua_units)
    cpp_includes = {}
    addons = self.game / "addons" if self.game else None
    if addons and addons.is_dir():
        for source in sorted(p for p in addons.rglob("*") if p.suffix in (".c", ".cpp") and p.is_file()):
            # A C entry point and a C++ renderer can have the same stem.
            prefix = "cpp_addon_" if source.suffix == ".cpp" else "addon_"
            unit = self.obj / (prefix + "_".join(source.relative_to(addons).parts))
            include = f'#include "{source.as_posix()}"\n'
            if not unit.exists() or unit.read_text(encoding="utf-8") != include:
                unit.write_text(include, encoding="utf-8")
            shard_deps[unit] = source.stat().st_mtime
            # A host renderer can reuse existing game code. Keep its include roots
            # private to that add-on and track the sources it includes externally.
            spec = source.parent / "cpp.json"
            if source.suffix == ".cpp" and spec.is_file():
                options = json.loads(spec.read_text(encoding="utf-8"))
                cpp_includes[unit] = [f"/I{(source.parent / p).resolve()}" for p in options["include"]]
                deps = [source, spec] + [source.parent / p for p in options["dependencies"]]
                shard_deps[unit] = max(p.stat().st_mtime for p in deps)
            kit_c.append(unit)
    # Reviewed source-only add-ons can live alongside the in-tree design maps.
    # Preserve the external game's static registry and prefer its local copy.
    extra = ["static int gc_register_extra(void)", "{"]
    if self.game:
        root = REPO / "Integrations/GameCube" / self.game.parent.name / "port/addons"
        for manifest in sorted(root.glob("*/addon.json")):
            slug = manifest.parent.name
            if (addons / slug / "addon.c").exists():
                continue
            if not re.fullmatch("[a-z][a-z0-9_]*", slug):
                raise ValueError(f"invalid add-on name: {slug}")
            spec = json.loads(manifest.read_text(encoding="utf-8"))
            binary = self.ws.binary
            if spec["game_id"] != self.gj["id"] or hashlib.sha256(binary.read_bytes()).hexdigest() != spec["sha256"]:
                continue
            source = manifest.with_name("addon.c")
            unit = self.obj / f"addon_{slug}_addon.c"
            include = f'#include "{source.as_posix()}"\n'
            if not unit.exists() or unit.read_text() != include:
                unit.write_text(include, encoding="utf-8")
            shard_deps[unit] = source.stat().st_mtime
            kit_c.append(unit)
            extra.extend([f"    extern const PortAddon {slug};", f"    if (!port_addon_register(&{slug})) return 0;"])
    header = self.obj / "gc_extra_addons.h"
    text = "\n".join([*extra, '    return 1;', '}']) + "\n"
    if not header.exists() or header.read_text() != text:
        header.write_text(text)
    main = RUNTIME / "gc_main.c"
    shard_deps[main] = max(shard_deps[main], header.stat().st_mtime)
    kit_c.extend(self.native.units(self.obj, RUNTIME, shard_deps))
    strict_names = ("qa_export.c", "qa_export_gpu.c", "frame_capture.c", "frame_diag.c", "clock.c", "port_addon.c",
                    "audio_stems.c", "input_poll.c", "port_log.c", "host_menu_extra.cpp", "host_settings.cpp")
    strict = [s for s in base if s.name in strict_names]
    # Both consumers must agree on the game's menu, including when
    # changing a cached build from a game with a menu to one without.
    menu = self.obj / "gc_game_menu.txt"
    value = "1" if self.gj.get("game_menu") else "0"
    if not menu.exists() or menu.read_text() != value:
        menu.write_text(value)
    for unit in strict:
        if unit.name in ("host_menu_extra.cpp", "host_settings.cpp"):
            shard_deps[unit] = menu.stat().st_mtime
            if value == "1":
                cpp_includes[unit] = ["/DPORT_GAME_MENU=1"]
    kit_c.extend(strict)
    base = [s for s in base if s not in strict]
    incs = [RUNTIME, GC / "runtime", BASE, sdl / "include"]
    flags = ["/nologo", "/c", "/fp:strict", f"/MP{jobs or ''}", "/DTC_GC_PORT", *(f"/I{i}" for i in incs),
             f"/Fo{self.obj}\\"]
    flags += lua_flags
    ppc_headers = [GC / "runtime" / name for name in ("tc_rt.h", "tc_ppc.c", "tc_ppc_simd.h")]
    newest_h = max(p.stat().st_mtime for p in list(RUNTIME.glob("*.h")) + ppc_headers)
    variant = self.variant or "release"
    generated_headers = [RUNTIME / "gc_port.h", RUNTIME / "gc_call_state.h", *ppc_headers]
    manifest = self.out / "port.json"
    active = json.loads(manifest.read_text(encoding="utf-8")).get("nativise", []) if manifest.exists() else gc_nativise.PASSES
    if variant == "release":
        generated_headers.extend([RUNTIME / "gc_guest_mem.h", pathlib.Path(__file__)])
    if variant == "release" or "inline_mem" in active:
        generated_headers.extend([RUNTIME / "gc.h", RUNTIME / "gc_inline_mem.h", RUNTIME / "gc_wgp.h"])
    if "direct_call" in active:
        generated_headers.append(RUNTIME / "gc_direct_call.h")
    stamp = self.out / "gc_variant.txt"
    compiler = guest_tool(getattr(self, "guest_compiler", "auto"), variant, env, cl)
    signature = variant if compiler == cl else f"{variant}:clang-cl:{compiler}"
    changed = (stamp.read_text() if stamp.exists() else "release") != signature
    if changed:
        stamp.write_text("incomplete")
    if self.variant == "asan":
        flags += ["/fsanitize=address", "/Zi", "/FS"]
    newest_gen = max(p.stat().st_mtime for p in generated_headers)
    newest_bh = max(p.stat().st_mtime for p in BASE.glob("*.h*"))
    newest_kit = max(newest_h, newest_bh)
    runtime_stamp = max(newest_kit, pathlib.Path(__file__).stat().st_mtime)
    if addons and addons.is_dir():
        runtime_stamp = max([runtime_stamp] + [p.stat().st_mtime for p in addons.rglob("*") if p.suffix in (".h", ".inl")])
    stale = []
    for s in kit_c + base + gen_c + lua_sources:
        o = self.obj / (s.stem + ".obj")
        ot = o.stat().st_mtime if o.exists() else 0
        headers = runtime_stamp if s in kit_c or s in base else newest_gen
        if changed or ot < max(s.stat().st_mtime, shard_deps.get(s, 0), headers):
            stale.append(s)
    t0, warns = time.time(), 0
    kit_stale = [s for s in stale if s in kit_c]
    other_stale = [s for s in stale if s not in kit_c and s not in lua_sources]
    batches = []
    third_party = [s for s in lua_sources if s in stale]
    if third_party:
        batches.append((["/O2", "/std:c11", "/W3", "/WX", "/D_CRT_SECURE_NO_WARNINGS"], third_party))
    for suffix, lang in [(".c", ["/std:c11", "/DWIN32_LEAN_AND_MEAN", "/utf-8"]), (".cpp", CXX_FLAGS)]:
        files = [s for s in kit_stale if s.suffix == suffix and s not in cpp_includes]
        if files:
            for shared in (True, False):
                units = [s for s in files if (BASE in s.parents) == shared]
                if units:
                    opt = ["/Oi", "/GS-"] if shared and variant == "release" else []
                    batches.append((["/O2", *opt, "/W4", "/WX", *lang], units))
    for unit, includes in cpp_includes.items():
        if unit in kit_stale:
            opt = ["/Oi", "/GS-"] if BASE in unit.parents and variant == "release" else []
            batches.append((["/O2", *opt, "/W4", "/WX", *CXX_FLAGS, *includes], [unit]))
    # Keep the kit, shared sources and diagnostic builds on their usual paths.
    fast = set()
    if variant == "release":
        guest = [s for s in other_stale if s.suffix == ".c" and s.stem.startswith(("fn_", "shard_", "gt_"))
                 and self.gen in s.parents]
        fast = set(guest)
        other_stale = [s for s in other_stale if s not in fast]
        batches.extend((["/O2", "/W3", *CXX_FLAGS, "/FIgc_guest_mem.h"], guest[at:at + 1500])
                       for at in range(0, len(guest), 1500))
    base_flags = ["/O2", "/Oi", "/GS-"] if variant == "release" else ["/O2"]
    batches.extend(([*base_flags, "/W3", *CXX_FLAGS], other_stale[at:at + 1500]) for at in range(0, len(other_stale), 1500))
    compiled = 0
    for extra_flags, sources in batches:
        if self.variant == "checked":
            extra_flags = ["/Od", "/RTC1", *extra_flags[1:]]
        rsp = self.out / "cl.rsp"
        tool = compiler if sources[0] in fast else cl
        args = flags + extra_flags
        if tool != cl:
            args = [x for x in args if not x.startswith("/MP") and x not in ("/EHsc", "/permissive-", "/std:c++20")]
            # Only translated guest functions (gt_ thunks live in fn_ files or their shards).
            args.extend(["-Wno-unused-but-set-variable", "-Wno-self-assign"])
            args.extend(["/std:c11", "/arch:AVX2", "-Xclang", "-ffp-contract=off"])
        rsp.write_text(subprocess.list2cmdline(args + list(map(str, sources))), encoding="utf-8")
        rc, log, reason = paths.run_bounded([tool, f"@{rsp}"], 2400, cwd=self.out, env=env)
        warns += len(re.findall(r"warning(?: C\d+|:)", log))
        (self.out / "build.log").open("a", encoding="utf-8").write(log)
        if rc != 0 or reason:
            errs = [ln for ln in log.splitlines() if re.search(r"error C\d+|fatal error", ln)]
            sys.exit("compile failed: " + (reason or "") + "\n" + "\n".join(errs[:25] or log.splitlines()[-20:]))
        compiled += len(sources)
        print(f"  compiled {compiled}/{len(stale)} ({time.time() - t0:.0f} s)", flush=True)
    t1 = time.time()
    objs = [self.obj / (s.stem + ".obj") for s in gen_c + kit_c + base + lua_sources]
    rsp = self.out / "link.rsp"
    rsp.write_text(subprocess.list2cmdline(["/nologo", *(["/fsanitize=address"] if self.variant == "asan" else []), f"/Fe{exe}", *map(str, objs), *BASE_LIBS, str(sdl / "lib" / "SDL3.lib")]),
                   encoding="utf-8")
    debug = ["/DEBUG", "/INCREMENTAL:NO"] if self.variant == "asan" else []
    rc, log, reason = paths.run_bounded([cl, f"@{rsp}", "/link", *debug, f"/MAP:{self.out / 'gc_run.map'}", "/STACK:268435456"], 1200,
                                        cwd=self.out, env=env)
    (self.out / "link.log").write_text(log, encoding="utf-8")
    if rc != 0 or reason:
        sys.exit("link failed: " + (reason or "") + "\n" + "\n".join([ln for ln in log.splitlines() if "error" in ln][:25]))
    if self.variant == "asan":
        dll = pathlib.Path(cl).with_name("clang_rt.asan_dynamic-x86_64.dll")
        shutil.copy2(dll, self.out / dll.name)
    stamp.write_text(signature)
    shutil.copy2(sdl / "bin" / "SDL3.dll", self.out / "SDL3.dll")
    print(f"built {exe.name}: {len(stale)} sources compiled in {t1 - t0:.0f} s ({warns} warnings), linked {len(objs)} objects "
          f"in {time.time() - t1:.0f} s", flush=True)
