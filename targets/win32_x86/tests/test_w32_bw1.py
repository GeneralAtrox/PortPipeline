"""Offline PE, ABI and optional private bundle checks. Never execute private guest code."""
import hashlib
import json
import os
from pathlib import Path
import re
import struct
import subprocess

import pytest
from test_mapping import module, OPT
from test_w32_port import HERE, Writer, build, compilers, image
from test_w32_bw2 import companion
from w32_bundle import package, prepare, RECORD, EXPORT, LONG_EXPORT

PACKS = ["ddraw", "audio", "input", "gdi", "net", "d3d_common", "d3d7"]
KEY = r"Software\Lionhead Studios Ltd\Black & White"


def test_va_delay_and_data(tmp_path):
    base = 0x400000
    raw = module()
    struct.pack_into("<I", raw, OPT+28, base)
    struct.pack_into("<I", raw, 513, base+0x1020)
    struct.pack_into("<I", raw, OPT+224+40+36, 0xc0000040)
    raw[0x4b0:0x4bb] = b"mfc42d.dll\0"
    struct.pack_into("<II", raw, 0x4c0, 0x80000100, 0x80000101)
    struct.pack_into("<II", raw, OPT+200, 0x2140, 64)
    struct.pack_into("<5I", raw, 0x540, 0, base+0x21c0, base+0x2180, base+0x2190, base+0x21a0)
    struct.pack_into("<II", raw, 0x5a0, 0x80000017, base+0x21b0)
    raw[0x5b2:0x5c1] = b"WSAEventSelect\0"
    raw[0x5c8:0x5d3] = b"ws2_32.dll\0"
    struct.pack_into("<I", raw, 0x544, base+0x21c8)
    exe, dll = tmp_path/"main.exe", tmp_path/"MFC42D.DLL"
    exe.write_bytes(raw)
    lib = module()
    struct.pack_into("<6I", lib, 0x430, 256, 2, 0, 0x2050, 0, 0)
    struct.pack_into("<II", lib, 0x450, 0x1000, 0x20f0)
    dll.write_bytes(lib)
    work, mods, imports = prepare([exe, dll], tmp_path/"ws", dll_bases=[0x10700000])
    assert [r["ordinal"] for r in mods[1]["exports"]] == [256, 257]
    assert imports[1]["data_va"] == struct.unpack_from("<I", work[0].buf, 0x20d4)[0] == 0x107020f0
    assert [r["name"] or r["ordinal"] for r in imports[2:4]] == [23, "WSAEventSelect"]
    assert all(r["delay"] and r["attrs"] == 0 and r["hmod"] == base+0x2180 for r in imports[2:4])
    with pytest.raises(ValueError, match="explicit DLL base"):
        prepare([exe, dll], tmp_path/"conflict", dll_bases=[base])


