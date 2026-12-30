"""Compare compiled x86 fixtures against independent hand-encoded xbref programs."""
import json
from pathlib import Path
import stat
import struct
import sys

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import export_decomp_packets as packets
import w32_cpp_judge as judge
import slice_ref
from xbref import machine

BASE, OBJ, ADDR = 0x400000, 0x2002000, "00400100"
native = pytest.mark.skipif(sys.platform != "win32", reason="requires Win32 x86 MSVC")


def write(path, content):
    path.parent.mkdir(exist_ok=True, parents=True)
    if isinstance(content, bytes):
        path.write_bytes(content)
    else:
        path.write_text(content if isinstance(content, str) else json.dumps(content), encoding="utf-8")


def test_export(tmp_path):
    ws = tmp_path / "ws"
    tsv = tmp_path / "library_ranges.tsv"
    write(tsv, "va_start\tva_end\tlibrary\n0x401000\t0x402000\tCRT\n"
               "0x404000\t\tanchor\n0x405100\t0x405110\tother\n")
    statuses, functions = {}, []
    for n in range(1, 8):
        a = 0x400000 + n * 0x1000
        addr = f"{a:08x}"
        functions.append(dict(addr=addr, tier0_library=n == 7))
        statuses[addr] = "FAIL" if n == 6 else "PASS"
        body = [(a, "64a100000000")] + [(a + i, "90") for i in range(6, 256 if n == 3 else 257)]
        write(ws / "packets" / addr / "asm.txt", "".join(f"{x:08x} {data} op\n" for x, data in body))
        write(ws / "matched" / f"{addr}.c", f"void xb_fn_{addr}(XbCpu *c) {{ c->eax = 9; }}")
        h = ws / "harness" / addr
        write(h / "oracle_summary.json", dict(dev_valid=1, hidden_valid=1))
        write(h / "vectors.txt", f"F {addr}\nT 401000 4 1\nV 0\nV 1\n")
        write(h / "expected.txt", "".join(f"V {i} OK 9 0 0 0 02f03008 0 0 0 0\nY 37f 3800 7f\n"
                                           for i in range(2)))
    write(ws / "catalog_inputs.json", dict(functions=functions))
    write(ws / "state/translator_verdicts.json", dict(functions=statuses))
    exports = []
    for run in ("one", "two"):
        out = tmp_path / run
        assert packets.export(ws, out, tsv) == 1
        path, = out.iterdir()
        assert not path.stat().st_mode & stat.S_IWRITE
        exports.append(path.read_bytes())
        path.chmod(stat.S_IWRITE | stat.S_IREAD)
    assert exports[0] == exports[1]
    packet = json.loads(exports[0])
    assert packet["schema"] == "win32_x86.behavior.v1"
    assert packet["addr"] == "00402000" and packet["bytes"] == 257
    assert packet["verdict"] == "PASS" and "xb_readable_entry" in packet["readable_c"]
    assert packet["oracle_summary"]["hidden_valid"] == 1
    abi = packet["abi"]
    assert (abi["purge"], abi["fdelta"], abi["fs0_sites"]) == (4, 1, ["00402000"])
    assert abi["calls"] == [dict(kind="T", address="00401000", purge=4, fdelta=1)]
    assert len(list(packets.packets(ws, packets.exclusions(tsv), 255))) == 2


