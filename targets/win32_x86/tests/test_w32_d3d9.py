"""Headless PE32 D3D9 contract."""
import json
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys

import pytest
from test_w32_port import HERE, Writer, build, compilers
from w32_shader_inventory import bw2_inventory, missing_inventory, shader_end, streams, sdv
from w32_discover import directories, data_exports
from winx86 import pe

pytestmark = pytest.mark.skipif(sys.platform != "win32", reason="Windows SDK required")
HALO = ["ddraw", "audio", "input", "gdi", "net", "d3d_common", "d3d9"]


FABLE = HALO[1:]+["d3dx9"]
BW2 = build.select_packs([dict(dll="ddraw.dll", name="DirectDrawCreateEx"), dict(dll="d3d9.dll")], FABLE)


def test_select():
    legacy = [([], 74), (["ddraw", "audio", "input"], 90), (["ddraw", "audio", "gdi", "net"], 97),
              (["ddraw", "audio", "input", "gdi", "avi", "d3d_common", "d3d7"], 111)]
    for packs, n in legacy + [(HALO, 117), (FABLE, 123), (BW2, 127), (BW2+["d3d7"], 134)]:
        units = [p for p in build.runtime(packs) if p.is_relative_to(build.RUNTIME)]
        assert len(units) == n and {p.parent.name for p in units} == {"core", *packs}
        assert build.RUNTIME/"core/w32_automation.c" in units
        assert (build.RUNTIME/"gdi/w32_gdi_wide.c" in units) == ("gdi" in packs)
        assert build.RUNTIME/"core/w32_paths.c" in units
        assert build.RUNTIME/"core/w32_crash.c" in units
        assert len({p.stem for p in units}) == len(units)
        assert ("dx7_block" in {p.stem for p in units}) == ("d3d7" in packs)
        assert (build.RUNTIME/"d3dx9/d3dx_text.c" in units) == ("d3dx9" in packs)
        assert build.RUNTIME/"core/w32_x87.c" in units
        assert ("dx9_blit" in {p.stem for p in units}) == ("d3d9" in packs)
    assert build.select_packs([], "d3d9") == ["d3d_common", "d3d9"]
    assert build.select_packs([dict(dll="D3DX9_25.DLL")]) == ["d3d_common", "d3d9", "d3dx9"]
    assert build.select_packs([dict(dll="DDRAW.dll", name="DirectDrawCreateEx")], "d3d9") == [
        "ddraw", "d3d_common", "d3d7", "d3d9"]
    assert build.select_packs([dict(dll="d3d9.dll", delay=True)], "input,net,gdi,audio,ddraw") == HALO


@pytest.mark.parametrize("attr", [0, 1])
def test_special_discovery(tmp_path, attr):
    from test_mapping import module, OPT
    from w32_bundle import prepare
    raw, base = module(), 0x10000000
    struct.pack_into("<I", raw, OPT+28, base)
    struct.pack_into("<I", raw, OPT+224+40+36, 0xc0000040)
    struct.pack_into("<II", raw, OPT+168, 0x2100, 24)
    struct.pack_into("<6I", raw, 0x500, base+0x2118, base+0x211c, base+0x2120, base+0x2128, 8, 0)
    struct.pack_into("<I", raw, 0x528, base+0x1000)
    struct.pack_into("<II", raw, OPT+200, 0x2140, 64)
    off = 0 if attr else base
    struct.pack_into("<5I", raw, 0x540, attr, off+0x20b0, off+0x2180, off+0x2190, off+0x21a0)
    struct.pack_into("<I", raw, 0x5a0, off+0x21b0)
    raw[0x5b2:0x5b6] = b"Run\0"
    struct.pack_into("<I", raw, 0x450, 0x21d0)
    src = tmp_path/"fixture.dll"
    src.write_bytes(raw)
    work, modules, rows = prepare([src], tmp_path/"ws")
    assert modules[0]["exports"][0]["data"]
    assert modules[0]["tls"]["callbacks"] == [base+4096]
    assert rows[1]["delay"] and rows[1]["attrs"] == attr and rows[1]["name"] == "Run"
    assert struct.unpack_from("<I", work[0].buf, 0x2190) == (0x80000001,)


