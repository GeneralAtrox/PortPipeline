"""Independent x86 checks. Numeric cases below include 32-bit Intel probe results.
Nearest existing: test_switch_vectors.py exercises mutated instruction records.
"""
import json
import os
from pathlib import Path
import struct
import sys
from types import SimpleNamespace

import pytest

CORE = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(CORE), str(CORE / "tools"), str(CORE / "translator")]
from x86core import decode, func, wide
from xbref import fpu, machine, x87

BASE = 0x401000
B, I = 1 << 63, x87.from_int
INF, NINF, NEGZERO = (0x7fff, B), (0xffff, B), (0x8000, 0)
SNAN, QUIET = (0x7fff, B+19), (0x7fff, B+(1 << 62)+19)


def instruction(b):
    code = bytes([0xd9, b])
    ins = decode.decode(code, 0, BASE)
    if not ins.mn:
        wide.meaning(SimpleNamespace(base=BASE, buf=code), ins)
    return ins


@pytest.mark.parametrize("b,name,fx", [(0xf4, "fxtract", (1, 1)), (0xf5, "fprem1", (2, 0)), (0xfd, "fscale", (2, 0))])
def test_exact_lift(b, name, fx):
    ins = instruction(b)
    assert func.lift_one(ins)[0] == "xb_%s(c);" % name
    assert ins.fx == fx and ins.ops == (b,)


def test_only_transcendentals_mocked():
    for b in (0xf0, 0xf1, 0xf2, 0xf3, 0xf9, 0xfb, 0xfe, 0xff):
        assert instruction(b).ops == (b, "record")


def operate(op, *values, status=0, cw=0x7f):
    m = SimpleNamespace(ins=instruction(op), calls=[])
    fpu.reset(m, SimpleNamespace(fpu=(cw, values)))
    m.fsw = status
    machine.OPS[m.ins.mn](m, m.ins)
    assert not m.calls
    return m


@pytest.mark.parametrize("v,sig,ex,flags", [
    (NEGZERO, NEGZERO, NINF, x87.ZE), (NINF, NINF, INF, 0), (SNAN, QUIET, QUIET, 1),
    (I(-6), (0xbfff, 3 << 62), I(2), 0), ((0, 1), I(1), I(-16445), x87.DE),
    ((0, B), I(1), I(-16382), x87.DE), ((0x4000, B+1), (0x3fff, B+1), I(1), 0)])
def test_extract(v, sig, ex, flags):
    m = operate(0xf4, v, status=0x4700)
    assert (m.ftop, m.fempty, m.fst[6:], m.fsw) == (6, 63, [sig, ex], 0x4500 | flags)


