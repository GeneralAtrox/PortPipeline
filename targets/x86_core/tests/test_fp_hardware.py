"""Execute the same instruction bytes in MASM and through the x86 C lifter.

Unlike the inline x87 software vectors this observes the CPU's exception
priority, saved fault context and write suppression, including unmasked FP.
"""
from pathlib import Path
import os
import subprocess
import sys

import pytest

CORE = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(CORE/"translator"))
sys.path.insert(0, str(CORE.parent/"win32_x86/port/tools"))
from x86core import decode, wide
from x86core.lift_one import lift_one
import w32_build


def instructions():
    for prefix in ("", "66"):
        for opcode in ("2e", "2f"):
            yield prefix+"0f"+opcode+"c1"
    for prefix in ("f3", "f2", "", "66"):
        for pred in range(8):
            yield prefix+"0fc2c10"+str(pred)
        for opcode in ("5d", "5f"):
            yield prefix+"0f"+opcode+"c1"
    for prefix in ("f3", "f2"):
        for opcode in ("2c", "2d"):
            yield prefix+"0f"+opcode+"c1"
    yield from "660f5bc1 f30f5bc1 f20fe6c1 660fe6c1".split()
    yield from "d8d1 d8d9 ded9 dbf1 dff1 dde1 dde9 dae9 dbe9 dfe9".split()
    # FST/FIST [ecx+48] and pop variants. FIST m64 only has a pop form.
    for prefix in ("d9", "dd", "db", "df"):
        for modrm in ("51", "59"):
            yield prefix+modrm+"30"
    yield "df7930"
    yield "db7930"  # FSTP tbyte
    yield from "d85130 d85930 dc5130 dc5930".split()
    # Exercise the MMX harness everywhere. Only use real 3DNow! when
    # enumerated, and leave implementation-dependent estimates to xbref.
    yield "0ffec1"
    for op in "9a aa ae 8a 8e a0 90 b0 bb 0d 1d 94 a4 b4 9e".split():
        yield "0f0fc1"+op


MMX = """fninit
movq mm0, qword ptr [rcx]
movq mm1, qword ptr [rcx+16]
ldmxcsr dword ptr [rcx+32]"""
SSE = """movdqu xmm0, [rcx]
movdqu xmm1, [rcx+16]
ldmxcsr dword ptr [rcx+32]
mov eax, [rcx+36]"""
FPU = """fninit
fld tbyte ptr [rcx+16]
fld tbyte ptr [rcx]
fnstenv [rcx+64]
or word ptr [rcx+68], 0200h
mov edx, [rcx+32]
and edx, 4
or word ptr [rcx+68], dx
fldenv [rcx+64]
fldcw word ptr [rcx+32]"""


def generate(root, x86):
    asm, decl, table = [".code"], [], []
    for i, code in enumerate(instructions()):
        raw = bytes.fromhex(code)
        ins = decode.decode(raw, 0, 4096)
        if ins.why:
            wide.meaning(None, ins)
        assert not ins.why and ins.size == len(raw)
        fpu = ins.mn.startswith("f")
        body, _ = lift_one(ins)
        decl += [f"void native{i}(State *);",
                 f"static void guest{i}(XbCpu *c) {{ XB_ENTER(c); {body} XB_SAVE(c); }}"]
        double = ins.mn.endswith(("sd", "pd")) or "sd2" in ins.mn or "pd2" in ins.mn
        if code in ("d85130", "d85930", "dc5130", "dc5930"):
            double = code.startswith("dc")
            fpu = 2  # compare against m32/m64 instead of ST(1)
        mm = 1 if code == "0ffec1" else 0
        if code.startswith("0f0f"):
            mm = 3 if code[-2:] in ("8a", "8e", "bb") else 2
        table.append(f'{{"{ins.mn}/{code}", native{i}, guest{i}, {int(fpu)}, {int(double)}, {mm}}},')
        asm += [f"native{i} PROC", FPU if fpu else MMX if mm else SSE,
                "push 0893h", "popfq", "db "+",".join(f"0{x:02x}h" for x in raw),
                "pushfq", "pop rdx", "mov [rcx+40], edx"]
        asm += (["fnstsw word ptr [rcx+44]", "fnstcw word ptr [rcx+32]", "fnstenv [rcx+64]", "fninit"] if fpu else
                ["movq qword ptr [rcx], mm0", "emms", "stmxcsr dword ptr [rcx+32]"] if mm else
                ["movdqu [rcx], xmm0", "stmxcsr dword ptr [rcx+32]", "mov [rcx+36], eax"])
        asm += ["ret", f"native{i} ENDP"]
    if x86:
        asm[:1] = [".686p", ".xmm", ".model flat, c", "option casemap:none", ".code"]
        asm = [s.replace("rcx", "ecx").replace("rdx", "edx").replace("fq", "fd")
               .replace(" PROC", " PROC\nmov ecx, [esp+4]") for s in asm]
    (root/"native.asm").write_text("\n".join(asm+["END", ""]))
    (root/"guest.inc").write_text("\n".join(decl+["static const Op ops[] = {", *table, "};", ""]))


@pytest.mark.skipif(sys.platform != "win32", reason="Windows SEH and MASM")
@pytest.mark.parametrize("arch", ["x64", "x86"])
@pytest.mark.parametrize("version", ["14.38", "14.44", "clang"])
@pytest.mark.parametrize("opt", ["O1", "O2"])
def test_fp_hardware(tmp_path, version, opt, arch):
    x86 = arch == "x86"
    generate(tmp_path, x86)
    clang = version == "clang"
    env = w32_build.environment("14.44" if clang else version)
    tools = Path(env["VCTOOLSINSTALLDIR"])/"bin/Hostx64"/arch
    if x86:
        env["LIB"] = os.pathsep.join(str(Path(p).parent/"x86") if Path(p).name.lower()=="x64" else p
                                     for p in env["LIB"].split(os.pathsep))
        env["PATH"] = str(tools)+os.pathsep+env["PATH"]
    cc = Path(env["VCINSTALLDIR"])/"Tools/Llvm/x64/bin/clang-cl.exe" if clang else tools/"cl.exe"
    runtime = CORE/"runtime"
    sources = [runtime/f"xb_x87_{name}.c" for name in ("conv", "num")]

    sources.append(runtime/("xb_x87.c" if x86 else "xb_x87_chop.c"))
    target = ["--target=i686-pc-windows-msvc"] if x86 and clang else []

    def run(*cmd):
        subprocess.run(cmd, cwd=tmp_path, env=env, check=True, timeout=120)

    safe = ["/safeseh"] if x86 else []
    run(tools/("ml.exe" if x86 else "ml64.exe"), "/nologo", *safe, "/c", "native.asm")
    flags = ["/nologo", "/std:c11", "/"+opt, "/W4", "/WX", "/fp:strict", "/DW32_PORT=1",
             "/I.", f"/I{runtime}", f"/I{CORE.parent/'win32_x86/runtime'}"]
    harness = CORE/"tests/fp_hardware.c"
    run(tools/"cl.exe", *flags, "/c", "/DORACLE_SEH", "/Foseh.obj", harness)
    run(cc, *target, *flags, "/Feoracle.exe", harness, *sources, "native.obj", "seh.obj")
    run(tmp_path/"oracle.exe")
