"""Judge trusted NonMatching Win32 C/C++ against one prepared xbref harness.

Usage: w32_cpp_judge.py WS ADDR candidate.cpp abi.json [--opt Od]
Requires x86 MSVC, Python capstone and the workspace's state/xb_mem.bin.
The candidate is linked and executed locally. This is not a security sandbox.

Example ABI (hex strings for addresses, decimal counts, purge excludes the
return address, words counts only the stack arguments at an outgoing call):
  {"entry":"Widget::update","cconv":"thiscall","purge":4,"ret_kind":"eax",
   "calls":{"00401100":{"cconv":"cdecl","words":1,"symbol":"_notify"},
            "80000000":{"site":"00401048","cconv":"stdcall","words":2}}}
Use an unambiguous function or single-inheritance method. Return kinds are
void, eax, edx:eax and st(0). Supply one contract per observed target. Omit
symbol for guest pointers. For linked externals symbol is the decorated x86
COFF name. For indirect calls site selects the S record. Fastcall assumes
two register arguments unless registers is given. No unwind or TLS emulation.

Nearest existing: xb_check runs translated XbCpu C only. This separate
diagnostic never changes the kit verdict, raw judge or workspace.
"""
import argparse
from functools import lru_cache
import json
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
CORE = HERE.parents[1] / "x86_core"
sys.path[:0] = [str(HERE), str(CORE), str(CORE / "tools")]
import slice_compare
from xbref import place
from w32_abi_compare import caller_visible_x86, records, signature


@lru_cache
def environment():
    if os.getenv("VSCMD_ARG_TGT_ARCH") == "x86" and shutil.which("cl"):
        return os.environ.copy()
    vswhere = Path(os.environ["ProgramFiles(x86)"]) / "Microsoft Visual Studio/Installer/vswhere.exe"
    vs = subprocess.check_output([vswhere, "-latest", "-products", "*", "-requires",
                                  "Microsoft.VisualStudio.Component.VC.Tools.x86.x64", "-property",
                                  "installationPath"], text=True).strip()
    bat = Path(vs) / "VC/Auxiliary/Build/vcvarsall.bat"
    if not bat.is_file():
        raise RuntimeError("x86 MSVC developer environment unavailable")
    env = os.environ.copy()
    env["PATH"] = str(vswhere.parent) + os.pathsep + env["PATH"]
    result = subprocess.check_output(f'cmd /d /c call "{bat}" x86 >nul && set', env=env, text=True)
    return dict(line.split("=", 1) for line in result.splitlines() if "=" in line and not line.startswith("="))


def build(source, abi, directory, opt, base, size):
    """Expose a pointer to the exact entry, with no signature-changing C++ wrapper."""
    entry = abi["entry"]
    if not re.fullmatch(r"\w+(?:::\w+)*", entry) or opt not in {"O2", "Od", "O1", "Ox"}:
        raise ValueError("invalid entry or optimisation")
    cpp = source.suffix.lower() != ".c"
    unit = directory / ("unit.cpp" if cpp else "unit.c")
    decl = 'extern "C" ' if cpp else ""
    body = (f"auto p = &{entry}; static_assert(sizeof(p) == 4, \"unsupported member pointer\");"
            " unsigned a; memcpy(&a, &p, 4); return a;" if cpp else f"return (unsigned)&{entry};")
    unit.write_text(f'#include <string.h>\n#include "{source.resolve().as_posix()}"\n'
                    f'{decl}unsigned __cdecl w32_entry(void) {{ {body} }}\n', encoding="utf-8")
    aliases = []
    for addr, spec in abi.get("calls", {}).items():
        if "symbol" in spec:
            symbol = spec["symbol"]
            if not re.fullmatch(r"[\w?$@]+", symbol):
                raise ValueError("invalid COFF symbol")
            name = f"mock_{int(addr, 16):08x}"
            aliases += [f'#pragma comment(linker, "/alternatename:{symbol}=_{name}")',
                        f'__declspec(naked) void {name}(void) {{ __asm mov eax, 0{int(addr, 16):x}h',
                        '    __asm jmp eax }']
    runner = directory / "runner.c"
    runner.write_text(f'#include "{(HERE / "w32_cpp_thunk.c").as_posix()}"\n' + "\n".join(aliases) + "\n")
    env = environment()
    path = next(v for k, v in env.items() if k.upper() == "PATH")
    common = [shutil.which("cl", path=path), "/nologo", "/W4", "/WX", "/arch:SSE", "/fp:strict", "/utf-8"]
    # WOW64 can occupy the low image before main, even before imports.
    # Reserve the image in the bootstrap EXE's BSS. The actual runner and
    # candidate link together at 0x20000000. No game bytes are executable.
    (directory / "reserve.c").write_text(
        f"static unsigned char guest[{size + 65536}];\n"
        "__declspec(dllimport) int run_job(int, char **, unsigned char *);\n"
        "int main(int n, char **v) {return run_job(n, v, guest);}\n")
    fixed = ["/link", "/MACHINE:X86", "/FIXED", "/DYNAMICBASE:NO", "/NXCOMPAT", "/INCREMENTAL:NO"]
    cmds = [common + ["/MT", "/" + opt, "/c", unit.name],
            common + ["/MT", "/O2", "/LD", runner.name, "unit.obj"] + fixed + ["/BASE:0x20000000"],
            common + ["/O2", "/MD", "reserve.c", "runner.lib", "/Fejudge.exe"] +
            fixed + [f"/BASE:{base - 65536:#x}"]]
    for cmd in cmds:
        p = subprocess.run(cmd, cwd=directory, env=env, capture_output=True, text=True, timeout=60)
        if p.returncode:
            raise RuntimeError(p.stdout + p.stderr)
    return directory / "judge.exe"


