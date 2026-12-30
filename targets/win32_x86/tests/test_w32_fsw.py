"""Win32 status proofs over real lifted instructions and strict x64 arithmetic."""
from pathlib import Path
import struct
import subprocess
import sys

import pytest

from test_cxx_eh import fixture
from test_w32_port import HERE, Writer, build
from test_w32_wave_b import PRELUDE
from x86core import func

CORE = HERE.parents[1]/"x86_core"
sys.path.insert(0, str(CORE))
from xbref import x87


def program(root, *hexes, name="_statusfp", opaque=False, extra=None):
    ws = fixture()
    code_at = {4096+i*64: code for i, code in enumerate(hexes)}
    code_at.update(extra or {})
    ws.starts = sorted(code_at)
    ws.functions = {a: {} for a in ws.starts}
    ws.imports = {0x1200: ("msvcrt.dll."+name, "code", None)}
    for a, code in code_at.items():
        data = bytes.fromhex(code)
        ws.buf[a-4096:a-4096+len(data)] = data
    results = {a: func.translate(ws, a) for a in ws.starts}
    for r in results.values():
        assert r.c, r.blockers
    writer = Writer(root)
    if opaque:
        writer.setters[ws.starts[-1]] = 4
    writer.analyse(results, ws.buf)
    for a, r in results.items():
        writer.add(a, r.c, {pc: ws.buf[pc-4096:pc-4096+i.size] for pc, i in r.walk.insns.items()})
    return "\n".join(writer.fast), "\n".join(writer.pending)


def test_status_graph(tmp_path, monkeypatch):
    monkeypatch.setattr(func, "PORT", True)

    def dead(suffix, *other, **kwargs):
        fast, slow = program(tmp_path, "d8c1 "+suffix, *other, **kwargs)
        assert "_dead(" not in slow
        return "xb_fop_st_dead(c, XB_FADD" in fast

    # FCOM defines C1, but cannot clear a sticky PE.
    for read in ("9e", "f6c441", "80e441"):
        assert dead(f"d8d1 dfe0 {read} 31c0 dbe2 c3")
        assert dead(f"9b dfe0 {read} 7402 31c0 31c0 dbe3 c3")
        assert not dead(f"dfe0 {read} f6c020 31c0 dbe3 c3")
        assert not dead(f"dfe0 {read} 7402 31c0 dbe3 c3")
        assert not dead(f"dfe0 {read} b400 dbe3 c3")
    assert dead("dfe0 80e441 b000 dbe3 c3")
    assert not dead("dfe0 f6c441 b000 dbe3 c3")
    assert not dead("dfe0 9e 89c1 31c0 dbe3 c3")
    assert not dead("dfe0 9e 31c0 dbe2 dfe0 f6c402 c3")
    assert dead("dbe2 d9e1 dfe0 c3")
    assert not dead("dbe2 dfe0 c3")
    assert not dead("d8c9 dfe0 f6c020 c3")
    assert dead("7402 d9e1 dbe3 c3")
    assert not dead("7402 dbe3 dfe0 c3")
    # Closed RET, escaped RET, direct kill, mixed callee and unknown call.
    assert dead("c3")
    assert not dead("c3", "dfe0 c3")
    assert dead("e839000000 dfe0 c3", "dbe3 c3")
    assert dead("e839000000 dbe3 c3", "90 c3", "dfe0 c3")
    assert dead("e839000000 dfe0 c3", "e83b000000 c3", "dbe3 c3")
    assert not dead("e839000000 dfe0 c3", "7402 dbe3 c3")
    assert not dead("e839000000 dbe3 c3", "dfe0 f6c020 c3")
    assert not dead("e839000000 dbe3 c3", "dbe3 c3", opaque=True)
    assert not dead("e839000000 dbe3 c3", "e8bbffffff c3")
    assert not dead("ffd0 dbe3 c3", "dfe0 c3")
    assert not dead("ffd0 dbe3 c3")
    for name in ("_statusfp", "_status87", "_clearfp", "_clear87", "_controlfp", "_control87", "unknown"):
        assert not dead("ff1500120000 dbe3 c3", name=name)
    for read in ("dfe0", "dfe0 f6c020", "dfe0 f6c402", "dd38", "d930", "dd30", "8b08", "f7f1"):
        assert not dead(read+" dbe3 c3")
    # Partitioning the emitted C is independent of CFG liveness.
    assert dead("90 "*310+"dbe3 c3")


