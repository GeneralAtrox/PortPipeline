"""Execute identical synthetic instruction bytes in MASM and translated C.

EFLAGS masks here are deliberately independent of the lifter. In particular
we check OF at count one, preservation at zero and observe the CPU's choice
at larger counts separately. Run on both ABIs (legacy AAM requires x86).
"""
import os
from pathlib import Path
import subprocess
import sys
from types import SimpleNamespace

import pytest

CORE = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(CORE/"translator"), str(CORE.parent/"win32_x86/port/tools")]
from x86core import decode, wide
from x86core.lift_one import lift_one
import w32_build


def scalar(x86):
    for bits, prefix in [(8, ""), (16, "66"), (32, "")]:
        w = int(bits != 8)
        for op in (0, 8, 16, 24, 32, 40, 48, 56, 0x84, 0x86):
            yield prefix+f"{op+w:02x}d8", "ALU"
        for op, mod in ((0xfe, 0xc0), (0xfe, 0xc8), (0xf6, 0xd0), (0xf6, 0xd8),
                        (0xf6, 0xe3), (0xf6, 0xeb), (0xf6, 0xf3), (0xf6, 0xfb)):
            yield prefix+f"{op+w:02x}{mod:02x}", "DIVIDE" if mod >= 0xf0 else "ALU"
        for ext in (0, 1, 2, 3, 4, 5, 7):
            yield prefix+f"{0xd2+w:02x}{0xc0+8*ext:02x}", "SHIFT"
            for n in (0, 1, 8, 9, 16, 17, 31, 32, 33, 255):
                yield prefix+f"{0xc0+w:02x}{0xc0+8*ext:02x}{n:02x}", "IMM"
        for op in (0xa4, 0xaa, 0xac, 0xa6, 0xae):
            for rep in (["f3", "f2"] if op in (0xa6, 0xae) else ["f3"]):
                yield rep+prefix+f"{op+w:02x}", "STRING"
        for op in (0xb0, 0xc0):
            for mod in (0xda, 0xc0, 0x1e):
                yield prefix+f"0f{op+w:02x}{mod:02x}", "MEM" if mod == 0x1e else "ALU"
            yield "f0"+prefix+f"0f{op+w:02x}1e", "MEM"
        for op in (0, 8, 32, 0x86, 0xfe):
            yield "f0"+prefix+f"{op+w:02x}"+("06" if op == 0xfe else "1e"), "MEM"
        yield "f0"+prefix+f"{0xfe+w:02x}0e", "MEM"
        yield prefix+f"{0x86+w:02x}1e", "MEM"
        if not w:
            continue
        for op in ("0fafc3", "6bc380", "6bc37f", "69c3"+"00"*(bits//8-1)+"80", "0fbcc3", "0fbdc3"):
            yield prefix+op, "ALU"
        for op in ("a3", "ab", "b3", "bb"):
            yield prefix+"0f"+op+"d8", "ALU"
            yield prefix+"0f"+op+"1e", "BIT"
        for op in (0xa4, 0xac):
            yield prefix+f"0f{op+1:02x}d8", "SHIFT"
            for n in (0, 1, 15, 16, 17, 31, 32, 33, 255):
                yield prefix+f"0f{op:02x}d8{n:02x}", "IMM"
        yield prefix+"0fc136", "MEM"  # xadd [esi],(e)si
    for code in ("0fc70e", "f00fc70e"):
        yield code, "CAS64"
    for cc in range(16):
        for op in ("0f9", "0f4", "660f4"):
            yield op+f"{cc:x}c3", "ALU"
    for code in ("9e", "9f", "f5", "f8", "f9", "fc", "fd"):
        yield code, "ALU"
    yield "d7", "XLAT"
    if x86:  # Other legacy BCD opcodes are decoder refusals.
        for base in ("00", "01", "0a", "10", "ff"):
            yield "d4"+base, "BCD"


def packed():
    for prefix in ("", "66"):
        kind = "XMM" if prefix else "MMX"
        for op in "63 67 6b ec ed dc dd e8 e9 d8 d9 f5 e5 e4 d5 f6 d7 fc fd fe f8 f9 fa".split():
            for mod in ("c1", "c0"):
                yield prefix+"0f"+op+mod, kind
        for op in "d1 d2 d3 e1 e2 f1 f2 f3".split():
            yield prefix+"0f"+op+"c1", kind+"_COUNT"
        for op in ("71", "72", "73"):
            for mod in (["d0", "f0"] if op == "73" else ["d0", "e0", "f0"]):
                for n in (0, 1, 15, 16, 31, 32, 63, 64, 255):
                    yield prefix+"0f"+op+mod+f"{n:02x}", kind
    for prefix in ("", "66", "f2", "f3"):
        for n in ("00", "1b", "4e", "93", "ff"):
            for mod in ("c0", "c1"):
                yield prefix+"0f70"+mod+n, "XMM" if prefix else "MMX"


def native(i, raw, kind, x86):
    # Nonvolatile scratch registers must unwind even for native #DE.
    p, flags = ("e", "fd") if x86 else ("r", "fq")
    regs = [p+r for r in ("bp", "bx", "si", "di")]
    bp, bx, si, di = regs
    yield f"native{i} PROC" + ("" if x86 else " FRAME")
    for r in regs:
        yield "push "+r
        if not x86:
            yield ".pushreg "+r
    if not x86:
        yield ".endprolog"
    yield "mov ebp,[esp+20]" if x86 else "mov rbp,rcx"
    for k, r in enumerate(("eax", "ebx", "ecx", "edx")):
        yield f"mov {r},[{bp}+{4*k}]"
    yield f"lea {si},[{bp}+128]"
    yield f"lea {di},[{bp}+192]"
    if kind == "OVERLAP":
        load = "mov" if x86 else "movsxd"
        yield f"{load} {di},dword ptr [{bp}+28]"
        yield f"lea {di},[{bp}+{di}+128]"
    if kind == "XLAT":
        yield f"lea {bx},[{bp}+64]"
    if kind.startswith("MMX"):
        yield f"movq mm0,qword ptr [{bp}+32]"
        yield f"movq mm1,qword ptr [{bp}+48]"
    if kind.startswith("XMM"):
        yield f"movdqu xmm0,[{bp}+32]"
        yield f"movdqu xmm1,[{bp}+48]"
    if kind == "VECTOR":
        for k in range(3):
            yield f"vmovdqu ymm{k},ymmword ptr [{bp}+{336+k*32}]"
        yield f"ldmxcsr [{bp}+328]"
    yield f"push {'dword' if x86 else 'qword'} ptr [{bp}+24]"
    yield "pop"+flags
    if kind == "STACK":
        yield from ("mov host_sp,esp", "mov host_bp,ebp", "mov esp,[ebp+320]", "mov ebp,[ebp+324]")
    yield "db "+",".join(f"0{x:02x}h" for x in raw)
    if kind == "BRANCH":
        yield "mov eax,0"  # disp8 = 5 skips exactly this MOV
    if kind == "STACK":
        yield from ("mov new_bp,ebp", "mov ebp,host_bp", "mov [ebp+320],esp", "mov esp,host_sp",
                    "push new_bp", "pop dword ptr [ebp+324]")
    if kind == "VECTOR":
        yield f"stmxcsr [{bp}+328]"
        yield f"ldmxcsr [{bp}+332]"
        yield "sfence"
        for k in range(3):
            yield f"vmovdqu ymmword ptr [{bp}+{336+k*32}],ymm{k}"
        yield "vzeroupper"
    yield "push"+flags
    yield "cld"
    yield f"pop {'dword' if x86 else 'qword'} ptr [{bp}+24]"
    for k, r in enumerate(("eax", "ebx", "ecx", "edx", "esi", "edi")):
        yield f"mov [{bp}+{4*k}],{r}"
    if kind.startswith("MMX"):
        yield f"movq qword ptr [{bp}+32],mm0"
        yield f"movq qword ptr [{bp}+48],mm1"
        yield "emms"
    if kind.startswith("XMM"):
        yield f"movdqu [{bp}+32],xmm0"
        yield f"movdqu [{bp}+48],xmm1"
    for r in reversed(regs):
        yield "pop "+r
    yield "ret"
    yield f"native{i} ENDP"


def generate(root, x86):
    table, decl = [], []
    asm = [".686p", ".xmm", ".model flat, c", "option casemap:none"] if x86 else []
    asm.append(".code")
    masks = dict(mul=0x801, imul=0x801, div=0, idiv=0, aam=0xc4, bsf=64, bsr=64,
                 bt=65, bts=65, btr=65, btc=65, test=0x8c5, **{"and": 0x8c5, "or": 0x8c5, "xor": 0x8c5})
    for i, (code, kind) in enumerate([*scalar(x86), *packed()]):
        raw = bytes.fromhex(code)
        ins = decode.decode(raw, 0, 4096)
        if ins.why:
            wide.meaning(SimpleNamespace(buf=raw, base=4096), ins)
        assert ins.mn and ins.size == len(raw), (code, ins.why)
        body, _ = lift_one(ins)
        # AAM base zero unconditionally saves and returns through #DE.
        tail = "" if ins.stop else " XB_SAVE(c);"
        decl += [f"void native{i}(State *);",
                 f"static void guest{i}(XbCpu *c) {{ XB_ENTER(c); {body}{tail} }}"]
        mask = masks.get(ins.mn, 0x8d5) | 0x400
        if kind in ("SHIFT", "IMM") and ins.mn.startswith("s"):
            mask &= ~16
        table.append(f'{{"{ins.mn}/{code}",native{i},guest{i},{kind},{mask},{raw[-1]}}},')
        asm.extend(native(i, raw, kind, x86))
    (root/"native.asm").write_text("\n".join([*asm, "END", ""]))
    (root/"guest.inc").write_text("\n".join([*decl, "static const Op ops[] = {", *table, "};", ""]))


@pytest.mark.skipif(sys.platform != "win32", reason="Windows SEH and MASM")
@pytest.mark.parametrize("arch", ["x86", "x64"])
@pytest.mark.parametrize("version", ["14.38", "14.44", "clang"])
@pytest.mark.parametrize("opt", ["O1", "O2"])
def test_integer_hardware(tmp_path, version, opt, arch):
    generate(tmp_path, arch == "x86")
    build_oracle(tmp_path, version, opt, arch)


def build_oracle(tmp_path, version, opt, arch, *extra):
    x86, clang = arch == "x86", version == "clang"
    env = w32_build.environment("14.44" if clang else version)
    tools = Path(env["VCTOOLSINSTALLDIR"])/"bin/Hostx64"/arch
    if x86:
        env["LIB"] = os.pathsep.join(str(Path(p).parent/"x86") if Path(p).name.lower()=="x64" else p
                                    for p in env["LIB"].split(os.pathsep))
        env["PATH"] = str(tools)+os.pathsep+env["PATH"]
    cc = Path(env["VCINSTALLDIR"])/"Tools/Llvm/x64/bin/clang-cl.exe" if clang else tools/"cl.exe"
    target = ["--target=i686-pc-windows-msvc"] if x86 and clang else []
    flags = ["/nologo", "/std:c11", "/"+opt, "/W4", "/WX", "/fp:strict", "/DW32_PORT=1",
             "/I.", f"/I{CORE/'runtime'}", f"/I{CORE.parent/'win32_x86/runtime'}"]
    harness = CORE/"tests/integer_hardware.c"

    def run(*args):
        subprocess.run(args, cwd=tmp_path, env=env, check=True, timeout=120)

    run(tools/("ml.exe" if x86 else "ml64.exe"), "/nologo", *(["/safeseh"] if x86 else []), "/c", "native.asm")
    run(tools/"cl.exe", *flags, "/c", "/DORACLE_SEH", *extra, "/Foseh.obj", harness)
    run(cc, *target, *flags, *extra, "/Feoracle.exe", harness, "native.obj", "seh.obj")
    # Set XB_INTEGER_REFERENCE_CPU to a logical Intel P-core index to
    # enforce its non-architectural OF choices as well.
    cpu = os.getenv("XB_INTEGER_REFERENCE_CPU")
    run(tmp_path/"oracle.exe", *([str(int(cpu))] if cpu else []))