def audit(root):
    m = json.loads((root/"port.json").read_text())
    packs, _ = build.build_inputs(root)
    assert packs == m["packs"] == PACKS and m["hook_count"] == m["refused"] == 0
    mods = m["modules"]
    bases = [0x400000, 0x10000000, 0x10100000, 0x10300000, 0x10400000, 0x10500000, 0x10600000,
             0x10700000, 0x10800000, 0x18000000, 0x10900000, 0x10a00000]
    assert [mod["base"] for mod in mods] == bases
    counts = [27920, 625, 872, 596, 466, 445, 2035, 6762, 1373, 1513, 711, 203]
    roots = set(m["roots"])
    assert m["roots"]["00fc1285"] == "call+displacement-setter"
    assert m["emitted"] == len(roots)
    body, dispatch = [], []
    for filename in m["sources"]:
        text = (root/"src"/filename).read_text()
        assert len(text.splitlines()) <= 400
        body.extend(re.findall(r"void xb_fn_([0-9a-f]{8})\(XbCpu \*c\)", text))
        dispatch.extend(re.findall(r"\{0x[0-9a-f]+u, xb_fn_([0-9a-f]{8})\}", text))
    assert sorted(body) == sorted(dispatch) == sorted(roots)
    blob = (root/"workspace/image.bin").read_bytes()
    fmt = LONG_EXPORT if blob[4] == 2 else EXPORT
    pos, symbols, system, delays = 16, {}, [], {}
    for mod, minimum in zip(mods, counts, strict=True):
        base, size = mod["base"], mod["size"]
        assert sum(base <= int(k, 16) < base+size for k in roots) >= minimum
        offset = RECORD.unpack_from(blob, pos)[6]
        pos += RECORD.size
        for e in mod["exports"]:
            ordinal, rva, name = fmt.unpack_from(blob, pos)
            pos += fmt.size
            assert (ordinal, rva, name.rstrip(b"\0").decode()) == (e["ordinal"], e["rva"], e["name"])
            for key in (ordinal, e["name"]):
                if key:
                    symbols[mod["path"].lower(), key] = base+rva, e.get("data")
        data = blob[offset:offset+size]
        assert hashlib.sha256(data).hexdigest() == mod["mapped"]
        for i in range(mod["first"], mod["first"]+mod["count"]):
            slot = m["imports"][i]
            val = struct.unpack_from("<I", data, slot["slot"]-base)[0]
            assert val == slot.get("data_va", 0x80000000 | i)
            if slot["delay"]:
                assert not slot["attrs"] and base <= slot["hmod"] < base+size and base <= slot["thunk"] < base+size
                delays[base] = delays.get(base, 0)+1
    assert delays == {0x10600000: 29, 0x10700000: 109}
    ords, data_ords = set(), set()
    for slot in m["imports"]:
        dll, key = slot["dll"], slot["name"] or slot["ordinal"]
        if dll in {mod["path"].lower() for mod in mods}:
            addr, is_data = symbols[dll, key]
            if is_data:
                assert slot["data_va"] == addr
            else:
                assert f"{addr:08x}" in roots
            if dll == "mfc42d.dll":
                ords.add(key)
                if is_data:
                    data_ords.add(key)
        else:
            name = slot["name"] or f"#{key}"
            system.append(f'    if (!w_export(w_module("{dll}"),"{name}")) w_fail("{name}",{slot["slot"]}u);')
    assert len(ords) == 152 and data_ords == {3524, 3552}
    assert len(system) == 1893
    return system


def setter(ws, writer, monkeypatch):
    from test_inline_proofs import section
    from winx86 import mutable
    from winx86.workspace import Workspace
    from x86core import func
    monkeypatch.setattr(mutable, "PORT", True)
    w = Workspace.__new__(Workspace)
    w.base, w.buf, w.imports = ws.base, ws.buf, {}
    w.sections = [section(0x105000, 512, False)]
    va = 0x105020
    fields = [0x105084, 0x1050a4, 0x1050c4, 0x1050e4]
    code = bytes.fromhex("c3 558bec508b4508") + b"".join(struct.pack("<BI", 0xa3, p) for p in fields) + b"\x58\xc9\xc3"
    w.buf[0x501f:0x501f+len(code)] = code
    for p in fields:
        w.buf[p-w.base-5:p-w.base+6] = bytes.fromhex("c3 60 8dbc47 78563412 61 c3")
    w.functions, w.starts = {va: {"source": "call+displacement-setter"}}, [va]
    end, actual = mutable.prove(w.buf, w.base, w.sections[0], va)
    assert actual == fields
    result = func.translate(w, va)
    assert result.c
    writer.setters[va] = end-va
    writer.add(va, result.c, {p: w.buf[p-w.base:p-w.base+i.size] for p, i in result.walk.insns.items()})

    # A separate executable consumer copies the first data field into its
    # MOV displacement. No consumer entry is allowed on the SELFMOD page.
    w.sections.append(section(0x106000, 512))
    code = bytes.fromhex("a1 84501000 a3 4c601000 8b05 78563412 c3")
    w.buf[0x6040:0x6040+len(code)] = code
    va = 0x106040
    w.starts.append(va)
    w.functions[va] = {}
    result = func.translate(w, va)
    assert result.c
    writer.add(va, result.c, {p: w.buf[p-w.base:p-w.base+i.size] for p, i in result.walk.insns.items()})


