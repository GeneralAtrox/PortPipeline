"""Wide-only VC switch and instruction proofs, PE evidence and catalog exclusions."""
from pathlib import Path
import struct
import sys

import pytest

CORE = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(CORE), str(CORE / "translator"), str(CORE.parent / "win32_x86" / "tools")]
import catalog_inputs
import find_starts
from xbref import machine, vectors
from x86core import func
from x86core.decode import decode
from x86core.workspace import Workspace

BASE = 0x401000


def translate(code, wide=True):
    ws = Workspace.__new__(Workspace)
    ws.buf, ws.base, ws.wide = bytes(code), BASE, wide
    ws.functions, ws.starts = {BASE: {}}, [BASE]
    ws.sections = [dict(va=BASE, vsize=len(code), rawsize=len(code))]
    return func.translate(ws, BASE)


def run(code, xmm=None, fp=None):
    res = translate(code)
    assert res.c, res.blockers
    m = machine.Machine(code, BASE, vectors.mem_image())
    v = machine.Vec([1, 2, 3, 4, 5, 6, 7], 0x845, list(range(16)), list(range(10, 18)), xmm=xmm, fpu=fp)
    m.run(machine.Fn(BASE, res.walk.insns, {}, {}), v)
    return m


@pytest.mark.parametrize("fp", [None, [0x37f, []]])
def test_timestamp_preserves_flags_stack_and_wraps(fp):
    code = bytes.fromhex("0f31" * 9 + "c3")
    assert not translate(code, False).c
    assert translate(code).c.count("xb_mock_rdtsc(c)") == 9
    m = run(code, fp=fp)
    assert m.r == [10, 2, 11, 4, machine.ENTRY_ESP + 4, 5, 6, 7]
    assert m.flags_word() == 0x845 and not m.undef and not m.wset
    assert len(m.calls) == 9 and all(c.startswith("C f0000031 ") for c in m.calls)
    assert m.calls[0].split()[2:5] == ["00000001", "00000002", "00000003"]
    assert m.calls[-1].split()[2:5] == ["00000011", "00000002", "0000000a"]
    assert (" Y " in m.calls[0]) == bool(fp)


def test_sse2_prefix_and_approximate_boundary():
    for raw in ("660f6fc0", "f30f7fc0", "660ffec0"):
        assert translate(bytes.fromhex(raw + "c3")).c
        assert not translate(bytes.fromhex(raw + "c3"), False).c
    assert decode(bytes.fromhex("0f6fc0"), 0, BASE).mn == "movq"
    assert translate(bytes.fromhex("f30f5bc0c3")).c
    assert not translate(bytes.fromhex("f30f5bc0c3"), False).c
    for op in ("0f52c0", "0f53c0"):
        assert not translate(bytes.fromhex(op + "c3")).c


def test_packed_conversions_both_directions_and_aliasing():
    code = bytes.fromhex("660f5bc0 0f5bc9 c3")
    assert not translate(code, False).c
    m = run(code, [0x3fc00000, 0x40200000, 0x7fc00000, 0x7f800000,
                   0xffffffff, 0x80000000, 0x7fffffff, 0x1000001] + [0] * 24)
    assert m.xmm[0] == [2, 2, 0x80000000, 0x80000000]
    assert m.xmm[1] == [0xbf800000, 0xcf000000, 0x4f000000, 0x4b800000]
    s = translate(bytes.fromhex("640f5b00c3"))
    assert s.c and "c->fs_base" in s.c and s.c.count("xb_cvtsi2ss") == 4


def test_alignment_noops_only_in_wide_mode():
    code = bytes.fromhex("8bff 8d2424 c3")
    for stmt in ("edi = edi;", "esp = esp;"):
        assert stmt in translate(code, False).c
        assert stmt not in translate(code).c


def dispatch(prefix, n, sib=0x85, remap=b""):
    # Index table at +0x100. The guard branches over the dispatch to RET.
    buf = bytearray(0x200)
    code = prefix + bytes([0xff, 0x24, sib]) + struct.pack("<I", BASE + 0x100)
    buf[:len(code) + 1] = code + b"\xc3"
    struct.pack_into("<%dI" % n, buf, 0x100, *([BASE + len(code)] * n))
    buf[0x180:0x180 + len(remap)] = remap
    return translate(buf)


def test_long_scheduled_sse_guard_and_clobbers():
    prefix = "83f804" + "f30f110c24" * 24
    assert dispatch(bytes.fromhex(prefix + "7707"), 5).c
    for bad in ("f30f2dc0", "0f2fc0", "40"):
        assert not dispatch(bytes.fromhex(prefix + bad + "7707"), 5).c


