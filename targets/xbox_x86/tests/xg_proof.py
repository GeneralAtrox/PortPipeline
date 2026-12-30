"""Headless XG proof against freshly translated units. Run in a VS developer shell:
py -3.12 targets/xbox_x86/tests/xg_proof.py PORT/recomp/ws [--clang] [--asan] [--optimized] [--bench]
No game build. Use the 32-bit developer shell for MSVC x86.
"""
import argparse
import os
from pathlib import Path
import subprocess
import sys
import tempfile

X = Path(__file__).resolve().parents[1]
R = X / "port/runtime"
os.environ["XBX86_PORT"] = "1"
sys.path[:0] = [str(X / "translator"), str(X / "port/tools")]
from xbx86 import func, workspace
import xbp_math_profile as profile
import xbp_opt
import xbp_x87_block
import xbp_xg as xg


def generate(path, tmp, optimized):
    ws = workspace.Workspace(path)
    # The port catalogue also contains discovered starts and split helpers.
    # Keep the original unmodified image as the sole source of bytes.
    built = path.parent / "build/ws"
    if (built / "catalog_inputs.json").is_file():
        catalog = workspace.Workspace(built)
        assert catalog.info["xbe_sha256"] == ws.info["xbe_sha256"]
        ws.starts, ws.functions = catalog.starts, catalog.functions
    starts = set(ws.starts)
    found = dict(xg.discover(ws.buf, ws.info, starts, set()))
    assert found
    entries = set()
    cases = []
    init = set()
    for a, e in found.items():
        kind = profile.ROUTINES[e["routine"]]["xg"]
        values = xg.match(kind, ws.buf, ws.info, a, (), starts)
        for k, addr in values.items():
            if k in xg.BODIES or k == "tail":
                entries.add(addr)
                assert not xg.match(kind, ws.buf, ws.info, a, {addr}, starts)
            else:
                o = addr - ws.base
                init.add(f"wr32({addr}u, {int.from_bytes(ws.buf[o:o+4], 'little')}u);")
            # Corrupt each dependency separately (including constants).
            mutated = bytearray(ws.buf)
            mutated[addr-ws.base] ^= 1
            assert not xg.match(kind, mutated, ws.info, a)
        n = xg.BODIES[kind][0]
        for off in [16, n-1, *xg.BODIES[kind][3]]:
            mutated = bytearray(ws.buf)
            mutated[a-ws.base+off] ^= 1
            assert not xg.match(kind, mutated, ws.info, a)
        cases.append(f'    {{"{kind}", {a}u, &cfg_{a:08x}, xb_fn_{a:08x}, raw_{a:08x}}},')
    crt = {}
    for key, (length, _) in profile.CRT.items():
        crt[key] = [a for a in sorted(starts) if profile.is_body(profile.ROUTINES[key], ws.buf, ws.info, a)
                    and not any(t in starts for t in range(a+1, a+length))]
        entries.update(crt[key])
    raw = []
    for a in sorted(entries):
        p = tmp / f"{a:08x}.c"
        text = func.translate(ws, a).c
        assert text, hex(a)
        p.write_text(text)
        raw.append(p)
    eligible = {p.name for p in raw if p.stat().st_size <= xbp_x87_block.INLINE_LIMIT}
    tx = xbp_x87_block.sources(raw, eligible, tmp / "blocks") if optimized else raw
    paths = {int(p.stem, 16): p for p in tx}
    assert dict(xg.discover(ws.buf, ws.info, paths, set())) == found
    truncated = tmp / "truncated.c"
    for addr, entry in found.items():
        kind = profile.ROUTINES[entry["routine"]]["xg"]
        last = xg.match(kind, ws.buf, ws.info, addr, (), paths).get("tail", addr) if kind == "ctor" else addr
        truncated.write_text(paths[last].read_text().split(" ret */")[0])
        assert not xg.match(kind, ws.buf, ws.info, addr, (), paths | {last: truncated})
    for key, addresses in crt.items():
        for a in addresses:
            length, _ = profile.CRT[key]
            assert profile.complete_crt(key, paths, a, ())
            assert not profile.complete_crt(key, paths, a, {a+1})
            truncated.write_text(paths[a].read_text().split(" ret */")[0])
            assert not profile.complete_crt(key, paths | {a: truncated}, a, ())
            mutated = bytearray(ws.buf)
            mutated[a-ws.base+length-1] ^= 1
            assert not profile.is_body(profile.ROUTINES[key], mutated, ws.info, a)
            found[a] = {"routine": key}
    native, _ = profile.sources(tx, path, found, tmp / "native", "on")
    if optimized:
        tx = xbp_opt.sources(tx, ws.info, tmp / "opt", eligible, 0)
        native = xbp_opt.sources(native, ws.info, tmp / "opt_native", eligible, 0)
    header = []
    table = []
    files = []
    for p in tx + native:
        key = p.stem
        prefix = '#include "xbp_inline_mem.h"\n#include "xbp_inline_x87.h"\n' if optimized and p.name in eligible else ""
        text = prefix + p.read_text()
        if p in native:
            # Expose the very descriptor the generated entry uses.
            text = text.replace(f"static const XbpXg xg_{key}_cfg", f"const XbpXg cfg_{key}")
            text = text.replace(f"&xg_{key}_cfg", f"&cfg_{key}")
            header += [f"extern const XbpXg cfg_{key};", f"void xb_fn_{key}(XbCpu *);"]
            name = f"native_{key}"
        else:
            name = f"raw_{key}"
            text = text.replace(f"xb_fn_{key}(", name + "(")
            header.append(f"void {name}(XbCpu *);")
            table.append(f"    {{0x{key}u, 0, {name}, 0, 0, NULL}},")
        dest = tmp / (name + ".c")
        dest.write_text(text)
        files.append(dest)
    for key, name in [("xbox.crt.ftol2", "conversions"), ("xbox.crt.math_exit", "exits")]:
        if crt[key]:
            header += [f"#define HAVE_{name.upper()} 1", f"static const struct {{ Fn native, tx; }} {name}[] = {{"]
            header += [f"    {{xb_fn_{a:08x}, raw_{a:08x}}}," for a in crt[key]]
            header += ["};"]
    header += ["const XbpFn xbp_fn_table[] = {", *table, "};", "static Case cases[] = {", *cases, "};",
               "static void constants(void) {", *sorted(init), "}"]
    (tmp / "fixture.h").write_text("\n".join(header) + "\n")
    return files


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("ws", type=Path)
    for flag in ("clang", "asan", "optimized", "bench"):
        ap.add_argument("--" + flag, action="store_true")
    a = ap.parse_args()
    with tempfile.TemporaryDirectory() as directory:
        tmp = Path(directory)
        sources = generate(a.ws, tmp, a.optimized)
        sources += sorted((X / "runtime").glob("xb_x87*.c"))
        sources += [R / "xbp_math.c", R / "xbp_xg.c", R / "xbp_x87_wide.c", X / "tests/test_xg.c"]
        flags = ["/nologo", "/W4", "/WX", "/O2", "/fp:strict", "/std:c11", "/Gy", "/DXBP_PORT", "/MD"]
        if a.clang:
            flags += ["--target=i686-pc-windows-msvc"] if os.getenv("VSCMD_ARG_TGT_ARCH") == "x86" else []
        if a.asan:
            flags += ["/fsanitize=address", "/Z7"]
        flags += ["/I" + str(p) for p in (tmp, R, X / "runtime", X.parents[1] / "port/base")]
        compiler = "clang-cl" if a.clang else "cl"
        # The unrelated D3DX routines in xbp_math.c depend on port_math.
        # Its prologue contains a slash-star glob. Isolate that one diagnostic.
        base = X.parents[1] / "port/base/port_math.c"
        extra = ["-Wno-comment"] if a.clang else []
        subprocess.run([compiler, *flags, *extra, "/c", str(base)], cwd=tmp, check=True)
        args = [compiler, *flags, "port_math.obj", *map(str, sources), "/Fexg.exe", "/link", "/OPT:REF", "/WX"]
        subprocess.run(args, cwd=tmp, check=True)
        subprocess.run([tmp / "xg.exe"] + (["bench"] if a.bench else []), cwd=tmp, check=True)


if __name__ == "__main__":
    main()