def private_slots(root, include_helpers):
    """Inspect user-supplied images, never link or execute their code."""
    if not os.getenv("W32_HALO"):
        return []
    media = Path(os.environ["W32_HALO"])
    paths = [media/"halo.exe", *media.glob("*.dll"), media/"controls/Controls.dll"]
    groups = [("Halo", paths, 1246, 129)]
    if include_helpers:
        for env, n in [("W32_FABLE", 11), ("W32_BW2", 60)]:
            exe = Path(os.environ[env])
            raw = exe.read_bytes()
            x = pe.parse(raw)
            imported = pe.imports(pe.image(raw, x), x)
            assert build.select_packs(imported) == (FABLE if env == "W32_FABLE" else BW2)
            assert sum(r["dll"] == "d3dx9_25.dll" for r in imported) == n
            if env == "W32_FABLE":
                dlls = ["ConfigDetect", "Eula", "strings", "msvcp71", "msvcr71"]
                count, guest = 936, 219
            else:
                dlls = ["dbghelp", "PlugIns/ScriptLibraryR", "CreatureEditorLib", "DrvMgt", "binkw32"]
                count, guest = 1249, 23
            groups.append((env, [exe, *(exe.parent/(d+".dll") for d in dlls)], count, guest))
    checks = []
    for game, paths, count, guest in groups:
        exports, slots = {}, []
        for path in paths:
            raw = path.read_bytes()
            x = pe.parse(raw)
            img = pe.image(raw, x)
            directories(img, x)
            rows = pe.export_rows(img, x)+data_exports(img, x)
            exports[path.name.lower()] = {n for e in rows for n in e["names"]+[e["ordinal"]]}
            slots.extend(pe.imports(img, x))
        assert len(slots) == count
        if game == "Halo":
            assert sum(r["delay"] for r in slots) == 4
        start = len(checks)
        for r in slots:
            dll = r["dll"]
            if dll in exports:
                assert (r["name"] or r["ordinal"]) in exports[dll]
                continue
            name = r["name"] or "#%d" % r["ordinal"]
            checks.append(f'    if (!w_export(w_module({json.dumps(dll)}),{json.dumps(name)})) w_fail("{name}",{r["slot"]}u);')
        assert len(checks)-start == count-guest
        print(game, "private slots", count, "system", count-guest, "guest", guest)
    sources = []
    for i in range(0, len(checks), 350):
        source = root/f"slots{i}.c"
        next_call = f"    slots{i+350}();" if i+350 < len(checks) else ""
        lines = ['#include "w32.h"', f"void slots{i}(void)", "{", *checks[i:i+350], next_call, "}"]
        if next_call:
            lines.insert(1, f"void slots{i+350}(void);")
        source.write_text("\n".join(lines))
        sources.append(source)
    return sources


def fixture(root, attr, scan=True):
    from test_w32_core_apis import os_image
    ws = os_image(root, attr)
    writer = Writer(root/"src")
    writer.tables(ws, [0x101000, 0x101010, 0x101020, 0x101050], Path("sample.exe"))
    checks = private_slots(root, attr) if scan else []
    if not checks:
        check = root/"empty.c"
        check.write_text("void slots0(void) {}\n")
        checks = [check]
    return [root/"src"/name for name in writer.hashes] + [HERE/"w32_dx9.c", HERE/"w32_dx9_render.c", HERE/"w32_dx9_io.c", *checks]


