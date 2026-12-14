"""Xbox 360 port kit: translate the game, build the runtime, run it, and loop until the next stop is not a missing game function
(an import, a library function to replace, a fault).

usage: python gen_xbox.py bringup --ws WORKSPACE --out DIR [--game NAME | --game-dir PORT_DIR] [--entry HEX] [--rounds N] [--depth D] [--seconds S]
       python gen_xbox.py translate --ws WORKSPACE --out DIR ADDR...     (translate, write the tables; no build)
       python gen_xbox.py translate --all [--jobs N] --ws WORKSPACE --out DIR   (every catalogue function, in worker processes; no build)
       python gen_xbox.py translate --again REGEX --ws WORKSPACE --out DIR   (the gen/ functions whose C matches, after a translator change)
       python gen_xbox.py build --ws WORKSPACE --out DIR [--xma-dll DLL] (compile what changed, link DIR/xbox_run.exe)
       python gen_xbox.py run --ws WORKSPACE --out DIR [--seconds S]     (one bounded run, prints the stop)

translate --all takes every catalogue function ahead of a run and records those that do not translate in state.json. Library
ranges in port/games/<game>/boundary.json are never translated, they are replaced. A stop on a missing function (one the catalogue
lacks, or any function without --all) translates it and what it calls directly (--depth, default 1); a stop on an import, a fault or
a function that does not translate ends the loop with the evidence, because the next piece of kit is written by hand from it.
Output (DIR): gen/fn_ADDR.c (the translator's port form + the thunk x360_check.gen_thunk makes, renamed xg_ADDR), gen/tables.c,
obj/, xbox_run.exe, run.log (+ run.log.stop), state.json (one row per round: the stop, what was translated), touched.txt.
Nearest existing: port/tools/gen_port.py (the Dreamcast kit's generator, which translates the whole game up front and links
one binary) - this one also translates what a run reaches, and stops on the kit it lacks; the build environment is core.check.msvc_env.
"""
import argparse
import ctypes
import json
import os
import pathlib
import re
import shutil
import sys
import threading
import time

HERE = pathlib.Path(__file__).resolve().parent
KIT = HERE.parent
X360 = KIT.parent
REPO = X360.parent.parent
sys.path[:0] = [str(REPO), str(X360), str(X360 / "translator")]


def _own_project():
    """core.paths wants a project folder; the kit's build state lives in OUT/project, never in the judged workspace."""
    a = sys.argv
    if "DECOMP_PROJECT" in os.environ or "--out" not in a or "--ws" not in a:
        return
    out = pathlib.Path(a[a.index("--out") + 1]) / "project"
    out.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(pathlib.Path(a[a.index("--ws") + 1]) / "project.json", out / "project.json")
    os.environ["DECOMP_PROJECT"] = str(out)


_own_project()
from core import check as core_check  # noqa: E402
from core import paths  # noqa: E402
import reached  # noqa: E402
import xb_nativise  # noqa: E402
import xb_pool  # noqa: E402
import x360_check  # noqa: E402
from xb_build_flags import O2_FILES, native_defines, prof_flags, runtime_signature  # noqa: E402
sys.path.insert(0, str(REPO / "port" / "tools"))
import build_saturn, scene_map  # noqa: E402
import shader_convert  # noqa: E402
from xb_translate import Translation, code_pointers, eh, holes, jumps  # noqa: E402,F401  (public imports for handover)

BASE = REPO / "port" / "base"                 # the port base every kit stands on (window, device, log, pads, pacing)
KIT_RUNTIME = [KIT / "runtime" / n for n in ("xb_mem.c", "xb_call.c", "xb_imports.c", "xb_file.c", "xb_flow.c", "xb_prof.c", "xb_xact.c", "xb_sound.c", "xb_sound_out.c", "xb_xma_dll.c", "xb_xma_hw.c", "xb_state.c", "xb_content.c", "xb_d3d.c", "xb_vconv.c", "xb_gpu.c", "xb_main.c", "console_x360.c", "xb_wait.c")]
KIT_RUNTIME += sorted((KIT / "runtime").glob("xb_net*.c"))
SHARED_RUNTIME = [X360 / "runtime" / "tc_ppc.c"]
BASE_LIBS = ["user32.lib", "gdi32.lib", "winmm.lib", "kernel32.lib", "shell32.lib", "advapi32.lib", "ole32.lib", "d3d11.lib", "dxgi.lib", "dxguid.lib",
             "comctl32.lib", "bcrypt.lib", "dbghelp.lib", "ws2_32.lib"]
