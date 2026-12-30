"""Win32 legacy SIMD differential. Raw bytes go to x86 MSVC's inline assembler
and separately through the decoder/lifter and xbref. No game images required."""
from pathlib import Path
import json
import random
import shutil
import struct
import subprocess
import sys
from types import SimpleNamespace

import pytest

CORE = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(CORE), str(CORE / "translator"), str(CORE / "tools")]
from xbref import machine, vectors, x87  # vectors registers the instruction models
from x86core import decode, func, wide

BASE = 0x401000


def instruction(raw):
    buf = bytes.fromhex(raw)
    ins = decode.decode(buf, 0, BASE)
    if ins.mn is None:
        wide.meaning(SimpleNamespace(buf=buf, base=BASE), ins)
    assert ins.size == len(buf) and ins.mn, raw
    return ins


def cases():
    for mod in ("c0", "c1", "07"):
        for prefix in ("660f7c", "f20f7d", "660f7d", "f20fd0", "660fd0"):
            yield prefix+mod
        for op in (4, 16, 20, 21, *range(32, 38), 40, 41, 43, *range(48, 54), *range(55, 65)):
            yield f"660f38{op:02x}"+mod
        for op in (*range(8, 15), 20, 21, 22, 23, 33, 64, 65):
            yield f"660f3a{op:02x}"+mod+"5a"
    for modrm in ("c1", "c0", "07"):
        for op in ("0f2e", "0f2f", "0f5d", "0f5f", "f30f5d", "f30f5f", "f30f2c", "f30f2d", "660f5b"):
            yield op+modrm
        for prefix in ("", "f3"):
            for pred in range(8):
                yield prefix+"0fc2"+modrm+"0"+str(pred)
        for op in ("f20f7c", "0f3800", "0f3801", "660f3800", "660f3801", "660f3817", "660f3821", "660f3831"):
            yield op + modrm
        for lane in ("00", "01", "02", "ff"):
            yield "660f3a22" + modrm + lane
        if modrm != "07":
            yield "660f50" + modrm
        for ext in ("0f381e", "660f381e", "660f383d"):
            yield ext + modrm
        for op in "9a aa ae 8a 8e a0 90 b0 97 a7 bb 0d 1d 94 a4".split():
            yield "0f0f" + modrm + op
    for prefix in ("66", "f2"):
        for op in ("10", "11", "51", "58", "59", "5c", "5d", "5e", "5f", "5a"):
            yield prefix+"0f"+op+"c1"
        for i in range(8):
            yield prefix+"0fc2c10"+str(i)
    for op in ("14 15 28 29 2e 2f 54 55 56 57 60 61 62 63 64 65 66 67 68 69 6a 6b 6c 6d 6e 6f "
               "74 75 76 7e 7f d1 d2 d3 d4 d5 d6 d7 d8 d9 da db dc dd de df e0 e1 e2 e3 e4 e5 e6 e8 "
               "e9 ea eb ec ed ee ef f1 f2 f3 f4 f5 f6 f8 f9 fa fb fc fd fe").split():
        yield "660f"+op+"c1"
    yield from ("0f5ac1 f20f2ac1 f20f2cc1 f20f2dc1 f20fe6c1 f30f5ac1 f30f5bc1 f30fe6c1 f30f7ec1 "
                "660fc4c1ff 660fc5c1ff 660fc6c102 660f70c11b f20f70c11b f30f70c11b 660f3a20c10e 660f3840c1 "
                "660f1207 660f1307 660f1607 660f1707 660fe707 660fd607 f30f7e07 660f6e07 660f7e07 f20f1007 "
                "f20f1107 660f1007 660f1107 660f2807 660f2907 660fc407ff 660f3a2007ff 0fae17 0fae1f 0f01d0 "
                "df0f db0f dd0f d937 d927 0f0e 0f0fc1b4 0f0fc19e 0f0fc196 0f0fc1a6 0f0fc1b6").split()
    for op in ("f20f58", "660f59", "f20f2a", "f20f2c", "660f2f", "f20f5a", "f30f5a", "660f5a",
               "0f5a", "f30fe6", "660fe6", "f20fe6", "660f67", "660fdb", "660ff4", "660f6d", "660f3840"):
        yield op+"07"
        yield op+"c0"
    yield from ("660f3a63070c", "660f3a0f0707", "660f70c01b", "660f3a0fc007")
    for op in "71d0 71e0 71f0 72d0 72e0 72f0 73d0 73f0 73d8 73f8 3a0fc1".split():
        for i in (0, 3, 16, 31, 255):
            yield "660f"+op+f"{i:02x}"
    for i in range(128):
        yield f"660f3a63c1{i:02x}"


def legacy(mn):
    return mn.startswith("pf") or mn in ("femms", "pswapd", "pi2fd")