def test_biased_selector_uses_shifted_map_only():
    guard = bytes.fromhex("8d57fc 83fa02 770e 0fb687") + struct.pack("<I", BASE + 0x17c)
    res = dispatch(guard, 3, remap=b"\x02\x00\x01")
    assert res.c and list(res.walk.byte_tables.values()) == [(BASE + 0x180, BASE + 0x183)]
    assert not dispatch(guard.replace(b"\x57", b"\x56"), 3, remap=b"\x02\x00\x01").c


def test_register_limit_requires_equality_on_every_incoming_edge():
    guard = bytes.fromhex("83ff07 750b 39f8 7707")
    assert dispatch(guard, 8).c
    assert not dispatch(bytes.fromhex("7405") + guard, 8).c
    assert not dispatch(guard.replace(b"\x75", b"\x74"), 8).c


def test_division_remainder_requires_single_entry_and_unchanged_counter():
    # cmp ebp,12 / jb dispatch / multiply-high and shift / store quotient /
    # add ecx,12 / sub ebp,12 / sub dword [esp+28],1 / jne loop
    code = bytes.fromhex("83fd0c 721b b8abaaaaaa f7e5 c1ea03 8954241c 83c10c 83ed0c 836c241c01 75f3")
    assert dispatch(code, 12, 0xad).c
    for old, new in (("abaaaaaa", "aaaaaaab"), ("ea03", "ea02"), ("ed0c", "ed0b"),
                     ("241c01", "241801"), ("83c10c", "890424"), ("83c10c", "83c50c")):
        assert not dispatch(code.replace(bytes.fromhex(old), bytes.fromhex(new)), 12, 0xad).c
    assert not dispatch(b"\x74\x13" + code, 12, 0xad).c


def finder(buf):
    sections = [dict(va=BASE + k * 0x100, rawsize=0x100, code=not k) for k in range(2)]
    return find_starts.Finder(buf, BASE, sections, 0)


def test_structural_eh_stub_without_proven_host():
    buf = bytearray(b"\xcc" * 256 + bytes(256))
    buf[0x20:0x2a] = struct.pack("<BIBi", 0xb8, BASE + 0x100, 0xe9, 0x50 - 0x2a)
    buf[0x40] = buf[0x50] = 0xc3
    struct.pack_into("<III", buf, 0x100, 0x19930522, 1, BASE + 0x120)
    struct.pack_into("<II", buf, 0x120, 0xffffffff, BASE + 0x40)
    rows = {r[0]: r for r in finder(buf).run().rows()}
    assert rows[BASE + 0x20][5] == "ehstub" and rows[BASE + 0x40][5] == "unwind"
    for offset in (0x25, 0x100, 0x27):
        bad = buf.copy()
        bad[offset] ^= 0x80
        assert all(r[5] != "ehstub" for r in finder(bad).run().rows())


def test_stub_takes_priority_over_aligned_gap_inside_its_displacement():
    buf = bytearray(b"\xcc" * 256 + bytes(256))
    buf[0x10] = 0xc3
    buf[0x20:0x28] = bytes.fromhex("8b4dfc e9 e8ffffff")
    buf[0x28:0x32] = struct.pack("<BIBi", 0xb8, BASE + 0x100, 0xe9, 0x10 - 0x32)
    struct.pack_into("<III", buf, 0x100, 0x19930522, 1, BASE + 0x120)
    struct.pack_into("<II", buf, 0x120, 0xffffffff, BASE + 0x20)
    rows = {r[0]: r for r in finder(buf).run().rows()}
    assert rows[BASE + 0x28][5] == "ehstub" and BASE + 0x30 not in rows


def test_padded_code_crossing_a_spurious_data_pointer():
    buf = bytearray(b"\xcc" * 256 + bytes(256))
    buf[16:24] = bytes.fromhex("8bce 892dcc168901")
    buf[24] = 0xc3
    struct.pack_into("<I", buf, 256, BASE + 21)
    rows = {r[0]: r for r in finder(buf).run().rows()}
    assert BASE + 21 not in rows and rows[BASE + 16][3] == "candidate"


def test_candidate_parts_are_excluded_but_orphans_raise(tmp_path):
    path = tmp_path / "list.tsv"
    part = "1010\t1011\t1\tproven\ttable\tcatch\t1000\n"
    path.write_text("header\n1000\t1011\t17\tcandidate\tgap\tfunction\t\n" + part)
    assert catalog_inputs.functions({}, path) == ([], ["00001000"])
    path.write_text("header\n" + part)
    with pytest.raises(ValueError, match="no listed function"):
        catalog_inputs.functions({}, path)


