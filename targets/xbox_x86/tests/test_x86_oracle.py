"""Exercise the Xbox translator, judge lint, forward headers and linked slice runner together."""
import json
from pathlib import Path
import subprocess
import sys

import pytest

TARGET = Path(__file__).resolve().parents[1]
CORE = TARGET.parent/"x86_core"
sys.path[:0] = list(map(str, (TARGET/"translator", CORE, CORE/"tests", CORE/"tools", TARGET.parents[1])))
from xbx86 import workspace
from x86core import func
from xbref import machine, vectors
import xb_build
import xb_lint
from oracle_build import environment


def fixture(root):
    # NaN compare, conversion, XADD with an aliased address, and a word stack round trip.
    code = bytes.fromhex("0f2fc1 f30f5dc1 f30f2cc0 0fc136 6650 665b 9b c3")
    base = 0x10000
    sec = dict(va=base, vsize=len(code), rawsize=len(code), flags=4, name=".text")
    info = dict(base=base, image_size=len(code), sections=[sec], thunk=dict(addr=0x40000, ordinals=[1]))
    key = f"{base:08x}"
    (root/"image.bin").write_bytes(code)
    (root/"image.json").write_text(json.dumps(info))
    (root/"catalog_inputs.json").write_text(json.dumps(dict(functions=[dict(addr=key)])))
    ws = workspace.Workspace(root)
    result = func.translate(ws, base)
    assert result.c, result.blockers
    assert not xb_lint.lint(result.c, key, {"signature": f"void xb_fn_{key}(XbCpu *c)"})
    (root/"guest.c").write_text(result.c)
    (root/"table.c").write_text(xb_build.table_c([key]))
    mem = vectors.mem_image()
    (root/"mem.bin").write_bytes(mem)
    ref = machine.Machine.from_workspace(ws, mem)
    fn = machine.Fn(base, result.walk.insns, {}, {})
    jobs, expected = ["F "+key], ["F "+key]
    for i, value in enumerate((0x7fc12345, 0xff800001, 0x3fc00000, 1)):
        lanes = [value, 1, 2, 3, 0x40200000] + [0]*27
        v = machine.Vec([0, 0, 0, 0, 0, machine.SCR_BASE+32, 0], machine.STATUS, [0]*16, [0]*8, xmm=lanes)
        jobs.extend(v.lines(i))
        ref.run(fn, v)
        for line in ref.result(i):
            if line.startswith("V "):
                line = line.rsplit(" ", 2)[0]  # reference-only undefined mask and step count
            if not line.startswith("Q "):
                expected.append(line)
    (root/"jobs").write_text("\n".join(jobs)+"\n")
    return expected


@pytest.mark.skipif(sys.platform != "win32", reason="MSVC x64")
@pytest.mark.parametrize("version", ["14.38", "14.44", "clang"])
def test_xbox_oracle_runner(tmp_path, version):
    expected = fixture(tmp_path)
    env = environment("14.44" if version == "clang" else version, "x64")
    cc = Path(env["VCINSTALLDIR"])/"Tools/Llvm/x64/bin/clang-cl.exe" if version == "clang" else Path(env["VCTOOLSINSTALLDIR"])/"bin/Hostx64/x64/cl.exe"
    rt = TARGET/"runtime"
    sources = ["guest.c", "table.c", rt/"xb_runner.c", rt/"xb_trap.c", rt/"xb_seg.c", *sorted(rt.glob("xb_x87*.c"))]
    subprocess.run([cc, "/nologo", "/std:c11", "/W4", "/WX", "/O2", "/fp:strict", f"/I{rt}",
                    *sources, "/Ferunner.exe", "/link", "/WX"], cwd=tmp_path, env=env, check=True, timeout=90)
    subprocess.run([tmp_path/"runner.exe", "image.bin", "10000", "jobs", "mem.bin", "out",
                    f"{machine.SCR_BASE:x}"], cwd=tmp_path, check=True, timeout=10)
    assert (tmp_path/"out").read_text().splitlines() == expected