# Hand-written x86 oracle bodies. Each begins at 00400100.
BODIES = {
    "add": ("8b442404 03442408 c3", "unsigned __cdecl add(unsigned a,unsigned b)"
            "{volatile unsigned t[8];t[3]=a;return t[3]+b;}", "cdecl", 0, "eax"),
    "sub": ("8b442404 2b442408 c20800", "unsigned __stdcall sub(unsigned a,unsigned b)"
            "{return a-b;}", "stdcall", 8, "eax"),
    "mix": ("33ca 8b442404 03c1 c20400", "unsigned __fastcall mix(unsigned a,unsigned b,unsigned c)"
            "{return (a^b)+c;}", "fastcall", 4, "eax"),
    "Obj::set": ("8b442404 894104 c20400", "struct Obj{unsigned x,y;unsigned set(unsigned a)"
                 "{y=a;return a;}};", "thiscall", 4, "eax"),
    "wide": ("8b442404 8b542408 c3", "unsigned __int64 wide(unsigned a,unsigned b)"
             "{return ((unsigned __int64)b<<32)|a;}", "cdecl", 0, "edx:eax"),
    "fp": ("dd442404 c3", "double fp(double a){return a;}", "cdecl", 0, "st(0)"),
    "Obj::send": ("ff742404 8b01 ff10 c20400", "struct Obj{virtual unsigned f(unsigned);"
                  "unsigned send(unsigned a){return f(a)+0u;}};", "thiscall", 4, "eax"),
    "poke": ("8b442404 a300054000 c3", "void poke(unsigned a){*(volatile unsigned*)0x400500=a;}",
             "cdecl", 0, "void"),
    "notify": ("ff742404 e8f70e0000 83c404 40 c3", 'extern "C" unsigned cb(unsigned);'
               "unsigned notify(unsigned a){return cb(a)+1;}", "cdecl", 0, "eax"),
    "fp_call": ("e8fb0e0000 c3", 'extern "C" double value_fn();'
                "double fp_call(){return value_fn();}", "cdecl", 0, "st(0)"),
    "two": ("6a00 e8f90e0000 83c404 50 e8f00e0000 83c404 c3", 'extern "C" unsigned cb(unsigned);'
            "unsigned two(){return cb(cb(0));}", "cdecl", 0, "eax"),
    "imp": ("ff742404 ff1500044000 40 c3", "unsigned imp(unsigned a){"
            "typedef unsigned (__stdcall *F)(unsigned);return (*(F*)0x400400)(a)+1;}", "cdecl", 0, "eax"),
}
CALLS = {
    "Obj::send": ("S 400106 4", "00401000", dict(cconv="thiscall", words=1, site="400106")),
    "notify": ("T 401000 0", "00401000", dict(cconv="cdecl", words=1, symbol="_cb")),
    "fp_call": ("T 401000 0 1", "00401000", dict(cconv="cdecl", words=0, symbol="_value_fn")),
    "two": ("T 401000 0", "00401000", dict(cconv="cdecl", words=1, symbol="_cb")),
    "imp": ("S 400104 4", "80000000", dict(cconv="stdcall", words=1, site="400104")),
}


def fixture(root, name, mutation=None):
    code, source, cc, purge, ret = BODIES[name]
    abi = dict(entry=name, cconv=cc, purge=purge, ret_kind=ret)
    img = bytearray(0x2000)
    data = bytes.fromhex(code)
    img[0x100:0x100 + len(data)] = data
    struct.pack_into("<II", img, 0x400, 0x80000000, 0x401000)
    write(root / "image.bin", bytes(img))
    write(root / "image.json", dict(platform="win32_x86", base=BASE, image_size=len(img), imports=[],
                                    sections=[dict(va=BASE, vsize=len(img), rawsize=len(img), flags=0x80000000)]))
    write(root / "catalog_inputs.json", dict(functions=[dict(addr=ADDR), dict(addr="00401000")]))
    mem = root / "state/xb_mem.bin"
    write(mem, bytes(0x14000))
    slice_ref._init(root, mem)
    lines = [f"F {ADDR}"]
    if name in CALLS:
        mock, target, spec = CALLS[name]
        lines.append(mock)
        abi["calls"] = {target: spec}
    for i in range(12):
        regs = [1, OBJ, i + 8, 0xbba1, 77, 0x1234, 0x3333]
        stack = [i, 0x40080000 + i] + [0] * 14
        v = machine.Vec(regs, 0x44, stack, [i + 11 + k for k in range(8)])
        v.pokes.update(enumerate(struct.pack("<I", 0x400404), OBJ))
        if name == "fp_call":
            v.rets[3] = (0x87654321 + i) & 0xffffffff
        if ret == "st(0)":
            v.fpu = [0x37f, []]
        lines.extend(v.lines(i))
    harness = root / "harness" / ADDR
    expected = slice_ref._run(lines)
    assert expected.count(" OK ") == 12, expected[:300]
    write(harness / "vectors.txt", "\n".join(lines))
    write(harness / "expected.txt", expected)
    write(harness / "oracle_summary.json", dict(dev_count=6, dev_valid=6, hidden_valid=6))
    candidate = root / ("fixture.c" if name == "sub" else "fixture.cpp")
    write(candidate, (mutation or source) + "\n")
    return candidate, abi