def test_bw1_guest(tmp_path, compilers, monkeypatch):
    root = os.getenv("W32_BW1_BUNDLE")
    checks = audit(Path(root)) if root else []
    ws = image(tmp_path, [("ws2_32.dll", "#9")])
    ws.info["imports"][1].update(hmod=0x105010, delay=True, attrs=0)
    writer = Writer(tmp_path/"src")
    setter(ws, writer, monkeypatch)
    ws.info["exe_sha256"] = hashlib.sha256(ws.buf).hexdigest()
    media = tmp_path/"media"
    media.mkdir()
    (media/"sample.exe").write_bytes(ws.buf)
    (media/"logo.bmp").write_bytes(struct.pack("<2sIIIIiiHHIIiiII", b"BM", 62, 0, 54, 40, 2, 1, 1, 24, 0, 8, 0, 0, 0, 0) +
                                   bytes.fromhex("1122334455660000"))
    disc = tmp_path/"disc"
    disc.mkdir()
    (disc/"sample.bin").write_bytes(b"BIKi"+bytes(range(1, 65)))
    sha = ws.info["exe_sha256"]
    main = dict(id=0, path="sample.exe", base=ws.base, preferred=ws.base, size=len(ws.buf),
                entry=ws.info["entry"], first=0, count=2, exports=[], sha256=sha, mapped=sha)
    lib, dll = companion(media, ws.buf, 1, 0x10700000, "MFC42D.dll", [
        dict(ordinal=n, name="", rva=rva) for n, rva in [(256, 0x1000), (3524, 0x50f0), (3552, 0x50fc)]])
    exports = [(49, "_BinkSetSoundSystem@8"), (35, "_BinkOpenDirectSound@4"), (34, "_BinkOpen@8"),
               (18, "_BinkCopyToBuffer@28"), (16, "_BinkClose@4")]
    movie, bink = companion(media, ws.buf, 2, 0x10000000, "binkw32.dll", [
        dict(ordinal=n, name=name, rva=0x1000+16*i) for i, (n, name) in enumerate(exports)])
    bundle, _ = package([main, lib, movie], ws.info["imports"], [ws.buf, dll, bink])
    (tmp_path/"image.bin").write_bytes(bundle)
    writer.tables(ws, [0x101000, 0x101010, 0x101020, 0x105020, 0x106040, *range(0x10001000, 0x10001050, 16)],
                  Path("sample.exe"),
                  image_sha=hashlib.sha256(bundle).hexdigest())
    sources = build.runtime(PACKS) + [tmp_path/"src"/n for n in writer.hashes] + [HERE/"w32_bw1.c"]
    for i in range(7):
        path = tmp_path/f"bindings{i}.c"
        lines = ['#include "w32.h"', f"void bindings{i}(void)", "{", *checks[i*300:(i+1)*300], "}"]
        path.write_text("\n".join(lines))
        sources.append(path)
    sources.append(HERE/"w32_bw1_movie.c")
    reference = None
    for out, binary in compilers(tmp_path, PACKS, sources, force_matrix=True):
        inputs = (out/"link.rsp").read_text(encoding="utf-16")
        for pack in ("d3d9", "d3dx9", "avi"):
            assert all(p.stem+".obj" not in inputs for p in (build.RUNTIME/pack).glob("*.c"))
        size = [] if out.name == "14.44" else ["--game-size", "2560x1600x32"]
        run = subprocess.run([binary, "--headless", "--fixed-clock", "1", "--addons", "off", "--install-key", KEY, *size,
                              "--cdrom", disc, "--cdrom-label", "BNW", "--history-test", "66,61", "--trace",
                              "--image", tmp_path/"image.bin", "--media", media, "--save", out/"save"],
                             cwd=tmp_path, text=True, capture_output=True, timeout=30)
        assert run.returncode == 0 and "hook_count=0" in run.stderr and "BW1 passed" in run.stderr, run.stderr
        log = run.stderr
        # This movie has no live D3D7 device. Its PCM and guest image can be reused.
        assert "preview cancelled frame=66" in log and "checkpoint resume=60 target=61" in log
        assert "rewind committed frame=61" in log
        frames = re.findall(r"^frame=\d+ .*xrgb=(\w+) .*audio=(\w+)", log, re.M)
        assert len(frames) == 71 and frames[61:66] == frames[66:] and len(set(frames)) == 66
        assert frames[61][1] != frames[62][1] and re.search(r"nonzero_samples=[1-9]", log)
        reference = reference or frames
        assert reference == frames
        print(out.name, "BW1 F6", frames[59:66], re.findall(r"^IMA .*", log, re.M))
        assert (out/"save/Profiles/Player/1.sav").read_bytes() == b"test"
        assert (out/"save/Profiles/Player/test.riff").read_bytes() == b"data\x03\0\0\0abc\0"
        assert not (media/"Profiles").exists()
        run = subprocess.run([binary, "--headless", "--fixed-clock", "1", "--addons", "off", "--install-key", KEY,
                              "--game-size", "1024x768x32", "--cdrom", disc, "--cdrom-label", "BNW",
                              "--image", tmp_path/"image.bin", "--media", media, "--save", out/"sized"],
                             cwd=tmp_path, text=True, capture_output=True, timeout=30)
        assert run.returncode == 0 and "BW1 passed" in run.stderr, run.stderr