ROW = struct.Struct("<11Q")


def vectors():
    one = 1 << 63
    terms = [(0, 0), (32768, 0), (0, 1), (32768, 1), (0x7fff, one | (1 << 62) | 17),
             (0x3fff, one), (0x4000, one), (0x4000, one | one >> 1),
             (0xbfff, one | one >> 7), (0x3fc0, one), (0x3fff, one | 2048)]
    for cw in (0x027f, 0x007f, 0x0e7f):
        precision, rc = x87.PREC[cw >> 8 & 3], cw >> 10
        for op, kind in enumerate(("add", "sub", "mul", "div", "sub", "div", "sqrt")):
            for i, a in enumerate(terms):
                for j, b in enumerate(terms):
                    x, y = (b, a) if op in (4, 5) else (a, b)
                    try:
                        result, flags, up = (x87.sqrt(a, precision, rc) if op == 6 else
                                             x87.binop(kind, x, y, precision, rc))
                        order, _, den = x87.compare(result, terms[5])
                    except x87.Unspecified:
                        continue
                    compare = {None: 0x4500 | x87.IE, 0: x87.C3, 1: 0, -1: x87.C0}[order]
                    sw = x87.C0 | x87.C2 | x87.ZE | flags | (x87.C1 if up else 0)
                    yield ROW.pack(cw, op, (i+j) % 8, *a, *b, *result, sw, compare | (x87.DE if den else 0))


@pytest.mark.skipif(sys.platform != "win32", reason="requires x64 Windows")
@pytest.mark.parametrize("version", ["14.38", "14.44", "clang"])
def test_status_runtime(tmp_path, monkeypatch, version):
    monkeypatch.setattr(func, "PORT", True)
    fast, slow = program(tmp_path, "d8f1 dfe0 f6c020 0f94c2 c3", "d8f1 dfe0 f6c402 0f94c2 c3",
                         "d8f1 dd3b c3", "d8f1 d933 c3", "d8f1 dd33 c3",
                         "d8f1 e839000000 c3", "dfe0 c3", "d8f1 ff1500120000 c3",
                         extra={0x1020: "d8f1 d8d2 dfe0 9e 0f92c2 0f9ac6 0f94c3 31c0 dbe2 c3",
                                0x1060: "d8f1 d8d2 dfe0 f6c441 0f94c2 31c0 dbe2 c3",
                                0x10a0: "d8f1 e839000000 c3", 0x10e0: "dbe3 c3"})
    assert fast.count("xb_fop_st_dead(c, XB_FDIV") == 3
    assert "if (w_watch || !W_WRITE(esp - 4u, 4u)) W_BAIL(1u)" in fast
    assert fast.count("xb_fop_st(c, XB_FDIV") == 7
    clang = version == "clang"
    env = build.environment("14.44" if clang else version)
    cc = (Path(env["VCINSTALLDIR"])/"Tools/Llvm/x64/bin/clang-cl.exe" if clang else
          Path(env["VCTOOLSINSTALLDIR"])/"bin/Hostx64/x64/cl.exe")
    flags = ["-Xclang", "-ffp-contract=off", "/clang:-mno-fma"] if clang else []
    for path, code in (("fast.h", fast), ("slow.h", slow)):
        assert len(code.splitlines()) <= 400
        (tmp_path/path).write_text(code+"\n")
    (tmp_path/"probe.c").write_text("\n".join([PRELUDE, "void w_put16(u8 *,u32);",
        "void xb_import(XbCpu *,u32,u32);", '#include "fast.h"', '#include "slow.h"', '#include "w32_fsw_probe.h"']))
    sources = [CORE/"runtime"/f"xb_x87_{suffix}.c" for suffix in ("num", "conv", "chop", "trans")]
    subprocess.run([cc, "/nologo", "/W4", "/WX", "/fp:strict", "/O2", "/std:c11", "/DW32_PORT=1",
                    *flags, f"/I{build.SHARED}", f"/I{build.RUNTIME/'core'}", f"/I{HERE}", f"/I{CORE/'runtime'}",
                    "probe.c", *sources], cwd=tmp_path, env=env, check=True)
    rows = b"".join(vectors())
    assert len(rows) > 2000*ROW.size
    subprocess.run([tmp_path/"probe.exe"], input=rows, cwd=tmp_path, check=True, timeout=30)