CXX_FLAGS = ["/std:c++20", "/EHsc", "/permissive-", "/utf-8", "/DNOMINMAX", "/DWIN32_LEAN_AND_MEAN"]   # build_saturn's: for the base's C++ files


def idle_priority():
    if os.name == "nt":
        ctypes.windll.kernel32.SetPriorityClass(ctypes.windll.kernel32.GetCurrentProcess(), 0x40)   # IDLE_PRIORITY_CLASS


class Kit(Translation):
    def write_tables(self):
        self.open()
        have = self.have()
        self.include_kept(have)
        fns = sorted(have)
        imps = [i for i in self.ws.imports if i.get("thunk")]
        libs = sorted({i["library"] for i in self.ws.imports})
        out = ['#include "xb.h"', ""]
        out += [f"void xg_{a:08x}(const u64 *r, const f64 *f, u64 *out_r3, f64 *out_f1);" for a in fns]
        out += ["", "XbFn xb_fn_table[] = {"]
        out += [f"    {{0x{a:08x}u, xg_{a:08x}}}," for a in fns] or ["    {0, 0}"]
        out += ["};", f"const unsigned xb_fn_count = {len(fns)};", ""]
        out += ["const char *const xb_lib_name[] = {" + ", ".join(f'"{n}"' for n in libs) + "};",
                f"const unsigned xb_lib_count = {len(libs)};", "", "const XbImp xb_imp_table[] = {"]
        out += [f"    {{0x{i['thunk']:08x}u, {libs.index(i['library'])}, {i['ordinal']}}},"
                for i in sorted(imps, key=lambda i: i["thunk"])] or ["    {0, 0, 0}"]
        out += ["};", f"const unsigned xb_imp_count = {len(imps)};", ""]
        vs = [i for i in self.ws.imports if i.get("kind") == "variable"]
        out += ["const XbVar xb_var_table[] = {"]
        out += [f"    {{0x{i['slot']:08x}u, 0x{i['value']:08x}u, {libs.index(i['library'])}, {i['ordinal']}}}," for i in vs] \
            or ["    {0, 0, 0, 0}"]
        out += ["};", f"const unsigned xb_var_count = {len(vs)};", ""]
        names = json.loads((KIT / "data" / "export_names.json").read_text())
        rows = sorted((lib, int(o), n[0]) for lib, d in names.items() for o, n in d.items())
        out += ["const XbName xb_name_table[] = {"] + [f'    {{"{l}.{"exe" if l == "xboxkrnl" else "xex"}", {o}, "{n}"}},' for l, o, n in rows]
        out += ["};", f"const unsigned xb_name_count = {len(rows)};", ""]
        out += ["const XbRange xb_boundary[] = {"] + [f"    {{0x{lo:08x}u, 0x{hi:08x}u}}," for lo, hi, _ in self.boundary]             + (["    {0, 0}"] if not self.boundary else [])
        out += ["};", f"const unsigned xb_boundary_count = {len(self.boundary)};", ""]
        import eh_tables
        out += eh_tables.c_table(self.eh)
        flags = json.loads((self.wsdir / "image.json").read_text()).get("system_flags") or 0
        out += [f"const u32 xb_xex_system_flags = 0x{flags:x}u;", ""]
        text = "\n".join(out)
        p = self.gen / "tables.c"
        if not p.exists() or p.read_text(encoding="utf-8") != text:
            p.write_text(text, encoding="utf-8")
        # the image's shaders, converted offline (tools/shader_convert.py): the HLSL the host compiles when a draw uses them
        base = json.loads((self.wsdir / "image.json").read_text()).get("load_address", 0x82000000)
        # and each compiled at build time (shader_convert.Bytecode, cached in the output folder): the port makes its shaders from that bytecode before
        # play and never compiles during it. XB_SHADER_BYTECODE=0 leaves the bytecode out (the host compiles the HLSL at the first draw, as before)
        code = None if os.environ.get("XB_SHADER_BYTECODE") == "0" or os.name != "nt" else self.out / "shader_cache"
        # XB_SHADER_EXTRA: more folders of <key>.bin (;-separated), such as a run's shader_capture in its data folder: the shaders the game made
        # that the packs did not give (xb_d3d_th.h made_shader_key keeps them)
        blobs = [self.wsdir / "shaders"] + [pathlib.Path(x) for x in os.environ.get("XB_SHADER_EXTRA", "").split(";") if x.strip()]
        made = shader_convert.c_table(self.wsdir / "image.bin", base, blobs, code=code, report=self.gen / "shaders.json")   # and the packs, shader_convert.py --packs
        text, blob = made if code else (made, b"")
        p = self.gen / "shaders.c"
        if not p.exists() or p.read_text(encoding="utf-8") != text:
            p.write_text(text, encoding="utf-8")
        data = shader_convert.coff_obj(blob, "xb_shader_dxbc")
        self.obj.mkdir(parents=True, exist_ok=True)
        p = self.obj / "shader_dxbc.obj"
        if not p.exists() or p.read_bytes() != data:
            p.write_bytes(data)
        return fns

    # ---------------------------------------------------------------------------------------------- build
    def cfg_env(self):
        cfg = paths.config()
        env = core_check.msvc_env(cfg)
        cl = shutil.which("cl.exe", path=next((v for k, v in env.items() if k.upper() == "PATH"), ""))
        if not cl:
            raise RuntimeError("cl.exe not found in the Visual Studio environment")
        return cfg, env, cl

    def build(self):
        cfg, env, cl = self.cfg_env()
        fns = self.write_tables()
        text, p = scene_map.scene_map_c({"dir": self.wsdir}, "", "", header=""), self.gen / "scene_map.c"
        if not p.exists() or p.read_text(encoding="utf-8") != text:   # rewritten only when changed: else every round compiles and links
            p.write_text(text, encoding="utf-8")
        sdl = build_saturn.sdl3(self.out / "xbox_run.exe", "x64-windows")
        base = sorted(BASE.glob("*.c")) + sorted(BASE.glob("*.cpp")) + sorted(BASE.glob("third_party/*.cpp"))
        # native.json: game functions with a native rewrite in the game folder (games/<game>/*.c). Each one's gen/fn_ADDR.c is compiled as fn_ADDR_tx,
        # so its callers reach the game folder's fn_ADDR, which picks the native body or the translated one (a switch of its own)
        nat_p = self.game / "native.json"
        manifest = json.loads(nat_p.read_text()) if nat_p.exists() else {}
        native = {self.gen / f"fn_{a}.c" for a in manifest}
        options = [v for v in manifest.values() if isinstance(v, dict)] if isinstance(manifest, dict) else []
        game_c = sorted(self.game.glob("*.c"))
        gen_c = sorted(self.gen.glob("*.c"))
        gj = self.game / "game.json"   # "native": ["wait_loops"]: the files with a taken wait loop build from a copy (out/wait); off: gen/ as it is
        if gj.exists():
            sys.path.insert(0, str(REPO / "port" / "tools"))
            import nativiser_wait, nativiser_wait_flow   # noqa: E401,E402
            if nativiser_wait.console_native(json.loads(gj.read_text(encoding="utf-8")).get("native")):
                gen_c, nfn, taken, cands = nativiser_wait_flow.gen_apply(gen_c, self.out, native | {self.gen / n for n in O2_FILES})
                print(f"wait_loops: {taken} of {cands} candidate loops taken, in {nfn} functions (out/wait)", flush=True)
        if self.nativise:
            imports = {i["thunk"] for i in self.ws.imports if i.get("thunk")}
            slots = {addr: i for i, addr in enumerate(fns)
                     if addr not in imports and not self.replaced(addr)}
            gen_c = xb_nativise.optimised_sources(gen_c, self.out, self.nativise, slots,
                                                   {p.name for p in native})
        mode = ",".join(self.nativise) or "off"
        mode_path = self.out / "build-nativise.txt"
        previous_mode = mode_path.read_text(encoding="utf-8") if mode_path.exists() else "off"
        mode_changed = mode != previous_mode
        srcs = gen_c + KIT_RUNTIME + SHARED_RUNTIME + base + game_c
        incs = [X360 / "runtime", KIT / "runtime", self.game, BASE, sdl / "include"]
        flags = ["/nologo", "/c", "/O1", "/fp:strict", "/W3", "/MP","/DTC_PORT", x360_check.fma_define(cfg),
                 *prof_flags(),
                 *(["/DXB_VERTEX_UPLOAD"] if "vertex_upload" in self.nativise else []),
                 *(f"/I{i}" for i in incs), *CXX_FLAGS, f"/Fo{self.obj}\\"]
        hdrs = [X360 / "runtime" / "tc_rt.h", *(KIT / "runtime").glob("*.h"), *self.game.glob("*.h")]
        hdrs.extend(KIT / "games" / v["kit_header"] for v in options if "kit_header" in v)
        newest_h = max(p.stat().st_mtime for p in hdrs)
        nativise_h = (KIT / "runtime" / "xb_nativise.h").stat().st_mtime
        newest_base_h, kit_side = max(p.stat().st_mtime for p in BASE.glob("*.h*")), set(KIT_RUNTIME) | set(base) | set(game_c)
        # Both generated tables include xb.h. Reusing an older XbShader stride
        # makes the shader workers read the next row as a pointer.
        kit_side.update((self.gen / "tables.c", self.gen / "shaders.c"))
        simd_h = X360 / "runtime" / "xv_simd.h"   # included only by the port-form files with a fast vector helper (vmx.SIMD)
        simd_t = simd_h.stat().st_mtime
        # Restored objects can be newer than their headers even when built with
        # different inlined loads. In particular, a pre-volatile rd8 removes
        # guest completion waits and lets a worker recycle a live job header.
        signature_path = self.obj / "runtime.sha256"
        signature = runtime_signature((hdrs[0], simd_h))
        runtime_changed = not signature_path.is_file() or signature_path.read_bytes() != signature.encode("ascii")
        stale = []
        for s in srcs:
            o = self.obj / (s.stem + ".obj")
            ot = o.stat().st_mtime if o.exists() else 0
            nativised = s.parent.parent.name == "nativised"
            if runtime_changed or (mode_changed and (s.name.startswith("fn_") or s.name == "xb_gpu.c")):
                stale.append(s)
            elif not ot or ot < max(s.stat().st_mtime, newest_h if s in kit_side else hdrs[0].stat().st_mtime,
                                    newest_base_h if s in kit_side else 0, nativise_h if nativised else 0):
                stale.append(s)
            elif ot < simd_t and s not in kit_side and b"xv_simd.h" in s.read_bytes()[:600]:   # the include sits above the helpers
                stale.append(s)
            elif s in native and ot < nat_p.stat().st_mtime:   # listed after its last compile: compiled again under its _tx name
                stale.append(s)
        if runtime_changed:
            signature_path.unlink(missing_ok=True)  # interrupted builds may leave a mix of old and new objects
        if mode_changed:
            mode_path.write_text("building", encoding="utf-8")
        o2 =[s for s in stale if s.name in O2_FILES]
        groups = [(flags, "cl.rsp", [s for s in stale if s.name not in O2_FILES and s not in native])] + ([(["/O2" if f == "/O1" else f for f in flags], "cl_o2.rsp", o2)] if o2 else [])
        groups += [(flags + native_defines(s.stem, manifest), f"cl_{s.stem}.rsp", [s]) for s in stale if s in native]
        for fl, name, part, at in ((fl, name, part, at) for fl, name, part in groups for at in range(0, len(part), 3000)):   # a game can have tens of thousands of files, and each call has a time limit
            rsp = self.out / name
            rsp.write_text("\n".join(fl + [str(s) for s in part[at:at + 3000]]), encoding="utf-8")
            rc, log, reason = paths.run_bounded([cl, f"@{rsp}"], 1500, cwd=self.out, env=env)
            errs = [ln for ln in log.splitlines() if re.search(r"error C\d+|fatal error", ln)]
            if rc != 0 or reason:
                return False, errs[:20] or log.splitlines()[-15:], len(stale)
        objs, exe = [self.obj / (s.stem + ".obj") for s in srcs] + [self.obj / "shader_dxbc.obj"], self.out / "xbox_run.exe"   # write_tables' compiled shaders
        if not stale and exe.exists() and max(o.stat().st_mtime for o in objs) <= exe.stat().st_mtime:
            return True, [], len(stale)   # nothing newer than the exe: at 88,000 objects a link is worth skipping
        rsp = self.out / "link.rsp"
        rsp.write_text("\n".join(["/nologo", f"/Fe{self.out / 'xbox_run.exe'}", *map(str, objs), *BASE_LIBS, str(sdl / "lib" / "SDL3.lib")]),
                       encoding="utf-8")
        # The linker's options on the command line: inside the response file cl ignored /link and every option after it (D9002), so no
        # build had the map, the 64 MB stack or /LARGEADDRESSAWARE (MAGNUS, 2026-11-07)
        rc, log, reason = paths.run_bounded([cl, f"@{rsp}", "/link", f"/MAP:{self.out / 'xbox_run.map'}", "/LARGEADDRESSAWARE", "/STACK:67108864"],
                                            int(os.environ.get("XB_LINK_SEC", "600")), cwd=self.out, env=env)   # XB_LINK_SEC: a loaded machine links 88,000 objects in over 600 s (MAGNUS at 100% CPU, 2026-11-08)
        if rc != 0 or reason:
            return False, [ln for ln in log.splitlines() if "error" in ln][:20] or log.splitlines()[-15:], len(stale)
        shutil.copy2(sdl / "bin" / "SDL3.dll", self.out / "SDL3.dll")
        if runtime_changed:
            signature_path.write_bytes(signature.encode("ascii"))
        mode_path.write_text(mode, encoding="utf-8")
        return True, [], len(stale)

    # ---------------------------------------------------------------------------------------------- run
    def run(self, entry, seconds, stop_at=0, fixed_clock=False):
        mode_path = self.out / "build-nativise.txt"
        built_mode = mode_path.read_text(encoding="utf-8") if mode_path.exists() else "off"
        if built_mode != (",".join(self.nativise) or "off"):
            raise SystemExit("the requested --nativise setting differs from the executable's build")
        log = self.out / "run.log"
        stop = pathlib.Path(str(log) + ".stop")
        stop.unlink(missing_ok=True)
        t0 = time.time()
        rc, out, reason = paths.run_bounded([str(self.out / "xbox_run.exe"), "--headless", "--size", "2560x1600", "--image", str(self.wsdir / "image.bin"),
                                             "--entry", f"{entry:08x}", "--log", str(log), "--seconds", str(seconds),
                                             *(["--input", os.environ["XB_INPUT"]] if os.environ.get("XB_INPUT") else []),
                                             *(["--stop-at", str(stop_at)] if stop_at else []), *(["--fixed-clock", "1"] if fixed_clock else [])],
                                            seconds + 60, cwd=self.out)
        txt = log.read_text(encoding="utf-8", errors="replace") if log.exists() else out
        kind, val = (stop.read_text().split() + ["", ""])[:2] if stop.exists() else ("exit" if rc == 0 else f"rc{rc}", "")
        if kind == "rc4":   # the time limit, but a side thread stopped at a missing function first (Too Human's audio thread 82d42b78): that one
            miss = re.search(r"^STOP missing_function ([0-9a-f]{8})", txt, re.M)
            if miss:
                kind, val = "missing_function", miss.group(1)
        return {"kind": kind, "value": val, "rc": rc, "seconds": round(time.time() - t0, 1),
                "log": [ln for ln in txt.splitlines() if ln.startswith(("STOP", "touched", "call stack", "first calls", "last calls", "import ", "start"))]}

    def save(self):
        self.state_path.write_text(json.dumps(self.state, indent=1), encoding="utf-8")

    def entry(self, arg):
        self.open()
        return int(arg, 16) if arg else int(json.loads((self.wsdir / "image.json").read_text())["entry_point"])


