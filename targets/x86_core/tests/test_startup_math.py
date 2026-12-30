"""Operand width, converging paths and legacy x87 images."""
import pytest

from test_flat_segments import BASE, machine, sample, vectors
from x86core import func
from x86core.workspace import Workspace


def translate(text, other=()):
    ws = Workspace.__new__(Workspace)
    ws.buf, ws.base, ws.wide, ws.threads = bytes.fromhex(text), BASE, True, True
    ws.starts = [BASE] + [BASE+k for k in other]
    ws.functions = {a: {} for a in ws.starts}
    ws.sections = [dict(va=BASE, vsize=len(ws.buf), rawsize=len(ws.buf))]
    return func.translate(ws, BASE)


@pytest.mark.parametrize("op,size", [("8607", 1), ("668707", 2), ("8707", 4), ("f08707", 4)])
def test_serial_exchange(op, size):
    code = op + " c3"
    assert f"xb_rmw{8*size}(edi, XB_SWAP" in translate(code).c
    m, v = sample(bytes.fromhex(code))
    assert m.load(v.regs[6], size) == v.regs[0] % (1 << (8*size))
    assert len(m.wset) == size
    assert "xb_rmw32(edi, XB_ADD" in translate("f00107 c3").c


def test_word_stack():
    m, _ = sample(bytes.fromhex("6650 6659 c3"))
    assert m.r[1] == 0x5678 and m.r[4] == machine.ENTRY_ESP+4
    assert m.wset == {machine.ENTRY_ESP-1, machine.ENTRY_ESP-2}


def test_aam():
    m, _ = sample(bytes.fromhex("d40a c3"))
    assert m.r[0] == 0x12340c00 and m.zf and m.pf and not m.sf
    assert m.undef == machine.OF | machine.AF | machine.CF
    assert "xb_divide_fault" in translate("d400 c3").c
    with pytest.raises(machine.Fault, match="divide"):
        sample(bytes.fromhex("d400 c3"))


def test_overlap():
    blob = "7402 66a989cf c3"
    assert "goto L_00401006" in translate(blob).c
    assert sample(bytes.fromhex(blob))[0].r[7] != 2
    assert sample(bytes.fromhex("7502 66a989cf c3"))[0].r[7] == 2
    assert not translate("7402 66a931cf c3").c
    assert not translate(blob, [4]).c


@pytest.mark.parametrize("prefix,stride", [("", 4), ("66", 2)])
def test_environment(prefix, stride):
    code = prefix + "dd37 " + prefix + "dd27 c3"
    res = translate(code)
    assert res.c and res.uses_x87
    m = machine.Machine(bytes.fromhex(code), BASE, vectors.mem_image())
    addr = machine.SCR_BASE+1
    v = machine.Vec([0]*6+[addr], 0, [0]*16, [0]*8,
                    fpu=[0x127f, [(0x3fff, 1 << 63), (0, 0)]])
    m.run(machine.Fn(BASE, res.walk.insns, {}, {}), v)
    assert len(m.wset) == stride*7+80 and m.load(addr, 2) == 0x127f
    assert m.load(addr+stride, 2) == 6 << 11
    assert m.load(addr+2*stride, 2) == 0x4fff
    assert m.load(addr+7*stride, 10) == (0x3fff << 64) | 1 << 63
    assert m.ftop == 6 and m.fempty == 63 and m.fst[6:] == v.fpu[1]
    m.reset(v)
    i = res.walk.insns[BASE]
    machine.OPS[i.mn](m, i)
    assert m.fcw == 0x37f and m.fempty == 255 and m.ftop == 0
    m.store(addr+7*stride+8, 2, 0x4000)
    m.store(addr+stride, 2, (6 << 11) | 0x8081)
    i = res.walk.insns[BASE+i.size]
    machine.OPS[i.mn](m, i)
    assert m.fst[6] == (0x4000, 1 << 63) and m.fsw == 1
