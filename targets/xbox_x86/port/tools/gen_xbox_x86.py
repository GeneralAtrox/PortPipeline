"""Original Xbox port kit: translate the whole XBE, make the tables, build xbp_run.exe on the port base, and run it
bounded from the XBE's entry point.

usage: py -3.12 gen_xbox_x86.py translate --ws WORKSPACE --out DIR [--jobs N]  (every catalogue function, xbx86)
       py -3.12 gen_xbox_x86.py port      --ws WORKSPACE --out DIR --game-dir PORT_DIR  (roles, gen/tables.c)
       py -3.12 gen_xbox_x86.py build     --ws WORKSPACE --out DIR --game-dir PORT_DIR  (compile what changed, link)
       py -3.12 gen_xbox_x86.py run       --ws WORKSPACE --out DIR --game-dir PORT_DIR --iso DISC [--seconds S]
       py -3.12 gen_xbox_x86.py bringup   (all four, the same options)

WORKSPACE is the title's xbx86 workspace (tools/catalog_inputs.py: image.bin, image.json, catalog_inputs.json).
PORT_DIR is the game's port folder (outside PortPipeline): game.json {"id", "name"} and lib/xdk_functions.tsv
(tools/libmatch.py --out PORT_DIR/lib): the XDK names that say which functions are the cut libraries (xbp_bound.py).
Output (DIR): ws/ (the port's workspace: xbp_overlay.py), tx/ (C per function, translate.json), gen/tables.c, obj/, xbp_run.exe, run.log (+ .stop, .touched),
port.json. Translated code is the judge's form unchanged (one function form, registers in XbCpu, the stack in guest
memory), so there is no port-form rewrite: the kit's runtime defines what the judge's runner mocked.

Nearest existing: targets/gamecube_ppc/port/tools/gen_gc.py - the same four steps for a DOL; its port form rewrites
PowerPC stack literals and its roles are found by instruction shape, neither of which an XBE needs.
"""
import argparse
import json
import os
import pathlib
import re
import shutil
import subprocess
import sys
import time

HERE = pathlib.Path(__file__).resolve().parent
KIT = HERE.parent
XB = KIT.parent
REPO = XB.parent.parent
sys.path[:0] = [str(HERE), str(REPO), str(XB / "translator")]


def _own_project():
    """core.paths wants a project folder; the kit's build state lives in OUT/project, never in the workspace."""
    a = sys.argv
    if "DECOMP_PROJECT" in os.environ or "--out" not in a or "--ws" not in a:
        return
    out = pathlib.Path(a[a.index("--out") + 1]) / "project"
    out.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(pathlib.Path(a[a.index("--ws") + 1]) / "project.json", out / "project.json")
    os.environ["DECOMP_PROJECT"] = str(out)


_own_project()
os.environ["XBX86_PORT"] = "1"  # the translator's port mode: the console's own instructions and x87 transcendentals
import xbp_bound, xbp_hide_cfg, xbp_rate_cfg  # noqa: E402
from xbp_bound_ltcg import ambient_slot, texture_state_slot  # noqa: E402
import xbp_overlay  # noqa: E402
import xbp_nativise  # noqa: E402
import xbp_x87_block  # noqa: E402
import xbp_native_lib  # noqa: E402
import xbp_native_x87  # noqa: E402
import xbp_native_math  # noqa: E402
import xbp_math_profile  # noqa: E402
import xbp_opt, xbp_shards  # noqa: E402
import xbp_compile, xbp_pgo  # noqa: E402
import xbp_native_c  # noqa: E402
import xbp_tx  # noqa: E402