def test_tier0_nested_ranges_anchors_and_boundaries(tmp_path):
    path = tmp_path / "ranges.tsv"
    path.write_text("va_start\tva_end\tlibrary\n0x30\t0x50\tSDK\n38\t40\tcodec\n10\t\tCRT\n")
    funcs = [dict(addr=a, end=a + 16) for a in (0x10, 0x18, 0x30, 0x38, 0x40, 0x50)]
    ranges = catalog_inputs.exclusions(path, funcs, 0, 0x60)
    assert ranges == [["00000000", "00000010"], ["00000018", "00000030"], ["00000050", "00000060"]]
    assert [f.get("tier0_library") for f in funcs] == ["CRT", None, "SDK", "codec", "SDK", None]
    path.write_text("va_start\tva_end\tlibrary\n10\t0f\tbroken\n")
    with pytest.raises(ValueError, match="invalid library range"):
        catalog_inputs.exclusions(path, funcs, 0, 0x60)


def test_new_bound_cancels_unrelated_byte_load():
    buf = bytearray(b"\xcc" * 256 + bytes(256))
    code = bytes.fromhex("0fb680") + struct.pack("<I", BASE + 0x180)
    code += bytes.fromhex("83f801 7707 ff2485") + struct.pack("<I", BASE + 0x80)
    buf[:len(code)+1] = code + b"\xc3"
    buf[32] = buf[48] = 0xc3
    struct.pack_into("<II", buf, 128, BASE + 32, BASE + 48)
    f = finder(buf).run(exports=[BASE])
    assert f.ins[BASE + len(code) - 7][2] == (BASE + 32, BASE + 48)
    assert f.tables == {BASE + 128: 8}


@pytest.mark.parametrize("guard,count", [
    ("83f800 7707", 1), ("83f801 7307", 1), ("83fe00 7707", 2),
    ("83f800 7407", 2), ("83f800 40 7707", 2), ("83f800 7709 8b06", 2)])
def test_switch_hint_requires_live_selector_and_unsigned_guard(guard, count):
    buf = bytearray(b"\xcc" * 256 + bytes(256))
    code = bytes.fromhex(guard + " ff2485") + struct.pack("<I", BASE + 256)
    buf[:len(code)+1] = code + b"\xc3"
    # Case zero jumps back to the dispatch, so a self-reach test alone
    # cannot distinguish this slot from an independent function pointer.
    buf[32:34] = bytes.fromhex("eb de")
    buf[48] = 0xc3
    struct.pack_into("<II", buf, 256, BASE + 32, BASE + 48)
    f = finder(buf).run(exports=[BASE])
    assert f.tables[BASE + 256] == 4 * count
    assert BASE + 32 not in f.ev


def test_gap_callback_needs_proven_store_and_clean_neighbour():
    buf = bytearray(b"\xcc" * 256 + bytes(256))
    # Non-aligned export. Two adjacent bodies initially lack end evidence.
    store = bytes.fromhex("c745fc") + struct.pack("<I", BASE + 0x27)
    buf[1:9] = store + b"\xc3"
    buf[0x20:0x27] = bytes.fromhex("b8 11111111 40 c3")
    buf[0x27:0x2d] = bytes.fromhex("e8 0c000000 c3")
    buf[0x38] = 0xc3
    f = finder(buf).run(exports=[BASE + 1])
    assert f.ev[BASE + 0x27] == {"imm"} and "call" in f.ev[BASE + 0x38]
    assert BASE + 0x20 in f.cand and BASE + 0x20 not in f.ev
    # A speculative store must never bootstrap another candidate or its calls.
    buf[0x51] = 0xc3
    f = finder(buf).run(exports=[BASE + 0x51])
    assert BASE + 1 in f.cand and BASE + 0x27 in f.cand
    assert not {BASE + 0x27, BASE + 0x38} & f.ev.keys()
    buf[0x26] = 0x40  # now a fallthrough, not the end of a neighbour
    assert BASE + 0x27 not in finder(buf).run(exports=[BASE + 1]).ev


