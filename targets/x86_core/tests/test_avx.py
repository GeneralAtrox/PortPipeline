"""Differential tests for the Win32 AVX subset. Only fixed test bytes go to the CPU."""
from pathlib import Path
import os
import random
import shutil
import struct
import subprocess
import sys
from types import SimpleNamespace

import pytest

CORE = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(CORE), str(CORE/"translator")]
from xbref import machine, vectors  # register instruction implementations
from x86core import decode, func, wide


def cases():
    # VL128 conversions first, then every register and addressing form
    # encountered by the scan, copy, fill and conversion helpers.
    yield from ("62f1fe08e6c0 62f17d087ac0 c4e37922c201 c5f96ec1 c5f1efc9 c5f57401 c5f877 c5fdd7c0 "
                "c5f57507 c4e27100c0 c4e37d18c001 c5f96ec8 c5f9efc0 c5f457c9 c5f57502 "
                "c4e27918c0 c4e37916c201 c5f97ec0").split()
    for prefix, modrm in (("c5fe6f", "02 4a20 5240 5a60 a280000000 aaa0000000 b2c0000000 bae0000000"),
                          ("c5fde7", "01 4920 5140 5960 a180000000 a9a0000000 b1c0000000 b9e0000000"),
                          ("c5fe7f", "01 4920 5140 5960 4120 4140 4160")):
        for arg in modrm.split():
            yield prefix + arg
    yield from ("c5fdefc1 c5f857c1 c5f974c1 c5f975c1 c5f9d7c1 c4e27d1807 c4e27500c2 c4e37518c200 "
                "c4e3791607ff c4e371220703 c5fa6fc1 c5fa7fc1 c5f97e07 c5f96e07 c5f9e707").split()


def instruction(raw):
    b = bytes.fromhex(raw)
    ins = decode.decode(b, 0, 0x401000)
    assert not ins.mn and ins.size == len(b)
    wide.meaning(SimpleNamespace(buf=b, base=ins.addr), ins)
    assert ins.mn
    return ins


@pytest.mark.parametrize("raw", ["c400", "c500", "6200"])
def test_legacy(raw):
    ins = decode.decode(bytes.fromhex(raw), 0, 0)
    assert ins.size == 2 and not (ins.why or "").startswith("avx ")


@pytest.mark.parametrize("raw", ["c5fc77", "c5f177", "c5f57ec0", "c5fdd700", "c5fde7c1",
                                 "c4e37918c001", "c4e37d16c001", "c4e1796f01", "f0c5f877",
                                 "62f1fe09e6c0", "62f17d087a00", "c4e37d18c0"])
def test_reject(raw):
    with pytest.raises((decode.Undecodable, IndexError)):
        decode.decode(bytes.fromhex(raw), 0, 0)


def inputs():
    rng = random.Random(82)
    for i in range(32):
        v = [rng.getrandbits(32) for _ in range(128)]
        if i < 16:
            v[:4] = [[0xffffffff, 0x7fffffff, 0, 0x80000000], [1, 0x00200000, 3, 0xffe00000],
                     [0x5f000000, 0xdf000000, 0x80000000, 0], [0x3fc00000, 0xc0300000, 1, 0]][i//4]
        if i == 20:
            v[:16] = [0]*16
            v[64:72] = [0]*8
        if i == 21:
            v[:8] = [0x80808080]*8
        yield [0x1f80 | (i % 4 << 13) | (64 if i & 4 else 0), rng.getrandbits(32),
               machine.SCR_BASE, machine.SCR_BASE, *v]


def reference(ins, row):
    mx, eax, ecx, edx, *v = row
    m = machine.Machine(b"", 0x401000, bytes(0x14000))
    m.reset(machine.Vec([eax, ecx, edx, 0, 0, 0, machine.SCR_BASE], 0, [0]*16, [0]*8))
    m.mxcsr = mx
    for j in range(8):
        m.xmm[j], m.ymm_hi[j] = v[8*j:8*j+4], v[8*j+4:8*j+8]
    m.scr[:256] = struct.pack("<64I", *v[64:])
    machine.OPS[ins.mn](m, ins)
    return [m.mxcsr, *m.r[:3], *(x for j in range(8) for x in m.xmm[j]+m.ymm_hi[j]),
            *struct.unpack("<64I", m.scr[:256])]


@pytest.mark.parametrize("raw", list(cases()))
def test_vector(raw):
    ins = instruction(raw)
    assert func.lift_one(ins)[0]
    reference(ins, next(inputs()))


def asm(lines):
    return "".join("__asm { " + line + " }\n" for line in lines)


def emit(raw):
    return [f"_emit {b}" for b in bytes.fromhex(raw)]


def build(tmp_path, compiler):
    src = (CORE/"tests/avx_probe.c").read_text()
    translated, probes = [], []
    for k, raw in enumerate(cases()):
        ins = instruction(raw)
        translated.append(f"case {k}: {{ {func.lift_one(ins)[0]} }} break;")
        if k < 2:
            continue
        lines = ["mov eax, r_ax", "mov ecx, r_cx", "mov edx, r_dx", "lea edi, data_words"]
        mem = next((o for o in ins.ops if o[0] == "m"), None)
        if mem and mem[1] != 7:
            lines.append(f"lea {decode.REG32[mem[1]]}, data_words")
        lines += emit(raw) + ["mov r_ax, eax"]
        if ins.ops and ins.ops[0][0] == "r" and ins.ops[0][1] == 2:
            lines.append("mov r_dx, edx")
        probes.append(f"case {k}:\n" + asm(lines) + "break;")
    for name, op in (("load", "6f"), ("save", "7f")):
        lines = ["lea esi, lanes"]
        for j in range(8):
            lines += emit("c5fe"+op+bytes([0x86+8*j]).hex()+struct.pack("<I", 32*j).hex())
        if name == "save":
            lines += emit("c5f877") + ["sfence"]
        src = src.replace("/* "+name+" */", asm(lines))
    src = src.replace("/* statements */", "\n".join(translated)).replace("/* probes */", "\n".join(probes))
    (tmp_path/"avx.c").write_text(src)
    subprocess.run([compiler, "/nologo", "/W4", "/WX", "/fp:strict", "/O2", f"/I{CORE/'runtime'}",
                    f"/I{CORE.parent/'win32_x86/runtime'}", "avx.c"], cwd=tmp_path, check=True)


@pytest.mark.skipif(not shutil.which("cl"), reason="MSVC developer prompt required")
def test_compiled_avx(tmp_path):
    build(tmp_path, os.getenv("AVX_CC", "cl"))
    x86 = os.getenv("VSCMD_ARG_TGT_ARCH") == "x86"
    for mode in [0, 1]:
        jobs = [(k, raw, row) for k, raw in enumerate(cases()) if not mode or (k >= 2) == x86 for row in inputs()]
        payload = b"".join(struct.pack("<135I", mode, k, machine.SCR_BASE, *row) for k, _, row in jobs)
        out = subprocess.run([tmp_path/"avx.exe"], input=payload, capture_output=True, check=True)
        assert len(out.stdout) == 528*len(jobs)
        for (_, raw, row), got in zip(jobs, struct.iter_unpack("<132I", out.stdout)):
            expected = reference(instruction(raw), row)
            assert list(got) == expected, (mode, raw, row[:8])
        print("hardware" if mode else "translated", len(jobs))
