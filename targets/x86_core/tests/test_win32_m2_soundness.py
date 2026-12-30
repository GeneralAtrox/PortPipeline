"""Small, hand-encoded x86 programs for frame, convention, and reference memory checks."""
import json
from pathlib import Path
import shutil
import subprocess
import sys
from types import SimpleNamespace

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import xb_prepare
import slice_compare
import slice_ref
import xb_build
from xbref import machine, vectors, x87
from x86core import func, inline

BASE = 0x401000


@pytest.fixture(autouse=True)
def isolate(monkeypatch):
    monkeypatch.setattr(func, "_PURGE", {})
    monkeypatch.setattr(func, "_FDELTA", {})
    monkeypatch.setattr(inline, "_KNOWN", {})
    for name in ("SCR_BASE", "STK_BASE", "ENTRY_ESP", "BIG_BASE"):
        if hasattr(machine, name):
            monkeypatch.setattr(machine, name, getattr(machine, name))
    machine.place(0, 0)


def program(code, starts=(0,)):
    buf = bytes.fromhex(code)
    section = dict(va=BASE, vsize=len(buf), rawsize=len(buf), flags=0x60000020)
    return SimpleNamespace(base=BASE, buf=buf, info={"platform": "win32_x86"}, sections=[section],
                           section=lambda a: section, limit=lambda a: BASE + len(buf),
                           functions={BASE + n: {} for n in starts}, threads=False, wide=False,
                           inline_helpers=True, IMPORT="import")


def reference(ws):
    code = func.walk(ws, BASE)
    assert not code.blockers
    return (machine.Machine.from_workspace(ws, vectors.mem_image()),
            machine.Fn(BASE, code.insns, {}, {}, end=BASE + len(ws.buf)))


def vector():
    return machine.Vec([0] * 7, 0, [0] * 16, [0] * 8)


@pytest.mark.parametrize("body", [
    "83e4f0c3", "5cc3", "c9c3",  # AND ESP,-16 / POP ESP / LEAVE
    "558bec83e4f0c9c3", "c3",  # known balanced returns
    "740250c35cc3", "740150c3",  # unknown second return / conflicting ESP at a join
])
def test_no_false_helper(body):
    ws = program("e801000000c3" + body, (0, 6))
    w = func.walk(ws, BASE)
    assert not w.blockers and not w.inlined and w.calls == {BASE + 6}


def test_known_frame_helper():
    # POP EAX, PUSH ECX, PUSH EAX, RET leaves ECX on the caller's stack.
    ws = program("e801000000c3585150c3", (0, 6))
    w = func.walk(ws, BASE)
    assert not w.calls and w.insns[BASE].inline and BASE + 9 in w.inlined


@pytest.mark.parametrize("analyse,limit,want", [(func.purge, 8, 4), (func.fdelta, 7, 1)])
@pytest.mark.parametrize("shallow_first", [False, True])
def test_cutoff_order(analyse, limit, want, shallow_first):
    # Two tail jumps to FLD1, RET 4. The cutoff also invalidates the intermediate result.
    ws = program("eb00eb00d9e8c20400", (0, 2, 4))
    if shallow_first:
        assert analyse(ws, BASE + 2) == want
        assert analyse(ws, BASE) == want
    assert analyse(ws, BASE, limit - 2) is None
    assert analyse(ws, BASE + 4, limit) is None
    assert analyse(ws, BASE + 4) == want
    assert analyse(ws, BASE + 2) == want
    assert analyse(ws, BASE) == want
    assert analyse(ws, BASE, limit - 2) is None
    assert None not in [*func._PURGE.values(), *func._FDELTA.values()]


def test_tail_cycle():
    ws = program("eb00ebfc", (0, 2))
    assert func.purge(ws, BASE) is func.fdelta(ws, BASE) is None


def test_trace_rejects_readonly_poke():
    from xbref import repair
    m, fn = reference(program("c3"))
    aid = repair.Aid(m, fn, 3, vectors.apply, vectors.mem_operands)
    fault = aid.run(fn, vector(), 10, (("m", BASE, 1), 0x90))
    assert fault and "read-only" in fault.why and not aid.t.over
    assert aid.run(fn, vector(), 10, (("m", machine.SCR_BASE, 1), 0x90)) is None


@pytest.mark.parametrize("after", ["", "d9e8", "d9e8d8c1", "d9e8ddd8"])
@pytest.mark.parametrize("value,cc", [(x87.ZERO, 0x4000), (x87.from_int(1), 0x100), (x87.QNAN, 0x4500)])
def test_fldcw_compare_bits(after, value, cc):
    # FLDZ, FCOM ST(1), optional arithmetic, FLDCW [esp+4], FNSTSW AX.
    m, fn = reference(program("d9eed8d1" + after + "d96c2404dfe0c3"))
    v = vector()
    v.stack[0], v.fpu = 0x23F, [0x33F, [value]]
    m.run(fn, v)
    assert m.r[0] & 0x4500 == cc and not m.fundef


