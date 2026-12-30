"""GameCube port kit: translate the whole executable, make each function's port form, build gc_run.exe on the port base,
and run it bounded from the disc's boot (the DOL's entry point, __start, to main).

usage: py -3.12 gen_gc.py translate --ws WORKSPACE --out DIR [--jobs N]   (every catalogue function, judge form; no build)
       py -3.12 gen_gc.py port      --ws WORKSPACE --out DIR --game-dir PORT_DIR   (port form, roles, tables.c)
       py -3.12 gen_gc.py build     --ws WORKSPACE --out DIR --game-dir PORT_DIR   (compile what changed, link DIR/gc_run.exe)
       py -3.12 gen_gc.py run       --ws WORKSPACE --out DIR --game-dir PORT_DIR --iso DISC [--seconds S] [--shot-frames N,N]
       py -3.12 gen_gc.py bringup   (all four, the same options)

PORT_DIR is the game's port folder (outside PortPipeline): game.json {"id", "name", "libraries": {"musyx": [lo, hi]},
"musyx": "cut" | "run"} - what the kit knows of one game by address. Output (DIR): tx/ (the translator's C and its rows),
gen/fn_ADDR.c (port form + thunk gx_ADDR), gen/tables.c, obj/, gc_run.exe, run.log (+ .stop, .touched), port.json.
Roles: a function whose body is one of the SDK's time-base shapes (gc_port_form.time_role) and every entry into the cut
MusyX range from outside it (the snd*/syn* boundary) is answered by the host (runtime/gc_os.c, gc_snd.c), not translated.
PORT_DIR/native_c/manifest.json, if there is one, puts the game's own C in the place of functions (gc_native_c.py).

Nearest existing: targets/xbox360_ppc/port/tools/gen_xbox.py - the Xbox 360 kit's demand loop, which reads an XEX image,
the Xenon translator's port form and Direct3D library boundaries; this one drives the GameCube translator (whose judge
form needs gc_port_form's rewrite) over a DOL and reuses translator/tools/compile_all.py's bounded worker pool.
"""
import argparse
from bisect import bisect_right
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
GC = KIT.parent
REPO = GC.parent.parent
sys.path[:0] = [str(HERE), str(REPO), str(GC / "translator"), str(GC / "translator" / "tools")]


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
import gc_port_form as pf  # noqa: E402
import gc_nativise  # noqa: E402
import gc_typed_calls  # noqa: E402
import gc_native_c  # noqa: E402

BASE = REPO / "port" / "base"
RUNTIME = KIT / "runtime"
KIT_RUNTIME = ["gc_state.c", "gc_rewind.c", "gc_rewind_gpu.c", "gc_rewind_proof.c",
               "gc_mem.c", "gc_mem_pages.c", "gc_call.c", "gc_hook.c", "gc_gx_display.c", "gc_rel.c", "gc_irq.c", "gc_thread.c", "gc_hw.c", "gc_sim.c", "gc_vi.c", "gc_dvd.c", "gc_exi.c", "gc_card.c", "gc_si.c", "gc_dsp.c", "gc_dsp_zelda.c",
               "gc_dsp_zelda_mix.c", "gc_ai.c",
               "gc_musyx_dsp.c", "gc_musyx_stems.c", "gc_os.c",
               "gc_gx_fifo.c", "gc_gx_state.c", "gc_gx_vtx.c", "gc_gx_xf.c", "gc_gx_xf_gpu.c", "gc_gx_xf_table.c", "gc_gx_xf_cull.c", "gc_gx_tex.c", "gc_gx_texcache.c", "gc_gx_texstore.c", "gc_gx_tev.c",
               "gc_gx_shader.c", "gc_gx_d3d.c", "gc_gx_submit.c", "gc_gx_pass.c", "gc_gx_dlcache.c", "gc_gx_efb.c", "gc_gx_fcap.c", "gc_gx_pack.c", "gc_qa_snapshot.c", "gc_gx_logic.c", "gc_gx_shot.c", "gc_gx_trace.c", "gc_wide_check.c",
               "gc_snd.c", "gc_display_options.c", "gc_display_prompt.c", "gc_main.c", "console_gc.c"]