def bringup(k, a):
    entry = k.entry(a.entry)
    k.refresh()
    last = None
    for n in range(a.rounds):
        k.write_tables()
        ok, errs, nstale = k.build()
        if not ok:
            print(f"round {n}: build failed ({nstale} files compiled)")
            print("\n".join(errs))
            return 1
        for t in range(max(1, a.tries)):   # a race can stop some runs early (Too Human's "0000" fill): run again until a stop the loop can act on
            r = k.run(entry, a.seconds, a.stop_at, a.fixed_clock)
            if r["kind"] == "exit" or (r["kind"] == "missing_function" and k.findable(int(r["value"] or "0", 16))):
                break
            if r["kind"] in ("rc4", "library_entry", "import"):   # the time limit, or a call the kit has no case for: every run meets it
                break
            if t + 1 < a.tries:
                print(f"round {n} try {t + 1}: {r['kind']} {r['value']}, not one to translate: running again")
        counts = reached.update(k.out, k.wsdir, set(k.ws.bodies))
        print("reached so far:", counts)
        row = {"round": n, "stop": [r["kind"], r["value"]], "seconds": r["seconds"], "functions": len(k.have()),
               "compiled": nstale}
        print(f"round {n}: {r['kind']} {r['value']} ({r['seconds']} s, {len(k.have())} functions, {nstale} compiled)")
        for ln in r["log"]:
            print("   ", ln)
        k.state["rounds"].append(row)
        if r["kind"] != "missing_function":
            k.save()
            return 0
        addr = int(r["value"], 16)
        if (r["kind"], r["value"]) == last:
            print(f"stuck: {r['value']} stopped the run again after it was translated")
            k.save()
            return 1
        last = (r["kind"], r["value"])
        written, failed = k.want([addr], a.depth)
        row["translated"] = [f"{x:08x}" for x in written]
        k.state["failed"].update({f"{x:08x}": w for x, w in failed.items()})
        if addr in failed:
            print(f"{r['value']} was not translated: {failed[addr]}")
            k.save()
            return 1
        k.save()
    return 0


