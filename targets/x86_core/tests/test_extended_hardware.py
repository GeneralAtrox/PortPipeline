"""Part 3. Synthetic instruction bytes only. Win32 reserves the first 64K,
so use native 67 REP with CX=0 and xbref for accesses through SI and DI.
The two EVEX conversions use the same independent software path.
"""
import random
import struct
import sys
from types import SimpleNamespace

import pytest

from test_integer_hardware import CORE, build_oracle, decode, lift_one, native, wide
from x86core import decode_bits, lift
sys.path.insert(0, str(CORE))
from xbref import machine, ops_avx, ops_more


def strings():
    for op in (0xa4, 0xaa, 0xac, 0xa6, 0xae):
        for suffix in (f"{op:x}", f"66{op+1:x}", f"{op+1:x}"):
            for rep in ("", "f3", "f2"):
                yield rep+suffix


def scalar(x86):
    for raw in strings():
        yield raw, "OVERLAP"
        if x86 and raw.startswith(("f3", "f2")):
            yield "67"+raw, "SHORT_REP"
    for raw in ("0fc8 660fc8 98 6698 99 6699 9e 9f 8d448b80 668d448b80 "
                "6687d8 668706 660fb106 660fb1da 660fb1c0 0f38f006 0f38f106 660f38f006 660f38f106 "
                "f20f38f0c3 f20f38f0c7 f20f38f1c3 66f20f38f1c3 f20f38f006 f20f38f106 66f20f38f106").split():
        yield raw, "ALU"
    for cc in range(16):
        for op in ("0f9", "0f4", "660f4"):
            for mod in ("c3", "06"):
                yield op+f"{cc:x}"+mod, "CMOV_MEM" if op != "0f9" and mod == "06" else "ALU"
    for op in ("bc", "bd", "b8"):
        for pre in ("", "66"):
            for mod in ("c3", "c0", "06"):
                yield pre+"f30f"+op+mod, "ALU"
    for op in ("a5", "ad"):
        yield "660f"+op+"d8", "SHIFT"
    yield "d7", "XLAT"
    yield "0fa2", "CPUID_OP"
    if not x86:
        return
    for op in ("e0", "e1", "e2", "e3"):
        for prefix in ("", "67"):
            yield prefix+op+"05", "BRANCH"
    yield "d6", "ALU"
    for op in ("27", "2f", "37", "3f"):
        yield op, "DECIMAL_OP"
    for base in ("00", "01", "02", "07", "0a", "10", "ff"):
        for op in ("d4", "d5"):
            yield op+base, "DECIMAL_OP"
    for prefix in ("", "66"):
        for op in ("9c", "9d", "50", "54", "58", "5b", "6a80", "ff3424", "8f0424", "c9"):
            yield prefix+op, "STACK"
        for level in (0, 1, 2, 3, 7, 31, 32, 255):
            yield prefix+"c81100"+f"{level:02x}", "STACK"
    for op in ("60", "61", "6668ff80", "6878563412"):
        yield op, "STACK"


def simd():
    for mod in ("c1", "c0", "06"):
        for op in ("f20f7c 660f7c f20f7d 660f7d f20fd0 660fd0 660fda 660fde 660fea 660fee").split():
            yield op+mod
        for op in (0, 1, 4, 0x10, 0x14, 0x15, 0x17, 0x1e, *range(0x20, 0x26), 0x28, 0x29, 0x2b,
                   *range(0x30, 0x36), *range(0x37, 0x41)):
            yield f"660f38{op:02x}"+mod
        for op in (8, 9, 10, 11, 12, 13, 14, 15, 20, 21, 22, 23, 32, 33, 34, 64, 65, 99):
            controls = (0, 1, 0x5a, 0xe4, 255)
            if op == 15:
                controls = (0, 1, 7, 8, 15, 16, 17, 31, 32, 255)
            elif op < 12:
                controls = range(16)
            elif op == 99 and mod == "c1":
                controls = range(128)
            for i in controls:
                yield f"660f3a{op:02x}{mod}{i:02x}"
        yield "660fc4"+mod+"ff"
        if mod != "06":
            yield "660fc5"+mod+"07"
    for op in ("10", "14", "15"):
        yield "660f38"+op+"ca"  # implicit mask distinct from both operands