SHARED_RUNTIME = [GC / "runtime" / "tc_ppc.c"]
BASE_LIBS = ["user32.lib", "gdi32.lib", "winmm.lib", "kernel32.lib", "shell32.lib", "advapi32.lib", "ole32.lib", "d3d11.lib",
             "dxgi.lib", "dxguid.lib", "comctl32.lib", "bcrypt.lib", "dbghelp.lib", "ws2_32.lib", "d3dcompiler.lib"]
CXX_FLAGS = ["/std:c++20", "/EHsc", "/permissive-", "/utf-8", "/DNOMINMAX", "/DWIN32_LEAN_AND_MEAN"]
ROLE_IDS = {"tb64": 1, "tb32": 2, "tb_spin": 3, "musyx": 4, **{h: 5 for h in pf.U64_HELPERS}, "irq_off": 6, "irq_on": 7,
            "irq_restore": 8, "ctx_save": 9, "ctx_load": 10, "mtdec": 11, "mfdec": 12}


def merge_main_bodies(bodies, main_path, dol):
    """Preserve known DOL bodies and add entries exposed by REL analysis, including alternate entry points."""
    from gc_callbacks import string_seeds
    known = main_path.read_text(encoding="utf-8").splitlines()
    # Older main-DOL overlays can include speculative pointers alongside the original catalogue.
    extra = {int(line.split()[0], 16) for line in known if line.strip()} - bodies.keys()
    strings = string_seeds(dol, extra)
    known = [line for line in known if line.strip() and int(line.split()[0], 16) not in strings]
    entries = {int(line.split()[0], 16) for line in known if line.strip()}
    added = [f"{a:08x} {lo:08x} {hi:08x}" for a, ranges in bodies.items() if a not in entries for lo, hi in ranges]
    return "\n".join(known + added) + "\n"


