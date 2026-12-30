"""Optional private four-module census. Never link or launch guest game code.
Nearest existing: test_w32_port tests a single-image Fallout generation.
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

from test_w32_port import TOOLS, build
from w32_bundle import EXPORT, RECORD


@pytest.mark.skipif(not os.getenv("W32_Q2TEST"), reason="private Q2 Test media unavailable")
def test_q2_codegen(tmp_path):
    media = Path(os.environ["W32_Q2TEST"])
    expected = [
        ("q2test.exe", 0x400000, 1080, 0),
        ("ref_soft.dll", 0x10000000, 462, 7007),
        ("ref_gl.dll", 0x11000000, 753, 8672),
        ("gamex86.dll", 0x12000000, 941, 11764),
    ]
    cmd = [sys.executable, TOOLS/"gen_win32_x86.py", media/"q2test.exe", "--out", tmp_path]
    for name, *_ in expected[1:]:
        cmd.extend(["--dll", media/name])
    subprocess.run([*cmd, "--packs", "ddraw,dsound"], check=True, timeout=300)
    m = json.loads((tmp_path/"port.json").read_text())
    assert (len(m["roots"]), m["emitted"], m["refused"], m["hook_count"]) == (3236, 3236, 0, 0)
    packs, _ = build.build_inputs(tmp_path)
    assert packs == m["packs"] == ["ddraw", "audio", "gdi", "net"]
    assert len(m["imports"]) == 331
    bundle = (tmp_path/"workspace/image.bin").read_bytes()
    assert struct.unpack_from("<4sII", bundle) == (b"W32B", 1, 4)
    pos = 16
    for module, (name, base, count, sites) in zip(m["modules"], expected, strict=True):
        assert (module["path"], module["base"], len(module["highlow"])) == (name, base, sites)
        assert sum(base <= int(key, 16) < base+module["size"] for key in m["roots"]) == count
        offset = RECORD.unpack_from(bundle, pos)[6]
        pos += RECORD.size + len(module["exports"])*EXPORT.size
        data = bundle[offset:offset+module["size"]]
        raw = (media/name).read_bytes()
        assert hashlib.sha256(raw).hexdigest() == module["sha256"]
        assert hashlib.sha256(data).hexdigest() == module["mapped"]
        assert data[:512] == raw[:512]
        for i in range(module["first"], module["first"]+module["count"]):
            assert struct.unpack_from("<I", data, m["imports"][i]["slot"]-base)[0] == 0x80000000 | i
        if name == "ref_soft.dll":
            fields = {0x10000000+x.start() for x in re.finditer(b"\x78\x56\x34\x12", data)
                      if 0x18000 <= x.start() < 0x1a000}
            assert len(fields) == 36

    wanted = ["w_seh_enter(c, &xb_seh_owner_"+addr for addr in ("0042f010", "00432400")]
    wanted += ["void xb_fn_"+addr+"(" for addr in ("1200c965", "1200c132", "1000b303", "1100b1e6", "10018fe4")]
    wanted += ["/* 100185c7 mov", "/* 100184f0 fild", "/* 10019072 mov", "w_bind_msvc("]
    selected, live, x87 = {}, set(), set()
    waits = set()
    bound = 0
    for name in m["sources"]:
        path = tmp_path/"src"/name
        text = path.read_text()
        assert len(text.splitlines()) <= 400
        for pattern in wanted:
            if pattern in text:
                selected.setdefault(pattern, path)
        bound += text.count("w_bind_msvc(")
        if "/* 00432430 mov" in text:
            assert "fault_pc=0x00432430u" in text
        for addr, mnemonic, code in re.findall(r"/\* (1001[89]...) (\w+) \*/ (.*?)(?=/\* |\n|$)", text):
            pc = int(addr, 16)
            if pc+2 in fields:
                assert f"w_diff(0x{addr}u,2u)" in code
                if "w_get32(w_mem)" in code:
                    assert f"w_direct(0x{pc+2:x}u,4u,0)" in code
                    assert f"w_mem=w_ptr(0x{pc+2:x}u,4u,0)" in code
                    assert f"w_live(0x{addr}u) ? w_get32(w_mem) : 0x12345678u" in code
                else:
                    assert f"w_live(0x{addr}u) ? rd32(0x{pc+2:x}u) : 0x12345678u" in code
                live.add(pc+2)
            if mnemonic.startswith("f"):
                assert f"w_diff(0x{addr}u," in code
                if mnemonic == "fnop":
                    assert "xb_fwait(c);" in code and f"w_diff(0x{addr}u,1u)" in code
                    waits.add(pc)
                else:
                    x87.add(pc)
    assert waits == {0x1001954e, 0x10019564, 0x10019591, 0x100195fe, 0x10019614,
                     0x10019641, 0x10019aa6, 0x10019aaa, 0x10019aee}
    assert live == fields and len(x87) == 324 and bound == 2
    assert selected.keys() == set(wanted)
    sample = sorted(set(selected.values())) + [tmp_path/"src"/n for n in ("entries_0.c", "imports_0.c", "import_names.c")]
    print(m["image_sha256"], len(sample), [p.name for p in sample])
    for version, clang in [("14.38", False), ("14.44", False), ("14.44", True)]:
        build.compile_units(tmp_path/("clang" if clang else version), sample, build.environment(version),
                            build.sdk(tmp_path), clang, packs=packs)