def avx():
    yield "c5f877"
    for length in (0, 4):
        for mod in ("c1", "c0", "c2", "06"):
            for prefix, pp, op in (("c5", 1, "ef"), ("c5", 0, "57"), ("c5", 1, "74"),
                                   ("c5", 1, "75"), ("c4e2", 1, "00")):
                yield prefix+f"{0xe8+length+pp:02x}"+op+mod
            for op in ("6f", "7f"):
                yield f"c5{0xfa+length:02x}"+op+mod
            yield f"c4e2{0x79+length:02x}18"+mod
            if mod != "06":
                yield f"c5{0xf9+length:02x}d7"+mod
            else:
                yield f"c5{0xf9+length:02x}e706"
            if not length:
                for op in ("6e", "7e"):
                    yield "c5f9"+op+mod
                for op in ("c4e37d18", "c4e36d18", "c4e37916", "c4e36922"):
                    for imm in ("00", "01", "ff"):
                        yield op+mod+imm


def forms(x86):
    yield from scalar(x86)
    for op in ("00", "01", "1e"):
        for mod in ("c1", "c0", "06"):
            yield "0f38"+op+mod, "MMX"
    for code in (*simd(), *avx()):
        yield code, "VECTOR"


def instruction(code):
    raw = bytes.fromhex(code)
    ins = decode.decode(raw, 0, 4096)
    if ins.why:
        wide.meaning(SimpleNamespace(buf=raw, base=4096), ins)
    assert ins.mn and ins.size == len(raw), (code, ins.why)
    return ins


def guest(i, ins):
    if ins.mn in decode_bits.LOOP.values():
        pre, expr, _ = lift.loop(ins)
        body = f"{pre}if (!({expr})) eax = 0;"
    elif ins.mn in ("jcxz", "jecxz"):
        body = f"if (!({lift.cond(ins.mn[1:])[0]})) eax = 0;"
    else:
        body = lift_one(ins)[0]
    end = "" if ins.stop else " XB_SAVE(c);"
    return f"static void guest{i}(XbCpu *c) {{ XB_ENTER(c); {body}{end} }}"