def test_vtable_reconciliation_retracts_calls_and_keeps_valid_slot():
    buf = bytearray(b"\xcc" * 256 + bytes(256))
    # Two slot entries are visited before the real function. One lands
    # in a mov immediate that looks like a call, the other is padding.
    buf[1:9] = bytes.fromhex("b8 e859000000 c3 c3")
    buf[0x60] = 0xc3
    struct.pack_into("<IIII", buf, 0x100, BASE+0x140, BASE+1, BASE+2, BASE+0x20)
    struct.pack_into("<IIII", buf, 0x140, 0, 0, 0, BASE+0x160)
    buf[0x168:0x16b] = b".?A"
    f = finder(buf).run()
    assert f.slots[BASE+2] == [(BASE+0x104, BASE+0x108)]
    assert BASE+1 in f.ev and BASE+2 not in f.ev and BASE+0x20 not in f.ev
    assert BASE+0x60 not in f.ev


def test_table_displaces_earlier_pointer():
    buf = bytearray(b"\xcc" * 256 + bytes(256))
    # The first target address itself begins with RET, so the pointer
    # can initially pass the weak flow check.
    struct.pack_into("<I", buf, 0x10, BASE + 0xc3)
    buf[0xc3] = 0xc3
    buf[0x40:0x4d] = bytes.fromhex("83f800 7707 ff2485") + struct.pack("<I", BASE + 16) + b"\xc3"
    struct.pack_into("<II", buf, 0x100, BASE+16, BASE+64)
    f = finder(buf).run()
    assert BASE + 16 not in f.ev and f.cov[16:20] == b"\x03"*4
    assert BASE + 64 in f.ev


def test_printable_slot_is_not_a_rejection_reason():
    base = 0x41414100
    buf = bytearray(b"\xcc" * 256 + bytes(256))
    buf[65] = 0xc3
    struct.pack_into("<II", buf, 0x100, base+0x140, base+65)
    struct.pack_into("<IIII", buf, 0x140, 0, 0, 0, base+0x160)
    buf[0x168:0x16b] = b".?A"
    sections = [dict(va=base + k * 0x100, rawsize=0x100, code=not k) for k in range(2)]
    f = find_starts.Finder(buf, base, sections, 0).run()
    assert "vtable" in f.ev[0x41414141]


def test_original_esp_and_discarded_slot():
    # Read the saved ESP into the saved EAX, overwrite the saved ESP, then restore.
    code = bytes.fromhex("60 8b44240c 8944241c c744240c efbeadde 31db 61 c3")
    m = run(code)
    assert m.r == [machine.ENTRY_ESP, 2, 3, 4, machine.ENTRY_ESP + 4, 5, 6, 7]
    assert m.load(machine.ENTRY_ESP-20, 4) == 0xdeadbeef
    assert m.wset == set(range(machine.ENTRY_ESP-32, machine.ENTRY_ESP))
    for raw in ("6660", "6661"):
        assert not translate(bytes.fromhex(raw + "c3")).c


def test_spilled_byte_proof_rechecked_on_late_table_edge():
    head = bytes.fromhex("83f802 771d c744241000000000 8a80") + struct.pack("<I", BASE+0x180)
    code = head + bytes.fromhex("88442410 8b442410")
    res = dispatch(code, 3, remap=b"\x02\x00\x01")
    assert res.c and list(res.walk.byte_tables.values()) == [(BASE+0x180, BASE+0x183)]
    for old, new in (("88442410", "88442411"), ("8b442410", "8b442414"), ("8a80", "8a81"),
                     ("88442410", "88642410"), ("c744241000", "c744241001")):
        assert not dispatch(code.replace(bytes.fromhex(old), bytes.fromhex(new)), 3, remap=b"\x02\x00\x01").c
    assert not dispatch(head + b"\x50" + code[len(head):], 3).c
    buf = bytearray(512)
    buf[:len(code)+8] = code + bytes.fromhex("ff2485") + struct.pack("<I", BASE+0x100) + b"\xc3"
    struct.pack_into("<I", buf, 256, BASE+13)  # a case bypasses the zero store
    assert not translate(buf).c


@pytest.mark.parametrize("raw,want", [
    ("660ffec1", [0, 0x80000000, 0, 8]),
    ("660fefc1", [0xfffffffe, 0x7ffffffe, 0, 0]),
    ("660f62c1", [0xffffffff, 1, 0x7fffffff, 1]),
    ("660f6ac1", [0x80000000, 0x80000000, 4, 4]),
    ("660f61c1", [0x1ffff, 0xffff, 0x1ffff, 0x7fff]),
    ("660f69c1", [0, 0x80008000, 0x40004, 0]),
    ("660fe5c1", [0xffff, 0xffff, 0x40000000, 0]),
    ("660fedc1", [0xffff0000, 0x7fff0000, 0x80000000, 8]),
    ("660ff5c1", [0xffffffff, 0xffffffff, 0x40000000, 16]),
    ("660f72e020", [0xffffffff, 0, 0xffffffff, 0]),
    ("660fe2c1", [0xffffffff, 0, 0xffffffff, 0]),
    ("660f6ec1", [2, 0, 0, 0]),
    ("660f6fc1", [1, 1, 0x80000000, 4]),
    ("f30f7fc8", [1, 1, 0x80000000, 4]),
])
def test_packed_dwords(raw, want):
    code = bytes.fromhex(raw + "c3")
    src = [0xffffffff, 0x7fffffff, 0x80000000, 4, 1, 1, 0x80000000, 4] + [0]*24
    m = run(code, src)
    assert m.xmm[0] == want and m.xmm[1] == src[4:8]
    assert m.flags_word() == 0x845 and not translate(code).uses_x87