def inputs(ins):
    rng = random.Random(956)
    items = [
        [0, 0x40040000, 0, 0xbff00000, 0, 0x40080000, 0, 0x40040000],
        [1, 0x7ff80000, 2, 0xfff00000, 3, 0x7ff00000, 4, 0x7ff80000],
        [0, 0x80000000, 0, 0x00100000, 0, 0, 0, 0x40100000],
        [1, 0, 0, 0x7ff00000, 1, 0, 0, 0xfff00000],
        [0x64436241, 0x6600, 0, 0, 0x66656443, 0x00436241, 0, 0],
        [0xffffffff]*4 + [7, 0, 8, 0x80000000],
        [0x40000000, 0x40800000, 0, 0, 0x3f800000, 0x3f400000, 0, 0]]
    if legacy(ins.mn):
        items = items[-1:] + [[rng.randrange(0x3c000000, 0x43000000) for _ in range(8)] for _ in range(24)]
        items += [[0xc0800000, 0xc0000000, 0, 0, 0xc0800000, 0x40800000, 0, 0],
                  [0, 0x80000000, 0, 0, 0x80000001, 0x007fffff, 0, 0],
                  [0x40000000, 0x3f800000, 0, 0, 0x4f000000, 0xcf000000, 0, 0],
                  [0x40000000, 0x3f800000, 0, 0, 0x7fffffff, 0x80000000, 0, 0]]
    else:
        items += [[rng.getrandbits(32) for _ in range(8)] for _ in range(10)]
    for j, vals in enumerate(items):
        mx = 0x1f80 | (j % 4 << 13) | (0x8040 if j % 3 == 2 else 0)
        mem = [0x5fc1, 0x2800, 0xffff, 0, 0, 0, 0, 0]
        if legacy(ins.mn) or ins.mn in ("pabsd", "pmaxsd", "haddps"):
            mem[:4] = vals[4:]
        if ins.mn == "fldenv":
            mem[:3] = [0x37f | (j % 4 << 10), 0x2820 | (j & 7), 0xffff]
        if ins.mn == "fnstenv":
            mem[0] = 0x340 | (j & 63)
        if ins.mn == "ldmxcsr":
            mem[0] = vals[0] & 0xffff
        yield [mx, 0 if ins.mn == "xgetbv" else 0x89abcdef, *vals, *mem]


def reference(ins, values):
    mx, ecx, *v = values
    mem = struct.pack("<8I", *v[8:])
    m = machine.Machine(b"", BASE, bytes(0x14000))
    fp = [0x37f, []]
    if ins.mn == "fisttp":
        fp = [0x37f, [x87.load(v[0] | v[1] << 32, x87.F64)[0]]]
    m.reset(machine.Vec([0, ecx, 0, 0, 0, 0, machine.SCR_BASE], 0, [0]*16, [0]*8,
                        xmm=v[:8]+[0]*24, fpu=fp))
    if ins.mn == "fisttp":
        m.fsw = x87.load(v[0] | v[1] << 32, x87.F64)[1]
    if ins.mn == "fnstenv":
        m.fcw = v[8]
    m.scr[:32] = mem
    m.mxcsr, m.ins = mx, ins
    if legacy(ins.mn) or ins.ops and ins.ops[0][0] == "q":
        m.fst[:2] = [(65535, v[k] | v[k+1] << 32) for k in (0, 4)]
        m.ftop, m.fempty = 3, 0xfc
    machine.OPS[ins.mn](m, ins)
    return [m.mxcsr, *m.r[:3], m.flags_word() & 0x8d5, *m.xmm[0], *m.xmm[1],
            *struct.unpack("<8I", m.scr[:32]), m.fcw, m.fsw | m.ftop << 11, m.fempty,
            m.fst[0][1] & 0xffffffff, m.fst[0][1] >> 32]


@pytest.mark.parametrize("raw", list(cases()))
def test_reference(raw):
    ins = instruction(raw)
    if ins.mn not in ("comiss", "ucomiss", "minps", "minss", "maxps", "maxss", "cmpps", "cmpss", "cvtss2si", "cvttss2si"):
        assert decode.decode(bytes.fromhex(raw), 0, BASE).mn is None  # Xbox decoder stays narrow.
    assert func.lift_one(ins)[0]
    for values in inputs(ins):
        reference(ins, values)


@pytest.mark.parametrize("raw", ["660f5007", "f30f3800c1", "0f3817c1", "0f3a22c101", "0fae07", "0fae0f", "0faed0", "0faed8", "660f12c1", "660f13c1",
                                 "660f73c001", "66d937", "66d927", "0f01d1", "0f0fc100", "f20f6fc0", "660fe7c0", "0f383dc1", "f30f381ec1"])