def test_fnstcw_reset_and_load():
    # FNSTCW [esp+8], FLDCW [esp+4], FNSTCW [esp+12].
    m, fn = reference(program("d97c2408d96c2404d97c240cc3"))
    v = vector()
    v.stack[0], v.fpu = 0x23F, [0x33F, []]
    m.run(fn, v)
    assert (m.load(machine.ENTRY_ESP + 8, 2), m.load(machine.ENTRY_ESP + 12, 2)) == (0x37F, 0x27F)


def test_fldcw_does_not_define_unknown_bits():
    m, fn = reference(program("d96c2404dfe0c3"))
    v = vector()
    v.stack[0], v.fpu = 0x23F, [0x33F, []]
    with pytest.raises(machine.Fault, match="undefined x87"):
        m.run(fn, v)


def test_tls_prepare_image(tmp_path, monkeypatch):
    # FS:[18h] -> EAX, FS:[2Ch] -> ECX, TLS slot 3 -> EDX, read one byte at offset 8.
    ws = program("64a118000000648b0d2c0000008b510c0fb65a08c3")
    info = dict(ws.info, base=ws.base, sections=ws.sections, image_size=len(ws.buf), imports=[])
    (tmp_path / "image.json").write_text(json.dumps(info))
    (tmp_path / "image.bin").write_bytes(ws.buf)
    (tmp_path / "catalog_inputs.json").write_text(json.dumps({"functions": [{"addr": "00401000"}]}))
    monkeypatch.setattr(xb_prepare, "_P", {})
    monkeypatch.setattr(slice_ref, "WS", None)
    monkeypatch.setattr(slice_ref, "MACH", None)
    monkeypatch.setitem(sys.modules, "core", SimpleNamespace(paths=SimpleNamespace(ROOT=tmp_path, STATE=tmp_path)))
    xb_prepare._init(tmp_path)
    mem = xb_prepare.mem_file().read_bytes()
    m = slice_ref.MACH
    assert m.mem0 == mem == xb_prepare._P["gen"].mem0
    assert mem != vectors.mem_image()
    m.run(machine.Fn(BASE, func.walk(ws, BASE).insns, {}, {}), vector())
    assert m.r[0] == m.fs_base and m.r[1] == m.load(m.fs_base + 0x2C, 4)
    assert m.r[2] != m.load(m.r[1], 4) and m.r[3] == m.load(m.r[2] + 8, 1)


def test_rescue_far_field_and_reset():
    # MOV EAX,[ECX+500000h] needs an object well beyond the first draw's scratch region.
    m, fn = reference(program("8b8100005000c3"))
    vs, stats = vectors.generate(m, fn, 42)
    assert stats["second stage kept"] >= vectors.NVEC
    for v in vs:
        m.run(fn, v)
        assert machine.BIG_BASE <= v.regs[1] < machine.BIG_BASE + machine.BIG_SIZE
    a = machine.BIG_BASE + machine.SCR_SIZE - 1
    expected = m.load(a, 4)
    m.store(a, 4, expected ^ 0xFFFFFFFF)
    assert m.load(a, 4) != expected
    m.reset(vector())
    assert m.load(a, 4) == expected
    with pytest.raises(machine.Fault):
        m.load(machine.BIG_BASE + machine.BIG_SIZE - 1, 2)


def test_first_draw_limits_and_replay():
    # A 257th call is legal for replay but requires a second-stage retry during selection.
    m, fn = reference(program("ffd0" * 257 + "c3"))
    fn.sites = {BASE + 2 * i: 0 for i in range(257)}
    m.call_limit = machine.FIRST_CALL_LIMIT
    with pytest.raises(machine.Fault, match="call limit"):
        m.run(fn, vector())
    assert len(m.calls) == 256
    m.call_limit = machine.CALL_MAX
    m.run(fn, vector())
    assert len(m.calls) == 257


@pytest.mark.parametrize("op", ["d9f4", "d9f5", "d9fd"])
def test_wide_exact_at_call_limit(op):
    # RDTSC consumes the final slot. FXTRACT, FPREM1 and FSCALE need none.
    ws = program("0f31" + op + "c3")
    ws.wide = True
    m, fn = reference(ws)
    v = vector()
    m.call_limit, v.fpu = 1, [0x37F, [x87.from_int(7), x87.from_int(2)]]
    m.run(fn, v)
    assert len(m.calls) == 1 and m.calls[0].startswith("C f0000031 ")