def run(binary, root, i):
    media = root/"media"
    media.mkdir(exist_ok=True)
    shutil.copy2(root/"image.bin", media/"sample.exe")
    cmd = [binary, "--headless", "--warp", "--addons", "off", "--size", "640x480", "--image",
           root/"image.bin", "--media", media, "--save", root/f"save{i}"]
    if i:
        cmd.extend(["--history-test", "10,9" if i == 1 else "7,6"])
    env = os.environ.copy()
    # One empty directory per workload. 14.44 populates it first, even if
    # the developer has a pre-existing shader cache on this machine.
    cache = root/f"dxbc-{i}"
    if env.get("W32_DXBC_ALL_COLD") == "1":
        cache = binary.parent/f"dxbc-{i}"
    stamps = {f.name: f.stat().st_mtime_ns for f in cache.glob("*.dxbc")}
    cold = binary.parent.name == "14.44" or env.get("W32_DXBC_ALL_COLD") == "1"
    assert bool(stamps) != cold
    env["W32_DXBC_CACHE"] = str(cache)
    corpus = env.pop("W32_FABLE_SHADERS", None)
    if corpus and root.name == "2" and not i:
        env["W32_FABLE_SHADERS"] = corpus
    env.pop("W32_DX9_INVENTORY", None)
    base = root.name == "1" and not i and os.getenv("W32_BW2_SHADERS")
    missing = root.name == "1" and i == 1 and os.getenv("W32_BW2_MISSING_SHADERS")
    usm = root.name == "2" and i == 1 and os.getenv("W32_USM_SHADERS")
    inventory = root/"private.bin"
    try:
        if usm:
            shaders = [data for _, data in streams(Path(usm).read_bytes())]
            assert len(shaders) == 118 and len(set(shaders)) == 86
            assert sum(data[:4] == bytes.fromhex("0101feff") for data in shaders) == 63
            inventory.write_bytes(b"".join(struct.pack("<II", 0, len(data))+data for data in shaders))
            env["W32_DX9_INVENTORY"] = str(inventory)
        elif base or missing:
            (bw2_inventory if base else missing_inventory)(Path(base or missing), inventory)
            env["W32_DX9_INVENTORY"] = str(inventory)
        p = subprocess.run(cmd, cwd=root, capture_output=True, text=True, timeout=300, env=env)
    finally:
        if base or missing or usm:
            inventory.unlink(missing_ok=True)
    after = {f.name: f.stat().st_mtime_ns for f in cache.glob("*.dxbc")}
    assert after and stamps.items() <= after.items(), p.stderr
    print(binary.parent.name, "DXBC", len(stamps), "existing,", len(after)-len(stamps), "new")
    if usm:
        assert p.stderr.count("inventory shaders=118 effects=0 refused=0") == 3, p.stderr
        print(binary.parent.name, "USM 118/118 normal + PICK_PASS")
    if missing:
        # Original render, historical draw pick and committed boot replay.
        assert p.stderr.count("inventory shaders=49 effects=0 refused=0") == 3, p.stderr
        print(binary.parent.name, "MissingShaders 49/49 normal + PICK_PASS")
    if base:
        assert "unsupported SDK device method" not in p.stderr, p.stderr
        assert "inventory techniques=165 passes=172" in p.stderr, p.stderr
        assert "inventory shaders=380 effects=59 refused=0" in p.stderr, p.stderr + p.stdout
    if "W32_FABLE_SHADERS" in env:
        assert "private shaders 353/101/11" in p.stderr, p.stderr + p.stdout
    print(p.stderr)
    assert p.returncode == 0 and "hook_count=0" in p.stderr, p.stderr + p.stdout
    assert "pick=1,2,3" in p.stderr and "TLS detach" in p.stderr
    hashes = re.findall(r"frame=\d+ .*xrgb=([0-9a-f]+) nonblank=1", p.stderr)
    assert hashes[:3] == ["e2e5cd85"] * 3
    assert "shader picks=1,2,3" in p.stderr and "stage picks=1,2,3" in p.stderr
    assert "stretch picks=1,2" in p.stderr and re.search(r"nonzero_samples=[1-9]", p.stderr)
    io = re.findall(r"io phase=(\d) seq=(\d+) cursor=(\d+) pcm=([0-9a-f]+)", p.stderr)
    assert set(io) == {("0", "7", "40", "c7d88521"), ("1", "12", "54", "fee251e4")}
    if i:
        target = 9 if i == 1 else 6
        assert f"historical GPU pick frame={target}" in p.stderr and f"rewind committed frame={target}" in p.stderr
        assert len(hashes) == 10 and hashes[target-1] == hashes[target]
        del hashes[target]
    assert hashes[3:] == ["8efce405", "71f3f005", "7fdb2dc5", "688a3e53", "506d9dc5", "526d9dc5"]
    return hashes, sorted(set(io)), re.search(r"\npcm=([0-9a-f]+)", p.stderr)[1]


def resident(binary, root):
    cmd = [binary, "--headless", "--warp", "--addons", "off", "--size", "640x480",
           "--image", root/"image.bin", "--media", root/"media", "--save", root/"resident",
           "--resident-test", "1", "--history-test", "9,6"]
    p = subprocess.run(cmd, cwd=root, capture_output=True, text=True, timeout=90)
    print(p.stderr)
    assert p.returncode == 0 and "hook_count=0" in p.stderr, p.stderr
    assert "historical GPU pick frame=6" in p.stderr and "rewind committed frame=6" in p.stderr
    hashes = re.findall(r"frame=\d+ .*xrgb=([0-9a-f]+) nonblank=1", p.stderr)
    assert len(hashes) >= 7 and set(hashes[3:]) == {"64cec445"}
    assert f"rewind committed frame=6 xrgb={hashes[3]}" in p.stderr
    assert "resident declarations=7 readbacks=0" in p.stderr