@pytest.mark.parametrize("x,y,want,sw,rc", [
    (I(3), (0xbfff, 3 << 62), (0x3fff, 3 << 62), 0, 2),
    ((0x3fff, B+3), (0x3fff, 3 << 62), (0x4000, B+3), 0, 0),
    (NEGZERO, INF, x87.QNAN, 1, 0), (NEGZERO, NINF, NEGZERO, 0, 0),
    (NINF, NINF, x87.QNAN, 1, 0), (I(-1), INF, NINF, 0, 0),
    ((0, 1), I(63), (1, B), x87.DE, 0), (I(-3), NINF, NEGZERO, 0, 0),
    ((1, B+3), I(-1), (0, B//2+2), 0x230, 0), ((1, B+3), I(-1), (0, B//2+1), 0x30, 3),
    ((0x7ffe, B), I(1), INF, 0x228, 0), ((0x7ffe, B), I(1), (0x7ffe, 2*B-1), 0x28, 3),
    (SNAN, (0, 1), QUIET, 1, 0), (I(-1), (0, 1), I(-1), x87.DE, 0)])
def test_scale(x, y, want, sw, rc):
    m = operate(0xfd, x, y, cw=0x7f | rc << 10)
    assert (m.fst[6:], m.fsw) == ([want, y], sw)


@pytest.mark.parametrize("x,y,want,sw", [
    (I(5), I(2), I(1), x87.C3), (I(7), I(-2), I(-1), x87.C0),
    (I(-7), I(2), I(1), x87.C0), (I(-6), I(2), NEGZERO, x87.C1 | x87.C3),
    (I(14), I(2), I(0), x87.C1 | x87.C3 | x87.C0), (I(3), I(4), I(-1), x87.C1),
    (I(-1), I(2), I(-1), 0), (NEGZERO, NINF, NEGZERO, 0), (I(1), INF, I(1), 0),
    ((0, 3), (0, 2), (0x8000, 1), x87.C3 | x87.DE), (INF, I(1), x87.QNAN, 1),
    (I(1), NEGZERO, x87.QNAN, 1), (I(1), SNAN, QUIET, 1)])
def test_remainder(x, y, want, sw):
    m = operate(0xf5, x, y)
    assert (m.fst[6:], m.fsw, m.fundef) == ([want, y], sw, 0)


def test_partial_reduction_and_completion():
    m = operate(0xf5, (x87.BIAS+65, B+12345678), I(3), status=0x4700)
    assert (m.fst[6], m.fsw) == ((x87.BIAS+33, 0x80bc614e00000000), x87.C2)
    machine.OPS[m.ins.mn](m, m.ins)
    assert not m.fsw & x87.C2 and m.fst[6] == I(-1)


def checker():
    pytest.importorskip("capstone")
    import check_decoder
    return check_decoder


@pytest.mark.parametrize("hexcode", ["648b448bf0", "678b08", "83c0fe", "d1e0", "c20400", "f3a5",
                                      "deeb", "dd5c2404", "d9ca", "0fc2c103", "f30f1001", "e8fbffffff"])
def test_decoder_aliases(hexcode):
    check = checker()
    code = bytes.fromhex(hexcode)
    ref = next(check.disassembler().disasm(code, BASE))
    assert check.difference(decode.decode(code, 0, BASE), ref) is None


def test_detail_rejects_each_operand_field():
    check = checker()
    code = bytes.fromhex("648b448bf0")
    ins = decode.decode(code, 0, BASE)
    ref = next(check.disassembler().disasm(code, BASE))
    reg, src = ins.ops
    for field, wrong in enumerate((0, 5, 2, 8, 16, 16, False)):
        if field:
            ins.ops = reg, src[:field] + (wrong,) + src[field+1:]
        else:
            ins.ops = ("r", 2, 32), src
        assert check.difference(ins, ref)[0] == "operands"
    ins.size += 1
    assert check.difference(ins, ref)[0] == "size"
    ins.size -= 1
    ins.mn = "lea"
    assert check.difference(ins, ref)[0] == "mnemonic"
    code = bytes.fromhex("83c0fe")
    ins = decode.decode(code, 0, BASE)
    ins.ops = reg, ("i", 254, 32)
    assert check.difference(ins, next(check.disassembler().disasm(code, BASE)))[0] == "operands"


def fixture(root, code, probe=None):
    pytest.importorskip("unicorn")
    checker()
    import raw_x86_oracle as raw
    (root / "image.bin").write_bytes(code)
    (root / "image.json").write_text(json.dumps(dict(base=BASE, image_size=len(code))))
    (root / "state").mkdir()
    (root / "state/xb_mem.bin").write_bytes(bytes(0x14000))
    return raw.Oracle(root, probe)


@pytest.mark.parametrize("code", ["0f31", "0f5bc1", "660f5bc1", "640f5b00"])
def test_wide_decoder(code):
    check = checker()
    raw = bytes.fromhex(code)
    ins = decode.decode(raw, 0, BASE)
    wide.meaning(SimpleNamespace(base=BASE, buf=raw), ins)
    ref = next(check.disassembler().disasm(raw, BASE))
    assert ins.mn and check.difference(ins, ref) is None
    ins.ops += (("r", 0, 32),)
    assert check.difference(ins, ref)[0] == "operands"


def test_wide_timestamp_replay(tmp_path):
    oracle = fixture(tmp_path, bytes.fromhex("0f31" * 9 + "c3"))
    v = [0, 99, 0, 0, 0, 0, 0, 0x845] + [0]*16 + list(range(10, 18))
    got = oracle.execute(BASE, {}, {}, v, [], [], [0x37f, *I(1)])
    assert got["regs"][:3] == ["0000000a", "00000063", "0000000b"]
    assert got["flags"] & 0x8d5 == 0x845 and not got["w"]
    assert len(got["calls"]) == 9
    assert got["calls"][-1][:4] == ["f0000031", "00000011", "00000063", "0000000a"]
    assert got["calls"][-1][9] == "7ffe0000"
    assert got["calls"][-1][18:20] == ["Y", "3fff8000000000000000"]


def test_planted_shared_decode_error(tmp_path):
    # Both regular sides see this mutated LEA scale. Raw execution still sees 4.
    from xbref import ops_int  # register integer handlers
    code = bytes.fromhex("8d448bfc c3")
    raw = fixture(tmp_path, code)
    folder = tmp_path / "harness/00401000"
    folder.mkdir(parents=True)
    vec = machine.Vec([0, 7, 0, 30, 0, 0, 0], 0, [0]*16, [0]*8)
    (folder / "vectors.txt").write_text("\n".join(["F 00401000", "I 401000 0 0 0 0", *vec.lines(0)]))
    ins = decode.decode(code, 0, BASE)
    fn = machine.Fn(BASE, {BASE: ins, BASE+4: decode.decode(code, 4, BASE+4)}, {}, {})
    m = machine.Machine(code, BASE, bytes(0x14000))
    def verify():
        m.run(fn, vec)
        (folder / "expected.txt").write_text("\n".join(["F 00401000", *m.result(0)]))
        return raw.check("00401000")
    assert verify() == (1, None)
    old = func.lift_one(ins)[0]
    dst, mem = ins.ops
    ins.ops = dst, mem[:3] + (8,) + mem[4:]
    assert func.lift_one(ins)[0] != old
    assert "eax" in verify()[1]


@pytest.mark.parametrize("direct", [True, False])
def test_scripted_calls(tmp_path, direct):
    target = BASE+6 if direct else 0x80000007
    code = bytes.fromhex("e801000000 c3 cc" if direct else "ff1507104000 c3 07000080")
    oracle = fixture(tmp_path, code)
    t, s = ({target: (0, 1)}, {}) if direct else ({}, {BASE: (0, 1)})
    v = [0]*24 + list(range(1, 9))
    got = oracle.execute(BASE, t, s, v, [], [], [0x37f])
    assert got["regs"][:3] == ["00000001", "2468ace3", "13579bdd"]
    assert got["calls"][0][0] == "%08x" % target
    assert got["calls"][0][9] == "%08x" % (BASE + (5 if direct else 6))
    assert got["y"][10] == "%04x%016x" % (x87.BIAS-6, B)
    assert len(got["w"]) == 4


@pytest.mark.parametrize("indirect", [False, True])
def test_mock_return_to_scripted_tail(tmp_path, indirect):
    # Both the entry and the return PC have T records. Execute the entry,
    # consume the call once, then tail-call the continuation before its INT3.
    code = bytes.fromhex("ffd0 cc cc" if indirect else "e801000000 cc cc")
    oracle = fixture(tmp_path, code)
    dest, tail = BASE + len(code) - 1, BASE + len(code) - 2
    direct = {BASE: (0, 0), tail: (0, 0)}
    if not indirect:
        direct[dest] = (0, 0)
    for _ in range(2):
        got = oracle.execute(BASE, direct, {BASE: (0, 0)} if indirect else {},
                             [dest] + [0]*23 + list(range(1, 9)), [], [], [])
        assert [int(c[0], 16) for c in got["calls"]] == [dest, tail]
        assert got["calls"][1][9] == "7ffe0000"
        assert got["regs"][0] == "00000002"


def test_fs_write_and_vector_reset(tmp_path):
    oracle = fixture(tmp_path, bytes.fromhex("64a100000000 40 64a300000000 c3"))
    for initial in ([(oracle.fs, b"\x07")], []):
        got = oracle.execute(BASE, {}, {}, [0]*32, initial, [], [])
        assert got["w"] == dict(enumerate(struct.pack("<I", 8 if initial else 1), oracle.fs))


@pytest.mark.skipif(os.getenv("VSCMD_ARG_TGT_ARCH") != "x86", reason="requires x86 MSVC")
def test_raw_x87_hardware(tmp_path):
    with checker().hardware() as probe:
        oracle = fixture(tmp_path, bytes.fromhex("d9f5 dfe0 c3"), probe)
        got = oracle.execute(BASE, {}, {}, [0]*32, [], [], [0x37f, *I(7), *I(2)])
        assert got["regs"][0] == "00003100"
        assert got["y"][9] == "%04x%016x" % I(-1)


@pytest.mark.parametrize("opcode", ["cd2e", "0f34", "0f05"])
def test_syscall_requires_script(tmp_path, opcode):
    oracle = fixture(tmp_path, bytes.fromhex(opcode + "c3"))
    v = [42] + [0]*23 + [99]*8
    with pytest.raises(ValueError, match="unscripted syscall"):
        oracle.execute(BASE, {}, {}, v, [], [], [])
    got = oracle.execute(BASE, {}, {BASE: (0, 0)}, v, [], [], [])
    assert got["regs"][0] == "00000063"
    assert got["calls"][0][0] == "0000002a"


def test_mmx_retire_only_written_registers(tmp_path):
    # PXOR mm3,mm3, MOVQ mm2,mm3, MOVD eax,mm7 and EMMS.
    oracle = fixture(tmp_path, bytes.fromhex("0fefdb 0f7fda 0f7ef8 0f77 c3"))
    got = oracle.execute(BASE, {}, {}, [0]*32, [], [], [0x37f, *I(7)])
    assert got["y"][2] == "ff"
    assert got["y"][5:7] == ["ffff" + "0"*16]*2
    assert got["y"][10] == "%04x%016x" % I(7)
    assert got["y"][3] == "0"*20


def test_raw_budget_is_not_image_escape(tmp_path):
    oracle = fixture(tmp_path, bytes.fromhex("e2fe c3"))
    import raw_x86_oracle as raw
    assert raw.STEP_LIMIT == machine.STEP_LIMIT
    oracle.execute(BASE, {}, {}, [0, 25000]+[0]*30, [], [], [])
    with pytest.raises(raw.Inconclusive, match="step budget"):
        oracle.execute(BASE, {}, {}, [0]*32, [], [], [])
    with pytest.raises(ValueError, match="image escape"):
        oracle.execute(BASE + 0x100000, {}, {}, [0]*32, [], [], [])


def test_no_unicorn_x87_verdict_without_hardware(tmp_path):
    oracle = fixture(tmp_path, bytes.fromhex("dfe0 c3"))
    import raw_x86_oracle as raw
    with pytest.raises(raw.Inconclusive, match="x87 status"):
        oracle.execute(BASE, {}, {}, [0]*32, [], [], [0x37f])
