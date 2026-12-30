"""Small synthetic Win32 guest. Optional private manifest checks only IAT metadata."""
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess

from test_w32_port import HERE, Writer, build, compilers, image

PACKS = ["ddraw", "audio", "input", "gdi", "net", "d3d_common", "d3d9", "d3dx9"]
INSTALL = r"Software\Microsoft\Microsoft Games\Fable\1.0"


def test_import_table(tmp_path):
    import w32_discover
    rows = [dict(slot=i*4, dll="sample.dll", name=f"fn{i}") for i in range(422)]
    w32_discover.catalog_inputs.write_import_names(tmp_path, rows)
    table = (tmp_path/"import_names.c").read_text()
    assert len(table.splitlines()) <= 400 and table.count("sample.dll.fn") == 422
    assert '0x694u, "sample.dll.fn421"' in table


def test_fable_packs():
    imports = [dict(dll=name+".dll") for name in ("d3dx9_25", "dinput8", "wsock32", "gdi32")]
    imports.append(dict(dll="winmm.dll", name="waveOutMessage"))
    assert build.select_packs(imports, "ddraw") == PACKS


def slot_checks(root):
    checks = []
    if file := os.getenv("W32_FABLE_BUNDLE"):
        m = json.loads(Path(file).read_text())
        assert m["packs"] == PACKS and m["refused"] == m["hook_count"] == 0
        assert [x["base"] for x in m["modules"]] == [0x400000, *range(0x10000000, 0x10500000, 0x100000)]
        assert sum(r["dll"] == "d3dx9_25.dll" for r in m["imports"]) == 11
        exports = {(x["path"].lower(), e["name"]): x["base"]+e["rva"]
                   for x in m["modules"] for e in x["exports"]}
        for row in m["imports"]:
            dll = row["dll"]
            name = row["name"] or f'#{row["ordinal"]}'
            if dll in ("msvcp71.dll", "msvcr71.dll"):
                addr = exports[dll, name]
                if "data_va" in row:
                    assert addr == row["data_va"] and name in ("_acmdln", "_adjust_fdiv")
                else:
                    assert f"{addr:08x}" in m["roots"]
            else:
                checks.append(f'    if (!w_export(w_module("{dll}"),"{name}")) w_fail("{name}",{row["slot"]}u);')
        assert len(checks) == 717
    sources = []
    for i in range(3):
        path = root/f"bindings{i}.c"
        lines = ['#include "w32.h"', f"void bindings{i}(void)", "{", *checks[i*250:(i+1)*250], "}"]
        path.write_text("\n".join(lines))
        sources.append(path)
    return sources


def test_fable_runtime(tmp_path, compilers):
    ws = image(tmp_path)
    writer = Writer(tmp_path/"src")
    writer.tables(ws, [0x101000, 0x101010, 0x101020], Path("sample.exe"))
    sources = build.runtime(PACKS) + [tmp_path/"src"/name for name in writer.hashes]
    sources += [HERE/"w32_fable.c", *slot_checks(tmp_path)]
    media = tmp_path/"media"
    media.mkdir()
    shutil.copy2(tmp_path/"image.bin", media/"sample.exe")
    # Only the header and file properties of a 25 ms ASF clock. No codecs or windows.
    header = bytearray(134)
    header[:16] = bytes.fromhex("3026b2758e66cf11a6d900aa0062ce6c")
    struct.pack_into("<QI", header, 16, len(header), 1)
    header[30:46] = bytes.fromhex("a1dcab8c47a9cf118ee400c00c205365")
    struct.pack_into("<Q", header, 46, 104)
    struct.pack_into("<QQQ", header, 94, 10250000, 0, 1000)
    (media/"clock.wmv").write_bytes(header)
    for out, binary in compilers(tmp_path, PACKS, sources):
        (out/"guest-args.txt").write_text("guest fixture\n")
        p = subprocess.run([binary, "--headless", "--fixed-clock", "1", "--addons", "off",
                            "--install-key", INSTALL, "--image", tmp_path/"image.bin",
                            "--media", media, "--save", out/"save"], cwd=tmp_path,
                           capture_output=True, text=True, timeout=30)
        # A successful headless guest without a display submission exits with status 4.
        assert p.returncode == 4 and "W32 exit=0 frames=0" in p.stderr, p.stderr + p.stdout
        assert "hook_count=0" in p.stderr and "nonzero_samples=2" in p.stderr
        assert (out/"save/Documents/My Games/Fable/Saves").is_dir()