def test_packed_aliases_and_alignment():
    x = [0x80008000]*4 + [0]*28
    assert run(bytes.fromhex("660ff5c0 c3"), x).xmm[0] == [0x80000000]*4
    for prefix in ("66", "f3"):
        code = bytes.fromhex(prefix + "0f7f4424e0 " + prefix + "0f6f4c24e0 c3")
        assert run(code, x).xmm[1] == x[:4]
    for raw in ("660f7f4424e1", "660f6f4424e1", "660ffe4424e1"):
        with pytest.raises(machine.Fault, match="unaligned"):
            run(bytes.fromhex(raw + "c3"), x)
    assert run(bytes.fromhex("f30f7f4424e1 f30f6f4c24e1 c3"), x).xmm[1] == x[:4]
    assert run(bytes.fromhex("660f72d001c3"), x).xmm[0] == [0x40004000]*4
    for raw in ("f20f6fc0", "66f30f6fc0", "660f722000", "660f72c801", "f30ffec0"):
        assert not translate(bytes.fromhex(raw + "c3")).c


def test_add_repairs_global_with_index_and_respects_readonly():
    from collections import Counter
    import random
    # mov eax,12; add eax,[global]; mov ecx,[eax+c4]; ret
    code = bytes.fromhex("b80c000000 0305") + struct.pack("<I", BASE+32) + bytes.fromhex("8b88c4000000 c3") + bytes(32)
    r = translate(code)
    fn = machine.Fn(BASE, r.walk.insns, {}, {}, end=BASE+18)
    m = machine.Machine(code, BASE, vectors.mem_image())
    v = vectors.base_vectors(1, 1)[0]
    assert vectors.attempt(m, fn, v, random.Random(1), Counter())
    assert set(v.pokes) == set(range(BASE+32, BASE+36))
    assert m.org[0] == (("m", BASE+32), 12)
    assert machine.SCR_BASE < m.r[0] < machine.SCR_BASE+machine.SCR_SIZE
    ro = machine.Machine(code, BASE, vectors.mem_image(), [(BASE+32, BASE+36)])
    with pytest.raises(machine.Fault, match="read-only"):
        ro.run(fn, v)


def test_guard_rescue_preserves_buffer_and_shortens_loop():
    from xbref import repair, rescue
    # Loop forever unless the 16-bit argument is zero. A pointer in the
    # second argument must remain usable for the write on both paths.
    code = bytes.fromhex("66837c240400 8b442408 8908 75fc c3")
    r = translate(code)
    fn = machine.Fn(BASE, r.walk.insns, {}, {})
    m = machine.Machine(code, BASE, vectors.mem_image())
    v = vectors.base_vectors(7, 1)[0]
    v.stack[:2] = [123, 0]
    aid = repair.Aid(m, fn, 7, vectors.apply, vectors.mem_operands)
    assert rescue.short_loop(aid, fn, v)
    m.run(fn, v, 12)
    assert m.load(m.r[0], 4) == v.regs[1]
    assert v.stack[0] == 0 and machine.SCR_BASE <= m.r[0] < machine.SCR_BASE + machine.SCR_SIZE


def test_rescue_matches_small_end_marker_in_scratch():
    from xbref import repair, rescue
    # cmp [ecx+40],32; jne entry; ret
    code = bytes.fromhex("83792820 75fa c3")
    r = translate(code)
    fn = machine.Fn(BASE, r.walk.insns, {}, {})
    m = machine.Machine(code, BASE, vectors.mem_image())
    v = vectors.base_vectors(9, 1)[0]
    v.regs[1] = machine.SCR_BASE + 0x1000
    aid = repair.Aid(m, fn, 9, vectors.apply, vectors.mem_operands)
    assert rescue.short_loop(aid, fn, v)
    m.run(fn, v, 4)
    assert m.load(v.regs[1] + 40, 4) == 32