def clamp(binary, root):
    for target in (6, 8):
        cmd = [binary, "--headless", "--warp", "--addons", "off", "--size", "640x480",
               "--image", root/"image.bin", "--media", root/"media", "--save", root/f"clamp{target}",
               "--clamp-test", "1", "--history-test", f"{target+1},{target}"]
        p = subprocess.run(cmd, cwd=root, capture_output=True, text=True, timeout=60)
        print(p.stderr)
        assert p.returncode == 0 and "hook_count=0" in p.stderr, p.stderr
        assert f"rewind committed frame={target}" in p.stderr and f"historical GPU pick frame={target}" in p.stderr
        hashes = re.findall(r"frame=\d+ .*xrgb=([0-9a-f]+) nonblank=1", p.stderr)
        # After frame 6 we redraw frame 7. After frame 8 the next frame
        # is the blank clear, excluded from the nonblank sequence.
        assert hashes[3:] == ["e3c0a72b"] * (5 if target == 6 else 4)
        assert f"rewind committed frame={target} xrgb=e3c0a72b" in p.stderr
        assert all(f"clamp pass={i} " in p.stderr for i in range(4))


def test_d3d9(tmp_path, compilers):
    reference = None
    for i, packs in enumerate([HALO, BW2, FABLE]):
        root = tmp_path/str(i)
        root.mkdir()
        sources = build.runtime(packs) + fixture(root, int(i != 0), i != 2)
        for out, binary in compilers(root, packs, sources, graphics=True):
            link = (out/"link.rsp").read_text(encoding="utf-16")
            linked = {Path(s.strip('"')) for s in link.splitlines() if s.endswith('.obj"')}
            for p in sources:
                assert out/"obj"/(p.stem+".obj") in linked
            for folder in build.RUNTIME.iterdir():
                if folder.name not in ("core", *packs):
                    assert {p.stem for p in folder.glob("*.c")}.isdisjoint(p.stem for p in linked)
            hashes = run(binary, root, 0)
            if i == 0:
                resident(binary, root)
                clamp(binary, root)
            if i == 1:
                cmd = [binary, "--headless", "--warp", "--addons", "off", "--size", "640x480",
                       "--image", root/"image.bin", "--media", root/"media", "--save", root/"save-ckpt",
                       "--trace", "--checkpoint-test", "1", "--history-test", "126,67"]
                p = subprocess.run(cmd, cwd=root, capture_output=True, text=True, timeout=90)
                assert p.returncode == 0 and "checkpoint resume=60 target=67" in p.stderr, p.stderr[-3000:]
                assert "rewind committed frame=67" in p.stderr and "hook_count=0" in p.stderr
            reference = reference or hashes
            assert run(binary, root, 1) == hashes == reference
            assert run(binary, root, 2) == reference


def test_shader_inventory():
    # Unaligned stream with a fake END in a comment and a DEF literal.
    code = struct.pack("<14I", 0xffff0103, 0x0002fffe, 65535, 0,
                       81, 0xa00f0000, 65535, 0, 0, 0, 1, 0x800f0000, 0xa0e40000, 65535)
    assert list(streams(b"x"+code)) == [(1, code)]
    assert not list(streams(code[:-1]))
    assert not list(streams(struct.pack("<3I", 0xffff0101, 0, 65535)))
    for v in (0x200, 0x300):
        ps = struct.pack("<5I", 0xffff0000+v, 0x02000001, 0x800f0800, 0x80e40000, 65535)
        assert shader_end(ps, 0) == len(ps)
        assert not list(streams(ps[:7]+b"\x04"+ps[8:]))
    header = bytearray(372)
    header[:4] = b"test"
    fx = b"\x01\x09\xff\xfe"+code
    struct.pack_into("<II4xI4xI", header, 344, len(fx), 3, 375, 372)
    assert sdv(header+b"VS\0"+fx) == (b"VS", fx)
    with pytest.raises(ValueError):
        sdv(header+b"VS\0"+fx[:-1])