@pytest.mark.parametrize("op", ["0f31", "d9fe"])
def test_wide_mock_at_call_limit(op):
    ws = program("0f31" + op + "c3")
    ws.wide = True
    m, fn = reference(ws)
    v = vector()
    m.call_limit, v.fpu = 1, [0x37F, [x87.from_int(1)]]
    with pytest.raises(machine.Fault, match="call limit"):
        m.run(fn, v)
    assert len(m.calls) == 1


@pytest.mark.parametrize("op", ["d9f4", "d9fd"])
def test_wide_preserved_cc(op):
    # An exact operation that preserves C0/C2/C3 cannot define unknown bits.
    ws = program(op + "dfe0c3")
    ws.wide = True
    m, fn = reference(ws)
    v = vector()
    v.fpu = [0x37F, [x87.from_int(1), x87.ZERO]]
    with pytest.raises(machine.Fault, match="undefined x87"):
        m.run(fn, v)


def test_multibyte_nop_lengths_and_no_memory_reads():
    from x86core.decode import decode
    cs = pytest.importorskip("capstone")
    dis = cs.Cs(cs.CS_ARCH_X86, cs.CS_MODE_32)
    for prefix in ("", "66", "2e6666", "67", "64", "65", "f3"):
        for mod in range(4):
            for rm in range(8):
                for sib in range(256 if mod != 3 and rm == 4 and prefix != "67" else 1):
                    code = bytes.fromhex(prefix + "0f1f") + bytes([mod * 64 + rm, sib]) + bytes(5)
                    i = decode(code, 0, BASE)
                    assert i.mn == "nop" and not i.ops and not i.stop
                    assert i.size == next(dis.disasm_lite(code, BASE, 1))[1]
                    assert func.lift_one(i) == (";", func.lift.NONE)
    for bad in ("f00f1f00", "0f1fc8"):
        assert decode(bytes.fromhex(bad), 0, BASE).mn != "nop"


def test_runner_fnstcw_tls_and_big_reset(tmp_path):
    cc = shutil.which("cl")
    if not cc:
        pytest.skip("needs a Visual Studio x64 shell")
    # Read a poked dword across the 64 KiB wrap, overwrite it and its neighbour,
    # and read both unmodified words on the next vector. Store both x87 control words.
    # Invalid memory addresses in multi-byte NOPs must not fault or change state in C or xbref.
    ws = program("0f1f05ffffffff 660f1f8400ffffffff 670f1f06ffff 0f1fc0 8b1e8b7e048b6e08 890e895604 d97c2408 d9eed8d0 d9e8 d96c2404 d97c240c dfe0 "
                 "648b0d2c000000 8b490c 0fb65108 c3")
    ws.blockers = lambda addr, walk: {}
    result = func.translate(ws, BASE)
    assert result.c, result.blockers
    rt = Path(__file__).resolve().parents[1] / "runtime"
    win = rt.parents[1] / "win32_x86" / "runtime"
    addr = f"{BASE:08x}"
    mem = vectors.mem_image("win32_x86")
    m = machine.Machine.from_workspace(ws, mem)
    fn = machine.Fn(BASE, result.walk.insns, {}, {})
    job, ref = ["F " + addr], ["F " + addr]
    for n in range(2):
        v = vector()
        v.regs[5] = machine.BIG_BASE + machine.SCR_SIZE - 1
        v.stack[0], v.fpu = 0x23F, [0x33F, []]
        if n == 0:
            v.pokes[v.regs[5]] = 0xAB
            v.pokes[v.regs[5] + 8] = 0xCD  # poke without a subsequent store
        m.run(fn, v)
        job.extend(v.lines(n))
        ref.extend(m.result(n))
    (tmp_path / "case.c").write_text(result.c + "\n" + xb_build.table_c([addr]))
    (tmp_path / "job").write_text("\n".join(job) + "\n")
    (tmp_path / "mem").write_bytes(mem)
    (tmp_path / "img").write_bytes(ws.buf)
    sources = ["case.c", rt / "xb_runner.c", *(rt / f"xb_x87{s}.c" for s in ("", "_num", "_conv", "_trans"))]
    subprocess.run([cc, "/nologo", "/W4", "/WX", "/O2", "/fp:strict", f"/I{rt}", f"/I{win}",
                    *sources, "/Fecase.exe"], cwd=tmp_path, check=True)
    subprocess.run([tmp_path / "case.exe", "img", addr, "job", "mem", "out", f"{machine.SCR_BASE:x}"],
                   cwd=tmp_path, check=True)
    actual = slice_compare.parse_text((tmp_path / "out").read_text())[addr]["v"]
    for n, expected in slice_compare.parse_lines(ref)[addr]["v"].items():
        assert slice_compare.diff(expected, actual[n]) is None