def job(path, addr):
    tables, vectors = {}, {}
    pokes, lanes, fp = [], [0] * 32, [0x37f]
    lines = path.read_text("ascii").splitlines()
    if lines[0].split() != ["F", addr]:
        raise ValueError("wrong function in vectors")
    for line in lines[1:]:
        kind, *t = line.split()
        if kind in ("T", "S"):
            tables[kind, int(t[0], 16)] = int(t[1], 16), int(t[2]) if len(t) > 2 else 0
        elif kind == "P":
            pokes.append((int(t[0], 16), bytes.fromhex(t[1])))
        elif kind == "X":
            lanes = [int(s, 16) for s in t]
        elif kind == "Y":
            fp = [int(s, 16) for s in t]
        elif kind == "V":
            v = [int(s, 16) for s in t]
            if v[0] in vectors or len(fp) % 2 != 1 or len(fp) > 17:
                raise ValueError("invalid vector")
            data = bytearray(struct.pack("<33I32I2I", *v, *lanes, fp[0], len(fp) // 2))
            for se, sig in zip(fp[1::2], fp[2::2]):
                data.extend(struct.pack("<QH", sig, se))
            data.extend(struct.pack("<I", len(pokes)))
            for a, buf in pokes:
                data.extend(struct.pack("<II", a, len(buf)) + buf)
            vectors[v[0]] = v[1:8], data
            pokes, lanes, fp = [], [0] * 32, [0x37f]
        elif kind != "I":
            raise ValueError("unexpected vector record")
    return tables, vectors


def contracts(abi, tables):
    specs, packed = {}, bytearray()
    for key, spec in abi.get("calls", {}).items():
        target = int(key, 16)
        source = ("S", int(spec["site"], 16)) if "site" in spec else ("T", target)
        purge, delta = tables[source]
        if signature(spec)[2] != purge or delta not in (-1, 0, 1) or target in specs:
            raise ValueError(f"unsupported or conflicting mock ABI for {key}")
        specs[target] = dict(spec, delta=delta)
        packed.extend(struct.pack("<IIi", target, purge, delta))
    return specs, struct.pack("<I", len(specs)) + packed


def judge(root, addr, source, abi, opt="O2", timeout=30):
    addr = f"{int(addr, 16):08x}"
    harness = root / "harness" / addr
    info = json.loads((root / "image.json").read_bytes())
    base, size = info["base"], info["image_size"]
    scratch = place.scratch(base, size)
    stack = scratch + place.STACK_AT
    image, mem = root / "image.bin", root / "state/xb_mem.bin"
    if base < 0x20000 or base & 0xffff or size <= 0 or info.get("platform") != "win32_x86":
        raise ValueError("expected Win32 image with a 64 KiB aligned base")
    if image.stat().st_size != size or mem.stat().st_size != 0x14000:
        raise ValueError("image or scratch size mismatch")
    summary = json.loads((harness / "oracle_summary.json").read_bytes())
    if summary.get("mocked_x87") or summary.get("refdis"):
        raise ValueError("unsupported mocked x87 or reference disagreement")
    tables, vectors = job(harness / "vectors.txt", addr)
    specs, stubs = contracts(abi, tables)
    ref = slice_compare.parse(harness / "expected.txt")[addr]["v"]
    ids = [i for i in ref if ref[i]["ok"]]
    dev = sum(i < summary["dev_count"] for i in ids)
    if (dev == 0 or dev == len(ids) or set(vectors) != set(ref) or dev != summary["dev_valid"]
            or len(ids) - dev != summary["hidden_valid"]):
        raise ValueError("incomplete or inconsistent reference vectors")
    for i in ids:
        for call in ref[i]["calls"]:
            if int(call[0], 16) not in specs:
                raise ValueError(f"missing ABI for {call[0]}")
    diff = caller_visible_x86(abi["cconv"], abi["ret_kind"])
    big = scratch + getattr(place, "BIG_AT", 0x1000000)
    header = struct.pack("<8I", base, size, scratch, 0x10000, stack, 0x4000, big,
                         getattr(place, "BIG_SIZE", 0x800000))
    payload = header + stubs + struct.pack("<I", len(ids)) + b"".join(vectors[i][1] for i in ids)
    with tempfile.TemporaryDirectory(prefix="w32-judge-") as folder:
        exe = build(source, abi, Path(folder), opt, base, size)
        run = subprocess.run([exe, image.resolve(), mem.resolve()], input=payload, cwd=folder,
                             capture_output=True, timeout=timeout)
        if run.returncode:
            raise RuntimeError(f"runner exit {run.returncode:#x} {run.stderr.decode(errors='replace')}")
    results = list(records(run.stdout.decode("ascii")))
    if [i for i, _ in results] != ids:
        raise ValueError("missing or reordered native results")
    failures = {}
    for i, got in results:
        error = diff(ref[i], got, entry=stack + 0x3000, purge=abi["purge"], initial=vectors[i][0], specs=specs)
        if error:
            failures[i] = error
    return dict(verdict="FAIL" if failures else "PASS", total=len(ids), failures=failures)


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("workspace", type=Path)
    ap.add_argument("address")
    ap.add_argument("candidate", type=Path)
    ap.add_argument("abi", type=Path)
    ap.add_argument("--opt", choices=["O2", "Od", "O1", "Ox"], default="O2")
    args = ap.parse_args()
    result = judge(args.workspace, args.address, args.candidate, json.loads(args.abi.read_bytes()), args.opt)
    print(json.dumps(result, indent=2))
    sys.exit(int(result["verdict"] != "PASS"))