def test_bad_forms(raw):
    buf = bytes.fromhex(raw)
    ins = decode.decode(buf, 0, BASE)
    wide.meaning(SimpleNamespace(buf=buf, base=BASE), ins)
    assert ins.mn is None


def generate():
    translated, probes, mmx = [], [], []
    for k, raw in enumerate(cases()):
        ins = instruction(raw)
        translated.append(f"case {k}: {{ {func.lift_one(ins)[0]} }} break;")
        if legacy(ins.mn):
            continue  # test against xbref only on Intel
        asm = ["movdqu xmm0, xmmword ptr [arg+8]", "movdqu xmm1, xmmword ptr [arg+24]",
               "mov ecx, dword ptr [arg+4]", "lea edi, data_bytes", "xor eax, eax", "xor edx, edx"]
        if ins.mn == "fisttp":
            asm += ["fld qword ptr [arg+8]"]
        if ins.mn == "fnstenv":
            asm += ["fldcw word ptr [edi]"]
        emitted = [f"_emit {b}" for b in bytes.fromhex(raw)]
        if ins.ops and ins.ops[0][0] == "q":
            mmx.append(f"case {k}:\n" + "".join("__asm { "+s+" }\n" for s in emitted) + "break;")
            probes.append(f"case {k}: hardware_mmx(k); outcome[2] = arg[1]; "
                          "memcpy(outcome+5, arg+2, 32); break;")
            continue
        asm += emitted
        if ins.mn in ("comiss", "ucomiss", "comisd", "ucomisd", "pcmpistri", "ptest"):
            asm += ["pushfd", "pop dword ptr [outcome+16]"]
        asm += ["mov dword ptr [outcome+4], eax", "mov dword ptr [outcome+8], ecx",
                "mov dword ptr [outcome+12], edx", "movdqu xmmword ptr [outcome+20], xmm0",
                "movdqu xmmword ptr [outcome+36], xmm1"]
        probes.append(f"case {k}:\n" + "".join("__asm { "+s+" }\n" for s in asm) + "break;")
    return "\n".join(translated), "\n".join(probes), "\n".join(mmx)


