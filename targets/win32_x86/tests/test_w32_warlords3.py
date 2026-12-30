"""Indexed guest fixture and optional four-image audit. Never link private code.
Nearest existing: test_w32_fable.py checks a different guest closure and D3D9.
"""
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import wave

from test_w32_port import HERE, Writer, build, compilers, image
from w32_bundle import RECORD, EXPORT

PACKS = ["ddraw", "audio", "gdi", "net"]


def test_warlords_selection():
    for dll, pack in (("wr3fix", "gdi"), ("cdaud.dll", "audio"), ("DPLAYX.dll", "net")):
        assert build.select_packs([dict(dll=dll)]) == [pack]
    for name in ("mmioRead", "mciSendStringA", "auxGetNumDevs"):
        assert build.select_packs([dict(dll="WINMM.DLL", name=name)]) == ["audio"]
    assert build.select_packs([], "ddraw,wr3fix,cdaud,dplayx") == PACKS


def audit(root):
    manifest = json.loads((root/"port.json").read_text())
    packs, _ = build.build_inputs(root)
    assert packs == manifest["packs"] == PACKS
    assert manifest["hook_count"] == manifest["refused"] == 0
    modules = manifest["modules"]
    assert [m["base"] for m in modules] == [0x400000, 0x10000000, 0x10200000, 0x10300000]
    assert [m["path"].lower() for m in modules] == ["darklord.exe", "mfc40.dll", "msvcrt40.dll", "smackw32.dll"]
    roots = set(manifest["roots"])
    assert len(roots) == manifest["emitted"] >= 16158
    definitions, dispatch = [], []
    for name in manifest["sources"]:
        data = (root/"src"/name).read_text()
        assert len(data.splitlines()) <= 400
        if name.startswith(("guest_", "fast_", "slow_")):
            definitions.extend(re.findall(r"void xb_fn_([0-9a-f]{8})\(XbCpu \*c\)", data))
        if name.startswith("entries_"):
            dispatch.extend(re.findall(r"\{0x[0-9a-f]+u, xb_fn_([0-9a-f]{8})\}", data))
    assert sorted(roots) == sorted(definitions) == sorted(dispatch)
    exports, system, data, ordinals, smack = {}, [], set(), set(), set()
    bundle = (root/"workspace/image.bin").read_bytes()
    assert bundle[:8] == b"W32B\x01\0\0\0"
    pos = 16
    for m, minimum in zip(modules, (4130, 9642, 1870, 516), strict=True):
        dll = m["path"].lower()
        base = m["base"]
        assert sum(base <= int(k, 16) < base+m["size"] for k in roots) >= minimum
        for e in m["exports"]:
            for key in (e["ordinal"], e["name"]):
                if key:
                    exports[dll, key] = base+e["rva"], bool(e.get("data"))
        offset = RECORD.unpack_from(bundle, pos)[6]
        pos += RECORD.size + len(m["exports"])*EXPORT.size
        payload = bundle[offset:offset+m["size"]]
        assert hashlib.sha256(payload).hexdigest() == m["mapped"]
        for i in range(m["first"], m["first"]+m["count"]):
            row = manifest["imports"][i]
            expected = row.get("data_va", 0x80000000 | i)
            assert struct.unpack_from("<I", payload, row["slot"]-base)[0] == expected
    for row in manifest["imports"]:
        dll, key = row["dll"], row["name"] or row["ordinal"]
        if dll in ("mfc40.dll", "msvcrt40.dll", "smackw32.dll"):
            address, is_data = exports[dll, key]
            if is_data:
                assert address == row["data_va"]
                data.add(key)
            else:
                assert f"{address:08x}" in roots and "data_va" not in row
            if dll == "mfc40.dll":
                ordinals.add(key)
            if dll == "smackw32.dll":
                smack.add(key)
        else:
            name = row["name"] or f'#{key}'
            system.append(f'    if (!w_export(w_module("{dll}"),"{name}")) w_fail("{name}",{row["slot"]}u);')
    assert len(ordinals) == 181 and smack == {28, 14, 38, 21, 18, 19, 23, 32}
    assert data == {1583, 1599, 1700, 3727, 3731, 3760, 3761, "_adjust_fdiv"}
    aliases = {"wr3fix": "gdi32.dll", "cdaud.dll": "winmm.dll"}
    symbols = {(aliases.get(i["dll"], i["dll"]), i["name"] or i["ordinal"]) for i in manifest["imports"]
               if i["dll"] not in ("mfc40.dll", "msvcrt40.dll", "smackw32.dll")}
    assert len(system) == 790 and len(symbols) == 571
    return system


