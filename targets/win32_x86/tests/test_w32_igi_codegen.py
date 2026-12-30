"""Private Project IGI discovery and strict C compilation. Never link the game.
Nearest existing: test_w32_q2_codegen.py checks a four-image workspace.
"""
import hashlib
import json
import os
from pathlib import Path
import re
import struct
import subprocess
import sys

import pytest

from test_w32_d3d7 import PACKS, SLOTS
from test_w32_port import TOOLS, build


@pytest.mark.skipif(not os.getenv("W32_IGI"), reason="private IGI demo unavailable")
def test_igi_codegen(tmp_path):
    exe = Path(os.environ["W32_IGI"])
    subprocess.run([sys.executable, TOOLS/"gen_win32_x86.py", exe, "--out", tmp_path],
                   check=True, timeout=300)
    m = json.loads((tmp_path/"port.json").read_text())
    assert m["sha256"] == "2b1673443e2635d97787344da5fab9d1ac6b717d34d18c5bab7f30749b1174c2"
    assert (len(m["roots"]), m["emitted"], m["refused"], m["hook_count"]) == (5604, 5604, 0, 0)
    packs, _ = build.build_inputs(tmp_path)
    assert packs == m["packs"] == PACKS
    assert [(r["dll"], r["name"] or "#%d" % r["ordinal"]) for r in m["imports"]] == [
        (dll.lower(), name) for dll, name in SLOTS]
    image = (tmp_path/"workspace/image.bin").read_bytes()
    assert "callback-field" in m["roots"]["0049dd4e"]
    targets = set(struct.unpack_from("<16I", image, 0x541cf0-0x400000))
    assert targets == {0x49c5a4, 0x49f354, 0x49f38d, 0x49f38f, 0x49f3b7, 0x49f3f6}
    assert all("xlat-tail" in m["roots"][f"{t:08x}"] for t in targets)

    wanted = ["w_seh_enter(c, &xb_seh_owner_"+a for a in ("0049bff5", "0049ccae", "004a3375", "004a3623")]
    wanted += [f"void xb_fn_{t:08x}(" for t in targets | {0x49dd4e, 0x49fc26, 0x48dd80, 0x490300, 0x490620}]
    wanted += ["/* 00492965 call", "/* 00492a1a call", "/* 00530958 call", "/* 00492ab1 call"]
    sites = {
        "0049c14c": "eax = 0x49dd4eu;", "0049c15b": "w_mem=w_ptr(0x541e80u,4u,1); } w_put32(w_mem, eax);",
        "0049e283": "rd32(0x541e80u);", "0049fe13": "xb_fnstenv(c, esp);",
        "0049fe22": "xb_fldenv(c, esp);", "0049f341": "rd32(ebx); XB_SAVE(c); w_msvc_transfer(c, t); w_invoke(c, t, 0x49f341u); return",
    }
    selected, entries, longest = {}, [], 0
    for name, digest in m["sources"].items():
        path = tmp_path/"src"/name
        data = path.read_bytes()
        assert hashlib.sha256(data).hexdigest() == digest
        longest = max(longest, len(data.splitlines()))
        text = data.decode()
        if name.startswith("entries_"):
            for va, fn in re.findall(r"\{0x([0-9a-f]+)u, xb_fn_([0-9a-f]+)\}", text):
                assert int(va, 16) == int(fn, 16)
                entries.append(fn)
        elif name.startswith(("slow_", "fast_")):
            for pattern in wanted:
                if pattern in text:
                    selected.setdefault(pattern, path)
            for pc, code in sites.items():
                if "/* "+pc+" " in text:
                    assert any("/* "+pc+" " in row and code in row for row in text.splitlines()), pc
                    if pc == "0049c15b":
                        row = next(line for line in text.splitlines() if "/* 0049c15b " in line)
                        assert "w_direct(0x541e80u,4u,1)" in row and "w_ptr(0x541e80u,4u,1)" in row
                        assert "w_thread->fault_pc=0x0049c15bu; XB_SAVE(c);" in row
                    selected[pc] = path
    assert longest <= 400 and entries == sorted(m["roots"])
    assert selected.keys() == set(wanted) | sites.keys()
    sample = sorted(set(selected.values())) + [tmp_path/"src"/n for n in ("entries_0.c", "imports_0.c", "import_names.c")]
    print("IGI", len(m["sources"]), longest, len(sample), [p.name for p in sample])
    for version, clang in [("14.38", False), ("14.44", False), ("14.44", True)]:
        build.compile_units(tmp_path/("clang" if clang else version), sample, build.environment(version),
                            build.sdk(tmp_path), clang, packs=packs)