@native
@pytest.mark.parametrize("opt", ["O2", "Od", "O1"])
@pytest.mark.parametrize("name", BODIES)
def test_native(tmp_path, name, opt):
    candidate, abi = fixture(tmp_path, name)
    result = judge.judge(tmp_path, ADDR, candidate, abi, opt)
    assert result == dict(verdict="PASS", total=12, failures={})


MUTANTS = [
    ("add", "unsigned add(unsigned a,unsigned b){return a+b+1;}", "eax"),
    ("Obj::set", BODIES["Obj::set"][1].replace("y=a", "x=a"), "write"),
    ("notify", "unsigned notify(unsigned a){return a+12;}", "call count"),
    ("notify", BODIES["notify"][1].replace("cb(a)", "cb(a+1)"), "arguments"),
    ("add", "__declspec(naked) void add(){__asm xor ebx,ebx\n__asm ret\n}", "ebx"),
    ("sub", "unsigned __cdecl sub(unsigned a,unsigned b){return a-b;}", "esp"),
    ("wide", BODIES["wide"][1].replace(")b<<", ")(b+1)<<"), "edx"),
    ("fp", "double fp(double a){return a+1;}", "st(0)"),
    ("poke", "void poke(unsigned){*(volatile unsigned*)0x400500=0;}", "write"),
    ("poke", BODIES["poke"][1].replace("=a;", "=a;*(volatile unsigned*)0x400510=0;"), "write"),
]


@native
@pytest.mark.parametrize("name,source,reason", MUTANTS)
def test_mutant(tmp_path, name, source, reason):
    candidate, abi = fixture(tmp_path, name, source)
    result = judge.judge(tmp_path, ADDR, candidate, abi)
    assert result["verdict"] == "FAIL"
    assert any(reason in s for s in result["failures"].values()), result


def test_register_arguments_and_spills():
    entry = 0x2f03000
    initial = [1, 2, 3, 4, 5, 6, 7]
    regs = ["1", "2", "3", "4", f"{entry + 4:x}", "5", "6", "7"]
    call = ["00401000", *regs, "00400111", *(["00000000"] * 8)]
    ref = dict(ok=True, regs=regs, calls=[call], w={entry - 1: 0x44}, flags=0xff)
    got = dict(ref, regs=[regs[0], "0", "0", *regs[3:]], flags=0, calls=[list(call)], w={entry - 4: 9})
    got["calls"][0][9] = "20001000"
    diff = judge.caller_visible_x86("__cdecl", "eax")
    params = dict(entry=entry, purge=0, initial=initial, specs={0x401000: dict(cconv="fastcall", words=0)})
    assert diff(ref, got, **params) is None
    for index in (0, 2, 3):
        got["calls"][0][index] = "0"
        if index == 0:
            with pytest.raises(ValueError, match="missing callee"):
                diff(ref, got, **params)
        else:
            assert "arguments" in diff(ref, got, **params)
        got["calls"][0][index] = call[index]
    got["w"][entry + 4] = 1
    assert "write" in diff(ref, got, **params)


def test_no_incomplete_pass(tmp_path):
    source, abi = fixture(tmp_path, "add")
    h = tmp_path / "harness" / ADDR
    write(h / "oracle_summary.json", dict(dev_count=12, dev_valid=12, hidden_valid=0))
    with pytest.raises(ValueError, match="incomplete"):
        judge.judge(tmp_path, ADDR, source, abi)
    write(h / "oracle_summary.json", dict(mocked_x87=1))
    with pytest.raises(ValueError, match="mocked"):
        judge.judge(tmp_path, ADDR, source, abi)