def differential(tmp_path, compiler="cl", hardware=False):
    source = (CORE / "tests/wide_simd_probe.c").read_text()
    trans, probes, mmx = generate()
    source = source.replace("/* hardware MMX */", mmx)
    setup = []
    for k, raw in enumerate(cases()):
        mn = instruction(raw).mn
        if mn == "fnstenv":
            setup.append(f"if (job[1] == {k}) cpu.fcw = data_bytes[0];")
        if mn == "fisttp":
            setup.append(f"if (job[1] == {k}) xb_fld64(&cpu, xb_xhalf(arg+2));")
        if legacy(mn) or raw.startswith(("0f381e", "0f3800", "0f3801")):
            setup.append(f"if (job[1] == {k}) {{ cpu.ftop = 3; cpu.fempty = 252; cpu.st[0].sig = xb_xhalf(arg+2); "
                         "cpu.st[1].sig = xb_xhalf(arg+6); }")
    source = source.replace("/* setup */", "\n".join(setup))
    (tmp_path / "probe.c").write_text(source.replace("/* translated */", trans).replace("/* hardware */", probes))
    rt = CORE / "runtime"
    cmd = [compiler, "/nologo", "/W4", "/WX", "/O2", "/fp:strict", f"/I{rt}",
           f"/I{CORE.parent/'win32_x86/runtime'}", "probe.c",
           *(str(rt/f"xb_x87{s}.c") for s in ("", "_conv", "_num", "_trans")), "/Feprobe.exe"]
    subprocess.run(cmd, cwd=tmp_path, check=True)
    rows = [(k, raw, v) for k, raw in enumerate(cases()) for v in inputs(instruction(raw))]
    for mode in range(1 + int(hardware)):
        tests = [(k, raw, v) for k, raw, v in rows if not mode or not raw.startswith(("0f0e", "0f0f"))]
        payload = b"".join(struct.pack("<20I", mode, k, *v) for k, raw, v in tests)
        got = subprocess.run([tmp_path / "probe.exe"], input=payload, capture_output=True)
        assert got.returncode == 0, (got.returncode, got.stderr, tests[len(got.stdout)//104])
        errors = {}
        assert len(got.stdout) == 104 * len(tests)
        for (_, raw, v), actual in zip(tests, struct.iter_unpack("<26I", got.stdout)):
            ins = instruction(raw)
            expect = reference(ins, v)
            if list(actual) != expect:
                errors.setdefault(raw, (ins.mn, [hex(i) for i in v[:10]],
                                  [(j, hex(a), hex(b)) for j, (a, b) in enumerate(zip(actual, expect)) if a != b]))
        print(compiler, mode, len(tests), len(errors), flush=True)
        for key in list(errors)[:20]:
            print(key, errors[key])
        assert not errors


@pytest.mark.skipif(not shutil.which("cl"), reason="MSVC developer prompt required")
def test_compiled(tmp_path):
    import os
    differential(tmp_path, hardware=os.environ.get("VSCMD_ARG_TGT_ARCH") == "x86")


@pytest.mark.parametrize("raw", ["0f0fc1b4", "0f0fc19e", "0f0fc196", "0f0fc8960f0fc1a60f0fc1b6", "0f0e"])
def test_amd_raw_replay(tmp_path, monkeypatch, raw):
    """Unicorn models PFRCP at full precision and folds both Newton steps.
    Compare the full chain (duplicated operand as in Halo) and exact estimates."""
    uc = pytest.importorskip("unicorn")
    pytest.importorskip("capstone")
    import raw_x86_oracle as oracle
    create = uc.Uc

    def phenom(*args):
        cpu = create(*args)
        cpu.ctl_set_cpu_model(oracle.x.UC_CPU_X86_PHENOM)
        return cpu

    adapter = SimpleNamespace(**vars(uc))
    adapter.Uc = phenom
    monkeypatch.setattr(oracle, "uc", adapter)
    buf = bytes.fromhex(raw+"c3")
    (tmp_path/"image.bin").write_bytes(buf)
    (tmp_path/"image.json").write_text(json.dumps(dict(base=BASE, image_size=len(buf))))
    (tmp_path/"state").mkdir()
    (tmp_path/"state/xb_mem.bin").write_bytes(bytes(0x14000))
    probe = oracle.Oracle(tmp_path)
    for f in (0.5, 1.0, 2.0, 4.0, 8.0):
        u = int.from_bytes(struct.pack("<ff", f, f), "little")
        b = 0x4000000040000000
        args = [0x37f, 65535, u, 65535, b] + [65535, 0]*6
        actual = probe.execute(BASE, {}, {}, [0]*32, [], [], args)["y"]
        m = SimpleNamespace(fst=[(65535, v) for v in (u, b) + (0,)*6], ftop=0, fempty=0)
        for pos in range(0, len(raw), 8):
            ins = instruction(raw[pos:pos+8])
            machine.OPS[ins.mn](m, ins)
        assert int(actual[2], 16) == m.fempty
        assert int(actual[3][-16:], 16) == m.fst[0][1]


def test_env_physical_tags_masking_and_load():
    m = machine.Machine(b"", BASE, bytes(0x14000))
    m.reset(machine.Vec([0]*6+[machine.SCR_BASE], 0, [0]*16, [0]*8, fpu=[0x37f, []]))
    m.fst[2:5] = [x87.ZERO, x87.from_int(1), x87.QNAN]
    m.ftop, m.fempty, m.fsw, m.fcw = 2, 0xe3, 0x8081, 0x37e
    machine.OPS["fnstenv"](m, instruction("d937"))
    assert struct.unpack("<7I", m.scr[:28]) == (0xffff037e, 0xffff9081, 0xfffffe1f, 0, 0, 0, 0xffff0000)
    assert m.fcw == 0x37f and m.fsw == 1
    m.fempty = m.ftop = 0
    machine.OPS["fldenv"](m, instruction("d927"))
    assert (m.fcw, m.fsw, m.ftop, m.fempty) == (0x37e, 0x8081, 2, 0xe3)


def test_ptest_clears_other_flags_and_m32_reads_only_four_bytes():
    m = machine.Machine(b"", BASE, bytes(0x14000))
    last = machine.SCR_BASE + machine.SCR_SIZE - 4
    m.reset(machine.Vec([0]*6+[last], machine.STATUS, [0]*16, [0]*8))
    m.store(last, 4, 0x807fff00)
    machine.OPS["pmovsxbd"](m, instruction("660f382107"))
    assert m.xmm[0] == [0, 0xffffffff, 127, 0xffffff80]
    machine.OPS["ptest"](m, instruction("660f3817c1"))
    assert m.flags_word() == machine.CF | machine.ZF and not m.undef
    assert m.xmm[0] == [0, 0xffffffff, 127, 0xffffff80]
    with pytest.raises(machine.Fault, match="unaligned"):
        machine.OPS["pshufb"](m, instruction("660f380007"))


def test_guest_faults():
    m = machine.Machine(b"", BASE, bytes(0x14000))
    m.reset(machine.Vec([0, 1, 0, 0, 0, 0, machine.SCR_BASE], 0, [0]*16, [0]*8))
    m.store(machine.SCR_BASE, 4, 0x10000)
    for raw in ("0f01d0", "0fae17"):
        ins = instruction(raw)
        with pytest.raises(machine.Fault):
            machine.OPS[ins.mn](m, ins)
    assert m.mxcsr == 0x1f80