def main():
    idle_priority()
    ap = argparse.ArgumentParser()
    ap.add_argument("cmd", choices=["bringup", "translate", "build", "run"])
    ap.add_argument("--ws", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--entry")
    ap.add_argument("--game", default="mega_man_10", help="the folder in port/games")
    ap.add_argument("--game-dir", help="a project's port/ folder (boundary.json, kept.json, xb_game.h, ...); overrides --game")
    ap.add_argument("--rounds", type=int, default=30)
    ap.add_argument("--depth", type=int, default=1)
    ap.add_argument("--seconds", type=int, default=60)
    ap.add_argument("--stop-at", type=int, default=0, help="run and bringup: end the run once this vertical blank is shown (the base's --stop-at, exit 0)")
    ap.add_argument("--fixed-clock", action="store_true", help="run and bringup: the base's fixed clock (--fixed-clock 1), as checks and M1 runs use")
    ap.add_argument("--tries", type=int, default=1, help="bringup: runs per round while the stop is a fault or an address that is no function")
    ap.add_argument("--xma-dll", help="xma_decoder.dll to put beside the exe (a separate work, not in this repository)")
    ap.add_argument("--nativise", default="off", help="build and bringup: off, on, or direct_call,stack_local,vertex_upload")
    ap.add_argument("--all", action="store_true", help="translate: every catalogue function outside the boundary")
    ap.add_argument("--jobs", type=int, default=8, help="translate --all and --again: worker processes")
    ap.add_argument("--again", help="translate: the gen/ functions whose C matches this regex, again (after a translator change)")
    ap.add_argument("--holes", action="store_true", help="translate: the code between catalogue functions the kit can take as leaves, not yet in gen/")
    ap.add_argument("--code-pointers", action="store_true", help="translate: function addresses other functions build with lis+addi (ppcscan.code_built_starts), not yet in gen/")
    ap.add_argument("addrs", nargs="*")
    a = ap.parse_args()
    try:
        passes = xb_nativise.parse_passes(a.nativise)
    except ValueError as exc:
        ap.error(str(exc))
    k = Kit(a.ws, a.out, a.game_dir or a.game, passes)
    if a.cmd == "bringup":
        return bringup(k, a)
    if a.cmd == "translate":
        k.refresh()
        if a.again:   # a translator change: the gen/ functions whose C shows the old form, translated again (unchanged bytes are not rewritten)
            pat = re.compile(a.again)
            replaced = {x for x, why in k.state["failed"].items() if str(why).startswith("replaced")}   # the kit's own code stands in: never translated
            redo = [x for x in sorted(k.have()) if f"{x:08x}" not in replaced
                    and pat.search((k.gen / f"fn_{x:08x}.c").read_text(encoding="utf-8", errors="replace"))]
            print(f"{len(redo)} functions in gen/ match {a.again!r}", flush=True)
            before = dict(k.state["failed"])
            xb_pool.translate_all(k, a.jobs, redo)   # --jobs workers, as --all
            bad = {x: k.state["failed"][f"{x:08x}"] for x in redo if f"{x:08x}" in k.state["failed"] and k.state["failed"][f"{x:08x}"] != before.get(f"{x:08x}")}
            k.write_tables()
            print(f"translated again {len(redo) - len(bad)} of {len(redo)} matching {a.again!r}; not translated: {bad}")
            return 1 if bad else 0
        if a.holes:   # code between catalogue functions: Too Human's render thread died on 82986630 (after a tail branch) and 82986660 (after a bctr), one per run
            a.addrs += [f"{x:08x}" for x in holes(k)]
            print(f"{len(a.addrs)} hole starts to translate", flush=True)
        if a.code_pointers:   # function addresses built by lis+addi from other functions, inside a catalogue body (Too Human's 82644cf0)
            cp = code_pointers(k)
            a.addrs += [f"{x:08x}" for x in cp if f"{x:08x}" not in a.addrs]
            print(f"{len(cp)} code-built function pointers to translate: {' '.join(f'{x:08x}' for x in cp[:8])}...", flush=True)
        written, failed = k.want([int(x, 16) for x in a.addrs], a.depth) if not a.all else (xb_pool.translate_all(k, a.jobs) or [], k.state["failed"])
        k.write_tables()
        print(f"translated {len(written)}; not translated: {failed}")
        return 0
    if a.cmd == "build":
        ok, errs, n = k.build()
        if ok and a.xma_dll:
            shutil.copy2(a.xma_dll, k.out / "xma_decoder.dll")
        print("built" if ok else "build failed", n, "files compiled")
        print("\n".join(errs))
        return 0 if ok else 1
    r = k.run(k.entry(a.entry), a.seconds, a.stop_at, a.fixed_clock)
    print(json.dumps(r, indent=1))
    return 0


if __name__ == "__main__":
    # Too Human's largest function (22,655 instructions) nests past Python's default depth: more of it, on a stack that can hold it
    sys.setrecursionlimit(100000)
    threading.stack_size(0xFF00000)     # Windows refuses 256 MB or more
    rc = []
    t = threading.Thread(target=lambda: rc.append(main()))
    t.start()
    t.join()
    sys.exit(rc[0] if rc else 1)