BASE = REPO / "port" / "base"
RUNTIME = KIT / "runtime"
SHARED = XB / "runtime"
KIT_RUNTIME = ["xbp_late.c", "xbp_x87_wide.c", "xbp_display.c", "xbp_mem.c", "xbp_call.c", "xbp_hook.c", "xbp_xbe.c", "xbp_disc.c", "xbp_disc_root.c", "xbp_disc_io.c", "xbp_kernel.c", "xbp_kernel_mem.c", "xbp_kernel_sync.c",
               "xbp_kernel_io.c", "xbp_kernel_hdd.c", "xbp_kernel_apc.c", "xbp_kernel_xc.c", "xbp_thread.c", "xbp_rewind.c", "xbp_rewind_preview.c", "xbp_state.c", "xbp_state_tape.c", "xbp_hle.c", "xbp_libc.c", "xbp_libc_fmt.c", "xbp_main.c", "console_xbox.c",
               "xbp_cpu.c", "xbp_d3d.c", "xbp_d3d_push.c", "xbp_d3d_push_vtx.c", "xbp_d3d_res.c", "xbp_d3d_state.c", "xbp_d3d_draw.c", "xbp_d3d_gpu.c",
    "xbp_d3d_tex.c", "xbp_d3d_shot.c", "xbp_d3d_vsh.c", "xbp_d3d_query.c", "xbp_d3d_block.c", "xbp_d3d_overlay.c",
    "xbp_d3d_fcap.c", "xbp_d3d_pack.c", "xbp_d3d_scissor.c", "xbp_wide_check.c", "xbp_d3d_passes.c", "xbp_d3d_chan.c", "xbp_d3d_pick.c", "xbp_qa_snapshot.c", "xbp_nv2a_emit.c",
    "xbp_nv2a_combiner.c", "xbp_nv2a_xform.c", "xbp_sj.c", "xbp_dsound.c", "xbp_dsound_mix.c", "xbp_net.c",
               "xbp_net_tunnel.c", "xbp_ma_room.c", "xbp_ma_listing.c", "xbp_ma_socket.c", "xbp_ma_live.c", "xbp_ma_menu.c", "xbp_menu_hide.c"]
SHARED_RUNTIME = [SHARED / n for n in ("xb_kernel_stubs.c", "xb_seg.c", "xb_x87.c", "xb_x87_conv.c", "xb_x87_num.c", "xb_x87_trans.c")]
BASE_LIBS = ["user32.lib", "gdi32.lib", "winmm.lib", "kernel32.lib", "shell32.lib", "advapi32.lib", "ole32.lib", "d3d11.lib",
             "dxgi.lib", "dxguid.lib", "comctl32.lib", "bcrypt.lib", "dbghelp.lib", "ws2_32.lib", "d3dcompiler.lib"]
COMMON_FLAGS = ["/utf-8", "/DNOMINMAX", "/DWIN32_LEAN_AND_MEAN", "/DXBP_PORT", "/DXBP_SOFT_WATCH"]
CXX_FLAGS = ["/std:c++20", "/EHsc", "/permissive-"]
# MSVC's optimiser can take minutes per unit when fast accessors are forced into very large functions.
INLINE_MEM_MAX_BYTES = xbp_x87_block.INLINE_LIMIT


def cstr(s):
    return '"' + str(s).replace("\\", "\\\\").replace('"', '\\"')[:160] + '"'


def write_response(path, args):
    path.write_text("\n".join(subprocess.list2cmdline([str(arg)]) for arg in args), encoding="utf-8")