def test_warlords_guest(tmp_path, compilers):
    private = os.getenv("W32_WARLORDS_BUNDLE")
    checks = audit(Path(private)) if private else []
    ws = image(tmp_path)
    # Read-only 8-bit RT_BITMAP. The palette uses logical indices 1, 0.
    data = ws.buf
    struct.pack_into("<I", data, 376+2*40+36, 0x40000040)
    struct.pack_into("<I", data, 152+92, 16)
    struct.pack_into("<II", data, 152+112, 0x5140, 192)
    for i,key in enumerate((2, 7, 0x409)):
        link = (i+1)*24 | (0x80000000 if i < 2 else 0)
        struct.pack_into("<HII", data, 0x5140+24*i+14, 1, key, link)
    struct.pack_into("<II", data, 0x5140+72, 0x51a0, 48)
    struct.pack_into("<IIIHH", data, 0x51a0, 40, 1, 1, 1, 8)
    struct.pack_into("<I4xHH", data, 0x51a0+32, 2, 1, 0)
    ws.info["exe_sha256"] = hashlib.sha256(data).hexdigest()
    (tmp_path/"image.bin").write_bytes(data)
    (tmp_path/"clicks.txt").write_text("20 15 15 1\n21 15 15 0\n22 45 15 1\n23 45 15 0\n")
    writer = Writer(tmp_path/"src")
    writer.tables(ws, [0x101000, 0x101010], Path("sample.exe"))
    sources = build.runtime(PACKS) + [tmp_path/"src"/name for name in writer.hashes] + [HERE/"w32_warlords3.c"]
    for i in range(3):
        path = tmp_path/f"bindings{i}.c"
        lines = ['#include "w32.h"', f"void bindings{i}(void)", "{", *checks[i*300:(i+1)*300], "}"]
        path.write_text("\n".join(lines))
        sources.append(path)
    media = tmp_path/"media"
    (media/"MUSIC").mkdir(parents=True)
    shutil.copy2(tmp_path/"image.bin", media/"sample.exe")
    with wave.open(str(media/"connect.wav"), "wb") as f:
        f.setparams((1, 2, 8000, 0, "NONE", ""))
        f.writeframes(b"\x00\x40"*800)
    codec = os.getenv("W32_SNDFILE")
    if codec:
        # Encode the same synthetic constant signal with the local Ogg codec.
        import ctypes as ct
        lib = ct.CDLL(codec)
        info = (ct.c_int * 8)(0, 0, 8000, 1, 0x200060)
        lib.sf_open.restype = ct.c_void_p
        h = ct.c_void_p(lib.sf_open(os.fsencode(media/"MUSIC/02.ogg"), 0x20, info))
        assert h.value and lib.sf_writef_short(h, (ct.c_short*800)(*([16000]*800)), ct.c_int64(800)) == 800
        assert lib.sf_close(h) == 0
    for out, binary in compilers(tmp_path, PACKS, sources):
        if codec:
            shutil.copy2(codec, out/"libsndfile_x64.dll")
        inputs = (out/"link.rsp").read_text(encoding="utf-16")
        assert all(p.stem+".obj" in inputs for p in build.runtime(PACKS))
        for pack in ("d3d_common", "d3d7", "d3d9", "d3dx9", "input", "avi"):
            assert all(p.stem+".obj" not in inputs for p in (build.RUNTIME/pack).glob("*.c"))
        cmd = [binary, "--headless", "--pointer-script", "clicks.txt", "--fixed-clock", "1", "--addons", "off",
               "--image", tmp_path/"image.bin", "--media", media]
        proc = subprocess.run([*cmd, "--save", out/"save"],
                              cwd=tmp_path, capture_output=True, text=True, timeout=30)
        assert proc.returncode == 0 and "hook_count=0" in proc.stderr, proc.stderr
        assert "indexed guest passed" in proc.stderr
        if codec:
            assert "OGG and WAV passed" in proc.stderr
        replay = subprocess.run([*cmd, "--save", out/"rewind", "--history-test", "4,3"],
                                cwd=tmp_path, capture_output=True, text=True, timeout=30)
        assert replay.returncode == 0 and "rewind committed frame=3" in replay.stderr, replay.stderr
        assert "preview cancelled frame=4" in replay.stderr and "indexed guest passed" in replay.stderr