def soft_vectors(f, i, ins):
    rng = random.Random(3107)
    if ins.mn in ("vcvttps2qq", "vcvtqq2pd"):
        for j in range(1024):
            src = [rng.getrandbits(32) for _ in range(4)]
            if j < 64:
                src[0] = [0, 1, 0x5f000000, 0xdf000000, 0x7fc12345, 0xff800000, 0xbf000000, 0x80000001][j%8]
            mx = 0x1f80 | ((j//8 % 4) << 13) | ((j//32 % 2) << 6)
            m = SimpleNamespace(mxcsr=mx)
            out = ops_avx.convert(m, ins.mn, struct.pack("<4I", *src))
            f.write(struct.pack("<7I16s", i, mx, *src, m.mxcsr, out))
        return
    for j in range(128):
        m = machine.Machine(b"", 0, b"")
        m.r = [0xaabbccdd, 0xdead0000 | (j % 8), 0, 0, 0, 0, 0x1234fffe, 0x98760001]
        m.org, m.steps, m.limit, m.undef = [None]*8, 0, 10, 0
        m.cf, m.pf, m.af, m.zf, m.sf, m.df, m.of = [(j >> bit) & 1 for bit in range(7)]
        mem = bytearray(rng.randbytes(256))
        def store(a, n, v):
            k = (a+128) % 65536
            mem[k:k+n] = v.to_bytes(n, "little")
        m.load = lambda a, n: int.from_bytes(mem[(a+128)%65536:(a+128)%65536+n], "little")
        m.store = store

        def row():
            return struct.pack("<5I", m.r[0], m.r[1], *m.r[6:], m.flags_word() & 0xcd5)+mem
        before = row()
        ops_more._string(m, ins)
        f.write(struct.pack("<I", i)+before+row())


CONTROL16 = ("66c3", "66c21000", "66f3c3", "66e80000", "66ffd0")


def control_probe(asm):
    # The host reserves low memory. SEH can inspect EIP and ESP after
    # the transfer, before any instruction at the new target executes.
    for j, code in enumerate(CONTROL16):
        asm.extend([f"word{j} PROC", "sub esp,32", "mov eax,1234h"])
        if j < 3:
            asm.append("push ax")
        asm.extend(["mov edx,esp", f"mov ecx,OFFSET next{j}" if j == 3 else "mov ecx,eax",
                    "db "+",".join(f"0{x:02x}h" for x in bytes.fromhex(code)),
                    f"next{j}:", "int 3", f"word{j} ENDP"])


def generate(root, x86):
    table, decl, soft = [], [], []
    asm = [".686p", ".xmm", ".model flat, c", "option casemap:none", ".data",
           "host_sp dd 0", "host_bp dd 0", "new_bp dd 0"] if x86 else []
    asm.append(".code")
    if x86:
        control_probe(asm)
    masks = dict(tzcnt=65, lzcnt=65, shrd=0x8c5, shld=0x8c5, aaa=17, aas=17,
                 daa=0xd5, das=0xd5, aad=0xc4, aam=0xc4)
    seen = set()
    for i, (code, kind) in enumerate(forms(x86)):
        assert code not in seen, code
        seen.add(code)
        ins = instruction(code)
        raw = bytes.fromhex(code)
        decl.extend([f"void native{i}(State *);", guest(i, ins)])
        mask = masks.get(ins.mn, 0x8d5) | 0x400
        table.append(f'{{"{ins.mn}/{code}",native{i},guest{i},{kind},{mask},{raw[-1]}}},')
        asm.extend(native(i, raw, kind, x86))
    codes = ["62f17d087a", "62f1fe08e6"]
    with (root/"software.bin").open("wb") as f:
        for i, code in enumerate([*(p+m for p in codes for m in ("c1", "c0")), *("67"+s for s in strings())]):
            ins = instruction(code)
            decl.append(guest("s"+str(i), ins))
            soft.append(f"guests{i},")
            soft_vectors(f, i, ins)
    (root/"native.asm").write_text("\n".join([*asm, "END", ""]))
    (root/"guest.inc").write_text("\n".join([*decl, "static const Op ops[] = {", *table, "};",
        "static void (*const soft[])(XbCpu *) = {", *soft, "};", ""]))


@pytest.mark.parametrize("code", CONTROL16)
def test_no_truncated_control(code):
    # The guest dispatcher uses 32-bit continuations. A 16-bit near target
    # cannot be represented as one of those edges.
    ins = decode.decode(bytes.fromhex(code), 0, 0x401000)
    assert ins.mn is None and ins.size == len(bytes.fromhex(code))


def test_fma3_is_not_silently_decoded():
    with pytest.raises(decode.Undecodable):
        decode.decode(bytes.fromhex("c4e27998c1"), 0, 4096)


@pytest.mark.skipif(sys.platform != "win32", reason="Windows SEH and MASM, AVX2 host")
@pytest.mark.parametrize("arch", ["x86", "x64"])
@pytest.mark.parametrize("version", ["14.38", "14.44", "clang"])
@pytest.mark.parametrize("opt", ["O1", "O2"])
@pytest.mark.parametrize("avx2", [False, True])
def test_extended_hardware(tmp_path, version, opt, arch, avx2, monkeypatch):
    monkeypatch.setattr(decode_bits, "PORT", True)  # CPUID delegates to a runtime function
    generate(tmp_path, arch == "x86")
    build_oracle(tmp_path, version, opt, arch, "/DEXTENDED", *(["/arch:AVX2"] if avx2 else []))