class Kit:
    def __init__(self, a):
        self.wsdir, self.out = pathlib.Path(a.ws).resolve(), pathlib.Path(a.out).resolve()
        self.game = pathlib.Path(a.game_dir).resolve() if getattr(a, "game_dir", None) else None
        self.passes = a.nativise
        self.guest = getattr(a, "guest_compiler", "auto")
        self.build_args = xbp_pgo.settings(a)
        self.variant = self.out / ("nativise-" + "-".join(sorted(self.passes))) if self.passes else self.out
        self.tx, self.gen, self.obj = self.out / "tx", self.out / "gen", self.variant / "obj"
        for d in (self.tx, self.gen, self.obj):
            d.mkdir(parents=True, exist_ok=True)
        self.wsdir, self.salt = xbp_overlay.overlay(self.wsdir, self.out / "ws", not getattr(a, "no_patches", False))
        self.info = json.loads((self.wsdir / "image.json").read_text(encoding="utf-8"))
        self.gj = json.loads((self.game / "game.json").read_text(encoding="utf-8")) if self.game else {}
        # A title whose D3D library is LTCG-built needs its same-XBE signatures report; game.json may name it for every build.
        named = self.gj.get("xdk_signatures")
        self.signatures = a.xdk_signatures or (str((self.game / named).resolve()) if named else None)
        self.native_lib = getattr(a, "native_lib", None) or self.gj.get("native_lib", "on")
        self.native_x87 = getattr(a, "native_x87", None) or self.gj.get("native_x87", "on")
        self.native_math, self.native_math_functions = xbp_math_profile.load(getattr(a, "native_math", None), self.gj)
        self.native_c = xbp_native_c.NativeC(self.game, getattr(a, "native_c", None), self.gj.get("id", self.info["title_id"]),
                                             self.info.get("xbe_sha256", ""))

        self.native_c.configure(self.gj, self.wsdir)

    def translate(self, jobs):
        libc = xbp_bound.libc_ops(self.game / "lib" / "xdk_functions.tsv") if self.game else {}
        os.environ["XBX86_SETJMP"] = ",".join(f"{a:x}" for a, (op, _n) in sorted(libc.items()) if op == xbp_bound.SETJMP)
        xbp_tx.translate_all(self.wsdir, self.tx, jobs, salt=self.salt)

    # ------------------------------------------------------------------------------------------ tables
    def port(self):
        from xbx86 import func, kernel_exports, workspace
        ws = workspace.Workspace(self.wsdir)
        rows = json.loads((self.tx / "translate.json").read_text(encoding="utf-8"))["rows"]
        cut, notes = xbp_bound.roles(self.game / "lib" / "xdk_functions.tsv", lambda a: func.purge(ws, a))
        xbp_bound.misnamed_thunks(ws, self.game / "lib" / "xdk_functions.tsv", cut, notes)
        arg_regs = {}
        layout = (0, 0, 0, 0)
        if self.signatures:
            sdk_cut, arg_regs = xbp_bound.signature_roles(ws, self.signatures, lambda a: func.purge(ws, a))
            cut.update(sdk_cut)
            layout = xbp_bound.ltcg_backbuffer_layout(ws, self.signatures, sdk_cut)
            notes.append(f"{len(sdk_cut)} verified D3D, DirectSound and XInput entries from the XDK signatures report")
        wrap = xbp_bound.wrapper_roles(ws, self.game / "lib" / "xdk_functions.tsv", lambda a: func.purge(ws, a), cut)
        cut.update(wrap)
        cut.update(xbp_bound.xinput_close(ws, self.game / "lib" / "xdk_functions.tsv", lambda a: func.purge(ws, a), cut))
        passthrough = xbp_bound.resource_passthroughs(ws, lambda a: func.purge(ws, a), cut)
        for a in passthrough:
            cut.pop(a, None)
        ltcg, ltcg_regs = xbp_bound.ltcg_roles(ws, lambda a: func.purge(ws, a), cut)
        cut.update(ltcg)
        arg_regs.update(ltcg_regs)
        sec = xbp_bound.section_roles(self.info["sections"], ws.starts, lambda a: func.purge(ws, a), cut,
                                      self.game / "lib" / "xdk_referenced.tsv", passthrough)
        cut.update(sec)
        notes.extend(xbp_bound.check_library_sections(ws, cut, arg_regs))
        notes = xbp_bound.library_notes(self.info["libs"]) + notes + [f"{len(sec)} unnamed D3D and DSOUND section functions cut",
                                                                     f"{len(wrap)} ambiguous library wrappers named by the method they call"]
        self.stream_vt = xbp_bound.ctor_vtables(ws, self.game / "lib" / "xdk_functions.tsv", "??0CDirectSoundStream@DirectSound@@")
        notes.append(f"DirectSound stream vtables: {[f'+{d} {v:08x}' for d, v in self.stream_vt] or 'not found'}")
        stubs, names = xbp_bound.kernel_stubs(ws), kernel_exports.EXPORTS
        libc = xbp_bound.libc_ops(self.game / "lib" / "xdk_functions.tsv", (self.wsdir / "image.bin").read_bytes(), self.info["base"])
        ents, refused = [], {}
        for a in ws.starts:
            r = rows.get(f"{a:08x}", {"status": "no row", "why": ""})
            ok = r["status"] == "ok"
            if a in stubs and not ok:
                o = stubs[a]
                ents.append((a, False, xbp_bound.ROLE_IDS["kernel_jmp"], o, "jmp " + names.get(o, ("?",))[0]))
            elif a in libc and (not ok or libc[a][0] in xbp_bound.HOST_ALWAYS):
                # Keep the guest body for dashboard and same-image launches.
                keep = ok and libc[a][0] == xbp_bound.LAUNCH
                ents.append((a, keep, xbp_bound.ROLE_IDS["libc"], *libc[a]))
            elif a in cut:
                role, purge, name = cut[a]
                ents.append((a, ok, xbp_bound.ROLE_IDS[role], purge, name))
            elif ok:
                ents.append((a, True, 0, 0, None))
            else:
                refused[f"{a:08x}"] = r.get("why") or r["status"]
                ents.append((a, False, xbp_bound.ROLE_IDS["refused"], 0, refused[f"{a:08x}"]))
        ents = self.native_c.place(ents, refused)
        native = self.native_c.functions
        bound = {e[2] for e in ents}
        xbp_bound.boundary_complete({k for k, v in xbp_bound.ROLE_IDS.items() if v in bound}, self.signatures)
        out = ['#include "xbp.h"', ""] + [f"void {self.native_c.symbol(a)}(XbCpu *c);" for a, ok, *_ in ents if ok]
        out += ["", "const XbpFn xbp_fn_table[] = {"]
        out += [f"    {{0x{a:08x}u, 0x{arg_regs.get(a, 0):08x}u, {self.native_c.symbol(a) if ok else '0'}, "
                f"{role}u, {purge}u, {cstr(name) if name else '0'}}},"
                for a, ok, role, purge, name in ents]
        out += ["};", f"const u32 xbp_fn_count = {len(ents)}u;", ""]
        ex = kernel_exports.EXPORTS
        out += [f"void xb_k_{n}(XbCpu *c);" for o, (n, kind, _) in sorted(ex.items()) if kind == "code"]
        out += ["void (*const xbp_kernel_fns[XBP_KORD_MAX])(XbCpu *c) = {"]
        out += [f"    [{o}] = xb_k_{n}," for o, (n, kind, _) in sorted(ex.items()) if kind == "code"] + ["};"]
        out += ["const char *const xbp_kernel_names[XBP_KORD_MAX] = {"]
        out += [f"    [{o}] = {cstr(n)}," for o, (n, _, _) in sorted(ex.items())] + ["};"]
        data = [o for o, (_, kind, _) in sorted(ex.items()) if kind == "data"]
        out += [f"const u16 xbp_kdata[] = {{{', '.join(map(str, data))}}};", f"const u32 xbp_kdata_n = {len(data)}u;", ""]
        ts = int.from_bytes((self.game / "xbe" / "default.xbe").read_bytes()[0x114:0x118], "little") if (
            self.game / "xbe" / "default.xbe").exists() else self.gj.get("timestamp", 0)
        out += [f"const char xbp_game_id[] = {cstr(self.gj.get('id', self.info['title_id']))};",
                f"const char xbp_game_name[] = {cstr(self.gj.get('name', self.info['title']))};",
                f"const u32 xbp_d3d_index_data_slot = 0x{xbp_bound.index_data_slot(ws, cut):08x}u;",
                f"const u32 xbp_d3d_ambient_slot = 0x{ambient_slot(ws):08x}u;",
                f"const u32 xbp_d3d_tss_slot = 0x{texture_state_slot(ws, cut):08x}u;",
                "const u32 xbp_d3d_device_layout[4] = {" + ", ".join(f"0x{v:08x}u" for v in layout) + "};",
                f"const u32 xbp_d3d_vblank_offset = 0x{xbp_bound.vblank_event_offset(ws, layout):08x}u;",
                f"const u32 xbp_entry = 0x{self.info['entry']:08x}u, xbp_xbe_timestamp = 0x{ts:08x}u;",
                f"const u32 xbp_libc_flsbuf = 0x{xbp_bound.named(self.game / 'lib' / 'xdk_functions.tsv', '_flsbuf'):08x}u;",
                f"const u32 xbp_libc_flswbuf = 0x{xbp_bound.named(self.game / 'lib' / 'xdk_functions.tsv', '_flswbuf'):08x}u;",
                "const u32 xbp_dsound_stream_vt[] = {" + "".join(f"{d}u, 0x{v:08x}u, " for d, v in self.stream_vt) + "0xFFFFFFFFu};",
                f"const u32 xbp_image_base = 0x{self.info['base']:08x}u, xbp_image_size = 0x{self.info['image_size']:08x}u;", ""]
        text = "\n".join(out + xbp_rate_cfg.c_lines(self.gj, native, self.native_c.spec.get("tick_rate")) + xbp_hide_cfg.c_lines(self.gj, bool(native)))
        p = self.gen / "tables.c"
        if not p.exists() or p.read_text(encoding="utf-8") != text:
            p.write_text(text, encoding="utf-8")
        xbp_nativise.write_bindings(self.gen / "direct_bindings.json", text, ents, native, ex)
        self.native_c.mark(self.out)
        by_role = {}
        for _, _, role, _, _ in ents:
            by_role[role] = by_role.get(role, 0) + 1
        info = {"functions": len(ents), "translated": sum(1 for e in ents if e[1]), "cut": len(cut), "refused": refused,
                "roles": {k: by_role.get(v, 0) for k, v in xbp_bound.ROLE_IDS.items()}, "notes": notes,
                "entry": f"{self.info['entry']:08x}"}
        (self.out / "port.json").write_text(json.dumps(info, indent=1), encoding="utf-8")
        print(f"tables: {len(ents)} functions, {info['translated']} translated, {len(cut)} cut at the library boundary "
              f"({', '.join(f'{k} {v}' for k, v in info['roles'].items() if v)}), {len(refused)} refused; entry {info['entry']}")
        for n in notes:
            print("  " + n)

    def build(self, jobs=None):
        from core import check as core_check, paths
        sys.path.insert(0, str(REPO / "port" / "tools"))
        import build_saturn
        import scene_map
        env = core_check.msvc_env(paths.config())
        cl = shutil.which("cl.exe", path=next((v for k, v in env.items() if k.upper() == "PATH"), ""))
        if not cl:
            sys.exit("cl.exe not found in the Visual Studio environment")
        checked = "check" in (self.native_lib, self.native_math, self.native_x87)
        clang = xbp_compile.guest_compiler(self.guest, env, checked)
        plan = xbp_pgo.Plan(self.build_args, clang, env, self.game, checked, self.variant)
        exe = self.variant / "xbp_run.exe"
        sdl = build_saturn.sdl3(self.out / exe.name, "x64-windows")
        base = sorted(BASE.glob("*.c")) + sorted(BASE.glob("*.cpp")) + sorted(BASE.glob("third_party/*.cpp"))
        text, sm = scene_map.scene_map_c({"dir": self.game}, "", "", header=""), self.gen / "scene_map.c"
        if not sm.exists() or sm.read_text(encoding="utf-8") != text:
            sm.write_text(text, encoding="utf-8")
        rows = json.loads((self.tx / "translate.json").read_text(encoding="utf-8"))["rows"]
        tx_c = sorted(self.tx / "c" / f"{a}.c" for a, r in rows.items() if r["status"] == "ok" and int(a, 16) not in self.native_c.functions)
        inline_mem = {s.name for s in tx_c if s.stat().st_size <= INLINE_MEM_MAX_BYTES}
        print(f"inline RAM and x87: {len(inline_mem)} units, {len(tx_c) - len(inline_mem)} large units use reference helpers")
        if "direct_call" in self.passes or (self.gen / "direct_bindings.json").exists():
            tx_c = xbp_nativise.direct_sources(tx_c, self.gen, self.variant / "c")
        pre_x87 = {s.name: s for s in tx_c}  # xbp_native_x87.py reads the text before x87_block
        tx_c = xbp_x87_block.sources(tx_c, inline_mem, self.variant / "x87")
        print(f"native expression and polling blocks: {sum(s.parent == self.variant / 'x87' for s in tx_c)} units")
        digest = self.info.get("xbe_sha256", "")
        if not re.fullmatch("[0-9a-fA-F]{64}", digest):
            raise ValueError("image.json needs the source XBE SHA-256")
        binding = self.gen / "xbe_identity.c"
        text = f'const char xbp_expected_sha256[] = "{digest.lower()}";\n'
        if not binding.exists() or binding.read_text() != text:
            binding.write_text(text, encoding="ascii")
        gen_c, kit_c = sorted(self.gen.glob("*.c")), [RUNTIME / n for n in KIT_RUNTIME] + SHARED_RUNTIME
        strict = [s for s in base if s.name in ("port_addon.c", "port_math.c", "host_menu_extra.cpp", "host_settings.cpp")]
        base = [s for s in base if s not in strict]
        kit_c.extend(strict)
        # Give each add-on's addon.c a distinct object name, even on an incremental build.
        addon_deps = {}
        if self.game and (addons := self.game / "addons").is_dir():
            header = max((p.stat().st_mtime for p in addons.rglob("*.h")), default=0)
            for source in sorted(addons.rglob("*.c")):
                unit = self.obj / ("addon_" + "__".join(source.relative_to(addons).parts))
                if unit in addon_deps:
                    sys.exit(f"ambiguous add-on object name: {unit.stem}")
                include = f'#define XBP_MUTABLE_BORROW 1\n#include "{source.as_posix()}"\n'
                if not unit.exists() or unit.read_text(encoding="utf-8") != include:
                    unit.write_text(include, encoding="utf-8")
                addon_deps[unit] = max(source.stat().st_mtime, header)
                kit_c.append(unit)
        from xbp_bundled import bundle
        unit, modified = bundle(KIT / "addons", self.info.get("xbe_sha256"), self.variant, self.obj, self.game)
        kit_c.append(unit)
        addon_deps[unit] = modified
        tx_c = xbp_native_math.stage(self, tx_c, pre_x87, kit_c, addon_deps, RUNTIME)
        native_units = self.native_c.units(self.obj, [RUNTIME / n for n in ("xbp_main.c", "xbp_rewind.c", "xbp_menu_hide.c", "xbp_hook.c", "xbp_display.c", "console_xbox.c")], addon_deps)
        kit_c += native_units
        tx_c = xbp_hide_cfg.sources(tx_c, self.gj if self.native_c.functions else {}, self.variant)
        incs = [RUNTIME, SHARED, BASE, sdl / "include", self.obj]
        flags = ["/nologo", "/c", "/fp:strict", f"/MP{jobs or ''}", *COMMON_FLAGS, *(f"/I{i}" for i in incs), f"/Fo{self.obj}\\"]
        import lua_kit
        mod_stamp = lua_kit.configure("xbe", self.out, kit_c, flags, self.wsdir / "image.bin", self.game)
        for unit in kit_c:
            addon_deps[unit] = max(mod_stamp, addon_deps.get(unit, 0))
        symbols = self.game / "lib/xdk_functions.tsv" if self.game else None
        load_surface = xbp_bound.named(symbols, "D3DXLoadSurfaceFromMemory") if symbols else 0
        upload = self.obj / "xbp_upload_address.h"
        define = f"#define XBP_LOAD_SURFACE 0x{load_surface:08x}u\n"
        if not upload.exists() or upload.read_text() != define:
            upload.write_text(define, encoding="ascii")
        for unit in [RUNTIME / "xbp_call.c", *native_units]:
            addon_deps[unit] = max(addon_deps.get(unit, 0), upload.stat().st_mtime)
        newest_rhs = max(p.stat().st_mtime for p in RUNTIME.glob("*.h"))
        newest_shs = max(p.stat().st_mtime for p in SHARED.glob("*.h"))
        tx_c = xbp_opt.sources(tx_c, self.info, self.variant / "opt", inline_mem, load_surface)
        tx_c = xbp_shards.bundle(tx_c, inline_mem, self, addon_deps, plan.hot)
        plan.select(tx_c, kit_c, native_units, self.native_c.sources)
        tx_headers = ["xbp.h", "xbp_x87_arith.h", "xbp_dirty.h", "xbp_bulk.h", "xbp_ram_fast.h", "xbp_inline_mem.h", "xbp_inline_x87.h", "xbp_x87_block.h", "xbp_direct_call.h"]
        if plan.active: tx_headers.append("xbp_profile.h")
        if plan.hot: tx_headers.append("xbp_hot.h")
        tx_plain_f, tx_inline_f = ["/W4", "/WX", "/O2" if clang else "/O1"], ["/W4", "/WX", "/O2", "/FIxbp_inline_mem.h", "/FIxbp_inline_x87.h"]
        kit_c_f, kit_cpp_f = ["/W4", "/WX", "/O2", f"/FI{upload}", "/std:c11"], ["/W4", "/WX", "/O2", f"/FI{upload}", *CXX_FLAGS]
        tx_digest = xbp_compile.tx_flags_digest([*COMMON_FLAGS, "/fp:strict"], [RUNTIME / n for n in tx_headers],
                                                [clang, *xbp_compile.CLANG_FLAGS, f"INLINE_MEM_MAX_BYTES={INLINE_MEM_MAX_BYTES}", *tx_plain_f, *tx_inline_f, "/W4", "/WX", "/O2", "/std:c11", *CXX_FLAGS, *plan.stamp(clang)])
        xbp_compile.check_tx_flags(self.variant / "tx_flags.sha256", self.obj, tx_digest, kit_c + gen_c + tx_c + base, plan.active or plan.hot)
        newest_bh = max(p.stat().st_mtime for p in BASE.glob("*.h*"))
        stale = []
        tx_sources = set(tx_c)
        for s in kit_c + base + gen_c + tx_c:
            o = self.obj / (s.stem + ".obj")
            stat = o.stat() if o.exists() else None
            ot = stat.st_mtime if stat and stat.st_size else 0
            if ot < max(s.stat().st_mtime, addon_deps.get(s, 0), newest_shs, newest_rhs if s in gen_c or s in kit_c or s in tx_sources else 0,
                        newest_bh if s in base or s in kit_c else 0):
                stale.append(s)
        t0 = time.time()
        (self.variant / "build.log").write_text("", encoding="utf-8")
        kit_stale, tx_stale = [s for s in stale if s in kit_c or s in gen_c], [s for s in stale if s in tx_sources]
        base_stale = [s for s in stale if s in base]
        batches = [([s for s in kit_stale if s.suffix == ".c"], kit_c_f), ([s for s in kit_stale if s.suffix == ".cpp"], kit_cpp_f),
                   ([s for s in base_stale if s.suffix == ".c"], ["/W4", "/WX", "/O2", "/std:c11"]),
                   ([s for s in base_stale if s.suffix == ".cpp"], ["/W4", "/WX", "/O2", *CXX_FLAGS]),
                   ([s for s in tx_stale if s.name not in inline_mem], tx_plain_f),
                   ([s for s in tx_stale if s.name in inline_mem], tx_inline_f)]
        batches = plan.groups([(fs, opts) for fs, opts in batches if fs], tx_sources)
        warns = xbp_compile.run(cl, flags, batches, self.variant, self.out, env, jobs, len(stale), write_response,
                                clang, tx_sources, plan.extra, unit_timeout=self.build_args.unit_timeout)
        t1 = time.time()
        objs = [self.obj / (s.stem + ".obj") for s in tx_c + gen_c + kit_c + base]
        cmd = plan.command(cl, exe, objs, [*BASE_LIBS, sdl / "lib" / "SDL3.lib"], jobs, write_response)
        rc, log, reason = paths.run_bounded(cmd, 1200, cwd=self.out, env=env)
        (self.variant / "link.log").write_text(log, encoding="utf-8")
        if rc != 0 or reason:
            sys.exit("link failed: " + (reason or "") + "\n" + "\n".join([ln for ln in log.splitlines() if "error" in ln][:25]))
        shutil.copy2(sdl / "bin" / "SDL3.dll", self.variant / "SDL3.dll")
        plan.record(self.variant, tx_digest)
        lw = [ln for ln in log.splitlines() if "warning" in ln]
        print(f"built {exe.name}: {len(stale)} sources compiled in {t1 - t0:.0f} s ({len(warns)} compiler warnings), linked "
              f"{len(objs)} objects ({len(tx_c)} translated units) in {time.time() - t1:.0f} s ({len(lw)} linker warnings)")
        for w in (warns + lw)[:10]:
            print("  " + w.strip()[:200])

    def run(self, iso, seconds):
        from core import paths
        log = self.variant / "run.log"
        for p in (log, pathlib.Path(str(log) + ".stop")):
            p.unlink(missing_ok=True)
        t0 = time.time()
        rc, out, reason = paths.run_bounded([str(self.variant / "xbp_run.exe"), "--headless", "--size", "640x480", "--iso", str(iso),
                                             "--log", str(log), "--seconds", str(seconds)], seconds + 60, cwd=self.variant)
        txt = log.read_text(encoding="utf-8", errors="replace") if log.exists() else out
        keep = [ln for ln in txt.splitlines() if ln.startswith(("STOP", "EXIT", "touched", "kernel", "library", "call stack",
                                                                   "last calls", "registers", "start", "xbe", "tls", "thread",
                                                                   "file", "files", "  not found", "link", "memory", "hw ",
                                                                   "DbgPrint", "indirect", "threads"))]
        print(f"run: exit {rc} {reason or ''} after {time.time() - t0:.0f} s")
        print("\n".join(keep[:80]))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("cmd", choices=["translate", "port", "build", "run", "bringup"])
    ap.add_argument("--ws", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--game-dir")
    ap.add_argument("--xdk-signatures", help="same-XBE D3D signatures CSV including LTCG (default: game.json xdk_signatures, relative to --game-dir)")
    ap.add_argument("--iso")
    ap.add_argument("--jobs", type=int)
    ap.add_argument("--guest-compiler", choices=["msvc", "auto", "clang-cl"], default="auto")
    ap.add_argument("--seconds", type=int, default=15)
    ap.add_argument("--no-patches", action="store_true", help="leave the image as on the disc (xbp_overlay.py's image edits off; function starts are still found)")
    ap.add_argument("--nativise", type=xbp_nativise.parse, default="off",
                    help="build with inline_mem, direct_call, both (all or on), or neither (off, the default)")
    ap.add_argument("--native-lib", type=xbp_native_lib.parse, default=None,
                    help="native answers for matched XDK math routines: on (default, or game.json native_lib), off, or check (both paths, stop on a difference)")
    ap.add_argument("--native-math", type=xbp_native_math.parse, default=None,
                    help="shared maths library answers for the functions game.json native_math lists: off (default), on, or check (both paths, differences counted)")
    ap.add_argument("--native-x87", type=xbp_native_x87.parse, default=None,
                    help="native x87 regions of the game's own functions: off, on (default, or game.json native_x87), or check")
    ap.add_argument("--native-c", choices=["on", "off"], default=None,
                    help="the game's own C in the place of the functions PORT_DIR/native_c/manifest.json lists: on (default when there is one) or off")
    xbp_pgo.options(ap)
    a = ap.parse_args()
    xbp_pgo.validate(ap, a)
    k = Kit(a)
    if a.cmd in ("translate", "bringup"):
        k.translate(a.jobs or 8)
    if a.cmd in ("port", "bringup") or (a.cmd == "build" and (k.native_c.stale(k.out) or xbp_nativise.stale(k.gen))):
        k.port()
    if a.cmd in ("build", "bringup"):
        k.build(a.jobs)
    if a.cmd in ("run", "bringup"):
        k.run(a.iso, a.seconds)


if __name__ == "__main__":
    main()