class Kit:
    def __init__(self, a):
        self.wsdir, self.out = pathlib.Path(a.ws).resolve(), pathlib.Path(a.out).resolve()
        self.game = pathlib.Path(a.game_dir).resolve() if getattr(a, "game_dir", None) else None
        self.tx, self.gen, self.obj = self.out / "tx", self.out / "gen", self.out / "obj"
        for d in (self.tx, self.gen, self.obj):
            d.mkdir(parents=True, exist_ok=True)
        from ppctranslate import workspace
        self.wsdir = self.overlay(self.wsdir)
        # Harness signatures can hide live registers at an indirect call. Native calls use the executable's ABI.
        self.ws = workspace.Workspace(self.wsdir, generic_signatures=True)
        self.gj = json.loads((self.game / "game.json").read_text(encoding="utf-8")) if self.game else {}
        self.iso = getattr(a, "iso", None)
        self.variant = a.variant
        self.guest_compiler = getattr(a, "guest_compiler", None) or "auto"
        self.nativise = a.nativise if getattr(a, "nativise", None) is not None else gc_nativise.DEFAULT
        self.native = gc_native_c.NativeC(self.game, getattr(a, "native_c", None), self.gj.get("id"), self.ws.binary, self.ws)
        self.native.declared_hooks(self.gj.get("hooks", ()))
        manifest = self.wsdir / "disc" / "link.json"
        self.rels = json.loads(manifest.read_text(encoding="utf-8"))["modules"] if manifest.is_file() else []

    def overlay(self, src):
        """OUT/ws: the judged workspace's files (it is never written) with state/function_bodies.txt given the jump-table
        cases outside every body (as more of the switching function's body) and the bodies of functions named only by
        pointer (gc_callbacks.py). state/pointer_bodies.txt holds what was added, under its version line."""
        from ppctranslate import workspace
        import gc_callbacks
        dst, mark_v = self.out / "ws", "# gc_callbacks v10: exclude unreferenced inline strings\n"
        mark = dst / "state" / "pointer_bodies.txt"
        stale = not mark.exists() or not mark.read_text(encoding="utf-8").startswith(mark_v)
        for rel in ("project.json", "disc", "oracle", "state/function_bodies.txt", "state/catalog.json", "state/code_ranges.txt",
                    "state/target_facts", "harness"):
            s, d = src / rel, dst / rel
            if s.is_dir() and not d.exists():
                shutil.copytree(s, d)
            elif s.is_file() and (not d.exists() or d.stat().st_mtime < s.stat().st_mtime or
                                  (stale and rel == "state/function_bodies.txt")):
                d.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(s, d)
        if stale:
            ws = workspace.Workspace(dst)
            main = dst / "disc" / "port_main_bodies.txt"
            main_text = [(a, a + len(data)) for a, data, is_text in ws.dol.sections
                         if is_text and 0x80000000 <= a < 0x81800000]

            def rel_entry(addr):
                return not any(lo <= addr < hi for lo, hi in main_text)

            if main.is_file():
                body_path = dst / "state" / "function_bodies.txt"
                body_path.write_text(merge_main_bodies(ws.bodies, main, ws.dol), encoding="utf-8")
                ws = workspace.Workspace(dst)
            cases = gc_callbacks.switch_bodies(ws.dol, ws.bodies)
            known = {a: ws.bodies.get(a, []) + cases.get(a, []) for a in set(ws.bodies) | set(cases)}
            extra = gc_callbacks.pointer_bodies(ws.dol, known)
            lines = [f"{a:08x} {lo:08x} {hi:08x}" for d in (cases, extra) for a, rs in sorted(d.items())
                     if not main.exists() or rel_entry(a) for lo, hi in rs]
            text = "".join(ln + "\n" for ln in lines)
            mark.write_text(mark_v + text, encoding="utf-8")
            with (dst / "state" / "function_bodies.txt").open("a", encoding="utf-8") as f:
                f.write("\n" + text)
            print(f"overlay workspace: {sum(map(len, cases.values()))} runs of switch cases given to {len(cases)} functions, "
                  f"{len(extra)} functions named only by pointer added", flush=True)
        return dst

    # ------------------------------------------------------------------------------------------ translate
    def translate(self, jobs):
        import compile_all
        from ppctranslate import returns
        returns.analyse(self.ws, self.tx / "cache", log=print)
        kinds = returns.kinds_path(self.ws, self.tx / "cache").stem  # the translator's code, the bodies and DP's meta
        old = self.tx / "translate.json"
        have = json.loads(old.read_text(encoding="utf-8")) if old.exists() else {}
        body = {f"{a:08x}": " ".join(f"{lo:08x}-{hi:08x}" for lo, hi in rs) for a, rs in self.ws.bodies.items()}
        have = {a: r for a, r in have.items() if r.get("body", body.get(a)) == body.get(a) and r.get("kinds") == kinds and
                (r.get("body") or len(self.ws.bodies.get(int(a, 16), [])) < 2)}  # a body or translator change: again
        addrs = [f"{a:08x}" for a in sorted(self.ws.bodies) if f"{a:08x}" not in have]  # what is new since the last translate
        t0 = time.time()
        rows = {**have, **(compile_all.translate_all(self.wsdir, addrs, self.tx, jobs, 900, generic_signatures=True)
                           if addrs else {})}
        for a, r in rows.items():
            r["body"], r["kinds"] = body.get(a, ""), kinds
        (self.tx / "translate.json").write_text(json.dumps(rows, indent=0), encoding="utf-8")
        st = {}
        for r in rows.values():
            st[r["status"]] = st.get(r["status"], 0) + 1
        print(f"translated {len(rows)} functions in {time.time() - t0:.0f} s: {st}", flush=True)

    # ------------------------------------------------------------------------------------------ port form
    def port(self):
        rows = json.loads((self.tx / "translate.json").read_text(encoding="utf-8"))
        dol, ent = self.ws.dol, self.ws.dol.entry
        lib = {k: (int(v[0], 16), int(v[1], 16)) for k, v in self.gj.get("libraries", {}).items()}
        cut = self.gj.get("musyx", "cut") == "cut" and "musyx" in lib
        roles, fns, refused, srcs = {}, [], {}, {}
        for a in sorted(self.ws.bodies):
            r = rows.get(f"{a:08x}")
            role = (pf.time_role(dol, self.ws.bodies[a]) or pf.helper_role(dol, self.ws.bodies[a]) or
                    pf.os_role(dol, self.ws.bodies[a]))
            if role:
                roles[a] = (role, pf.spin_ticks(dol, self.ws.bodies[a]) if role == "tb_spin" else
                            pf.U64_HELPERS.index(role) if role in pf.U64_HELPERS else 0)
                if role not in pf.WRAPPED:
                    continue
            if not r or r["status"] not in ("ok", "lint"):
                refused[f"{a:08x}"] = (r or {}).get("why") or (r or {}).get("status", "no row")
                continue
            src = (self.tx / "c" / f"{a:08x}.c").read_text(encoding="utf-8")
            srcs[a] = pf.paired_return(self.ws, a, src)
        if cut:
            lo, hi = lib["musyx"]
            for a, s in srcs.items():
                if not lo <= a < hi:
                    for t in pf.call_targets(s):
                        if lo <= t < hi and t not in roles:
                            roles[t] = ("musyx", 0)
        rel_sections = sorted((int(s["addr"], 16), int(s["addr"], 16) + s["size"]) for m in self.rels for s in m["sections"])
        rel_text = sorted((int(s["addr"], 16), int(s["addr"], 16) + s["size"])
                          for m in self.rels for s in m["sections"] if s["exec"])
        incoming = re.compile(r"\brd(?:8|16|32|64|f32|f64)\(0x817fe0(?:0[89a-f]|[1-9a-f][0-9a-f])u\)")
        readers = {a for a, src in srcs.items() if incoming.search(src)}
        for a, s in srcs.items():
            slot = bisect_right(rel_text, (a, 1 << 32)) - 1
            sections = rel_sections if slot >= 0 and a < rel_text[slot][1] else ()
            size = pf.frame_size(dol, self.ws.bodies[a])
            s = pf.stack_arguments(self.ws, a, s, readers, size)
            if sections:
                s = pf.joined_return(self.ws, a, s)
            text, why = pf.port_form(s, a, size, sections, pf.stack_align(dol, self.ws.bodies[a]))
            if why:
                refused[f"{a:08x}"] = f"port form: {why}"
                srcs[a] = None
                continue
            fns.append(a)
            srcs[a] = text
        fns = self.native.place(fns, self.ws.bodies, roles, refused)
        # The table index and static target come from the same ordered list. The generic call path owns roles and RELs.
        direct = {a: i for i, a in enumerate(fns) if a not in roles and 0x80000000 <= a < 0x81800000}
        typed = gc_typed_calls.prepare(srcs, direct, self.native.functions) if "direct_call" in self.nativise else {}
        have = {f"fn_{a:08x}.c" for a in fns if a not in self.native.functions}
        for a in fns:
            text = srcs.pop(a, None)
            if a in self.native.functions:
                continue
            if self.nativise:
                text = gc_nativise.apply(text, self.nativise, direct, self.native.symbol, typed)
            dst = self.gen / f"fn_{a:08x}.c"
            if not dst.exists() or dst.read_text(encoding="utf-8") != text:
                dst.write_text(text, encoding="utf-8")
        for p in self.gen.glob("fn_*.c"):
            if p.name not in have:
                p.unlink()
        sp = pf.stack_top(dol, ent) or 0
        self.write_tables(fns, roles, ent, sp, lib)
        data_only = [m["name"] for m in self.rels if not any(s["exec"] and s["size"] for s in m["sections"])]
        print(f"linked RELs: {len(self.rels)} total, {len(self.rels) - len(data_only)} with code, "
              f"{len(data_only)} data-only", flush=True)
        for name in data_only:
            print(f"  data-only REL: {name}")
        info = {"functions": len(self.ws.bodies), "port_form": len(fns), "roles": {f"{a:08x}": r for a, (r, _) in roles.items()},
                "refused": refused, "entry": f"{ent:08x}", "stack_top": f"{sp:08x}", "musyx": "cut" if cut else "run",
                "nativise": self.nativise or []}
        if self.native.functions:
            info["native_c"] = [f"{a:08x}" for a in sorted(self.native.functions)]
        (self.out / "port.json").write_text(json.dumps(info, indent=1), encoding="utf-8")
        self.native.mark(self.out)
        print(f"port form: {len(fns)} functions, {len(roles)} host roles, {len(refused)} refused; entry {ent:08x}, "
              f"stack top {sp:08x}, MusyX {info['musyx']}" +
              (f", {len(self.native.functions)} native_c" if self.native.functions else ""), flush=True)
        for k, v in list(refused.items())[:12]:
            print(f"  refused {k}: {v[:120]}")

    def write_tables(self, fns, roles, entry, sp, lib):
        out = ['#include "gc_port.h"', ""]
        name = self.native.symbol
        out += [f"void {name(a)}(const TcArgs *a, GcRet *o);" for a in fns]
        out += ["", "const GcFn gc_fn_table[] = {"]
        have = set(fns)
        out += [f"    {{0x{a:08x}u, {name(a)}, {ROLE_IDS[roles[a][0]] if a in roles else 0}, {roles[a][1] if a in roles else 0}u}},"
                for a in fns]
        rest = [(a, r, n) for a, (r, n) in sorted(roles.items()) if a not in have]
        out += [f"    {{0x{a:08x}u, 0, {ROLE_IDS[r]}, {n}u}}," for a, r, n in rest] or ["    {0, 0, 0, 0}"]
        out += ["};", f"const unsigned gc_fn_count = {len(fns) + len(rest)};", ""]
        rels = []
        for m in self.rels:
            vi, vs = m.get("discriminator", (0, 0))
            rels += [(int(s["addr"], 16), m["module_id"], s["index"], s["size"], int(s["exec"]), vi, vs)
                     for s in m["sections"]]
        section_rows = [f"    {{{mod}u, {idx}u, 0x{addr:08x}u, {size}u, {code}u, {vi}u, {vs}u}},"
                        for addr, mod, idx, size, code, vi, vs in sorted(rels)]
        out += ["const GcRelSection gc_rel_sections[] = {", *(section_rows or ["    {0}"]), "};",
                f"const unsigned gc_rel_section_count = {len(rels)};", ""]
        mlo, mhi = lib.get("musyx", (0, 0))
        out += [f'const char gc_game_id[] = "{self.gj.get("id", "")}";', f'const char gc_game_name[] = "{self.gj.get("name", "GameCube")}";',
                f"const u32 gc_entry = 0x{entry:08x}u;", f"const u32 gc_stack_top = 0x{sp:08x}u;",
                f"const u32 gc_musyx_lo = 0x{mlo:08x}u, gc_musyx_hi = 0x{mhi:08x}u;",
                f'const int gc_dsp_ax = {int(self.gj.get("dsp") == "ax")};',
                f'const int gc_dsp_zelda = {int(self.gj.get("dsp") == "zelda")};', ""]
        text = "\n".join(out)
        p = self.gen / "tables.c"
        if not p.exists() or p.read_text(encoding="utf-8") != text:
            p.write_text(text, encoding="utf-8")

    # ------------------------------------------------------------------------------------------ build
    def disc_identity(self):
        """Hash the physical DOL, never the linked REL workspace or a selected payload."""
        project = self.ws.project
        boot = project.get("boot_dol")
        link = self.wsdir / "disc" / "link.json"
        reference = (json.loads(link.read_text(encoding="utf-8"))["main_dol"]["sha256"] if link.exists()
                     else project["binary_sha256"])
        record = self.wsdir / "disc" / "disc.json"
        if "disc_identity" in project:
            info = project["disc_identity"]
        elif record.exists() and not boot:
            meta = json.loads(record.read_text(encoding="utf-8"))
            info = dict(meta["main_dol"], version=meta["header"]["version"])
        else:
            # Older staged REL workspaces lack a revision. Use only a disc whose
            # translated executable matches the workspace, never infer revision 0.
            from gc_port_rels import gcdisc
            candidates = [pathlib.Path(self.iso)] if self.iso else []
            if not candidates and self.game:
                root = self.game.parent
                candidates = [p for d in (root, root / "ISOs", root / ".work/disc") if d.is_dir()
                              for p in d.iterdir() if p.suffix.lower() in (".iso", ".gcm", ".ciso")]
            identities = set()
            for path in candidates:
                disc = gcdisc.Disc(path)
                try:
                    if disc.header()["game_id"] != self.gj.get("id"):
                        continue
                    dol = disc.dol()
                    selected = disc.read(boot["offset"], boot["size"]) if boot else dol
                    if gcdisc.sha(selected) == reference:
                        identities.add((disc.head[7], len(dol), gcdisc.sha(dol)))
                finally:
                    disc.close()
            if len(identities) != 1:
                raise ValueError("supply --iso for the exact disc used to stage this GameCube workspace")
            return identities.pop()
        if not boot and info["sha256"] != reference:
            raise ValueError("disc metadata does not match the translated main DOL")
        return info["version"], info["size"], info["sha256"]

    def build(self, jobs=None):
        import gc_build
        rev, size, digest = self.disc_identity()
        if not 0 <= rev <= 255 or not 256 <= size <= 0xffffffff or not re.fullmatch("[0-9a-f]{64}", digest):
            raise ValueError("invalid GameCube revision or main DOL identity")
        path = self.gen / "disc_identity.c"
        text = ('#include "gc_port.h"\n'
                f'const u32 gc_disc_revision = {rev}u, gc_main_size = {size}u;\n'
                f'const char gc_main_sha256[] = "{digest}";\n')
        if not path.exists() or path.read_text() != text:
            path.write_text(text, encoding="ascii")
        gc_build.build(self, BASE, RUNTIME, GC, REPO, KIT_RUNTIME, SHARED_RUNTIME, CXX_FLAGS, BASE_LIBS, jobs)

    # ------------------------------------------------------------------------------------------ run
    def run(self, iso, seconds, shots=None, script=None, card=None):
        from core import paths
        log = self.out / "run.log"
        for p in (log, pathlib.Path(str(log) + ".stop")):
            p.unlink(missing_ok=True)
        t0 = time.time()
        rc, out, reason = paths.run_bounded([str(self.out / "gc_run.exe"), "--headless", "--size", "640x480", "--iso", str(iso),
                                             "--log", str(log), "--seconds", str(seconds)] + (["--shot-frames", shots] if shots else []) +
                                            (["--input", script] if script else []) + (["--card", card] if card else []),
                                            seconds + 60, cwd=self.out)
        txt = log.read_text(encoding="utf-8", errors="replace") if log.exists() else out
        keep = [ln for ln in txt.splitlines() if ln.startswith(("STOP", "EXIT", "touched", "calls", "hw ", "gx ", "musyx", "dvd",
                                                                   "call stack", "last calls", "start", "boot", "os ",
                                                                   "irq", "thread", "vi:", "gx frame", "shot", "si:"))]
        print(f"run: exit {rc} {reason or ''} after {time.time() - t0:.0f} s")
        print("\n".join(keep[:60] + [ln for ln in keep[60:] if ln.startswith(("shot", "STOP", "EXIT"))]))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("cmd", choices=["translate", "port", "build", "run", "bringup"])
    ap.add_argument("--ws", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--game-dir")
    ap.add_argument("--iso")
    ap.add_argument("--jobs", type=int)
    ap.add_argument("--guest-compiler", choices=("auto", "msvc", "clang-cl"), help="release guest code only (default: auto prefers clang-cl)")
    ap.add_argument("--nativise", type=gc_nativise.parse, metavar="off|PASS[,PASS]",
                    help="port-form passes: inline_mem,direct_call (default: direct_call, disable with off)")
    ap.add_argument("--native-c", choices=["on", "off"],
                    help="the functions of PORT_DIR/native_c/manifest.json in place of the translated ones (default: on if it is there)")
    ap.add_argument("--seconds", type=int, default=15)
    ap.add_argument("--shot-frames", help="frames (XFB copies, from 1) to save as OUT/shots/frame_NNNN.png, e.g. 60,120,240")
    ap.add_argument("--input", help="the base's pad script for the run: [Pn.]NAME@FRAME[+N],... (e.g. START@1400+6)")
    ap.add_argument("--card", help="Slot A raw image or comma-separated GCI paths")
    mode = ap.add_mutually_exclusive_group()
    for flag in ("asan", "checked"):
        mode.add_argument("--" + flag, dest="variant", action="store_const", const=flag)
    a = ap.parse_args()
    k = Kit(a)
    if a.cmd in ("translate", "bringup"):
        k.translate(a.jobs or 8)
    rebuild = a.cmd in ("build", "run") and (a.nativise is not None or a.native_c is not None or
                                           a.cmd == "build" and k.native.stale(k.out))
    if rebuild and a.nativise is None and (k.out / "port.json").exists():  # the passes stay as the port form had them
        k.nativise = tuple(json.loads((k.out / "port.json").read_text(encoding="utf-8")).get("nativise", []))
    if a.cmd in ("port", "bringup") or rebuild:
        k.port()
    if a.cmd in ("build", "bringup") or rebuild or (a.cmd == "run" and a.guest_compiler):
        k.build(a.jobs)
    if a.cmd in ("run", "bringup"):
        k.run(a.iso, a.seconds, a.shot_frames, a.input, a.card)


if __name__ == "__main__":
    main()
