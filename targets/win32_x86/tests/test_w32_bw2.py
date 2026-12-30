"""Synthetic DLL attach, static TLS and guest-only diagnostics. No game runs."""
import hashlib
import json
import os
from pathlib import Path
import re
import struct
import subprocess

from test_w32_port import HERE, Writer, build, compilers, image
from w32_bundle import package
from w32_tables import units

PACKS = ["ddraw", "audio", "input", "gdi", "net", "d3d_common", "d3d9", "d3dx9"]
KEY = r"Software\Electronic Arts\Black and White 2"
# M60 D3DX9_25.dll IAT, independent of the pack's X-macro registry.
D3DX = ["D3DX"+s for s in """
LoadSurfaceFromFileInMemory CreateTextureFromFileInMemory CreateBuffer SaveTextureToFileInMemory
FillCubeTexture FillTexture CompileShader AssembleShader MatrixPerspectiveFovLH SaveTextureToFileA
CompileShaderFromFileA Vec4Normalize MatrixOrthoOffCenterLH MatrixScaling Vec4Transform QuaternionInverse
QuaternionMultiply QuaternionNormalize GetVertexShaderProfile QuaternionRotationYawPitchRoll
GetPixelShaderProfile CreateEffectPool QuaternionSlerp MatrixTranslation Vec2Normalize MatrixRotationZ
MatrixRotationY MatrixLookAtLH LoadSurfaceFromMemory Vec3Project Vec3Unproject SaveSurfaceToFileA
MatrixTranspose MatrixMultiply CreateTexture CreateCubeTexture CreateTextureFromFileInMemoryEx
CreateCubeTextureFromFileInMemoryEx CreateVolumeTextureFromFileInMemoryEx GetImageInfoFromFileInMemory
CreateFontA CreateSprite Vec3Normalize CreateEffect CreateFragmentLinker GetShaderVersion MatrixOrthoLH
MatrixRotationX LoadSurfaceFromSurface FilterTexture MatrixDeterminant MatrixInverse Vec3TransformCoord
Vec3Transform Float16To32Array CreateTextureFromFileA QuaternionRotationMatrix CreateSphere
MatrixAffineTransformation MatrixRotationQuaternion
""".split()]


def test_large_initializer():
    # Long unrolled PE initializers used to overflow the owner dispatcher.
    source = "\n".join(['#include "xb_rt.h"', "void xb_fn_00401000(XbCpu *c)", "{", "    XB_ENTER(c);",
                        *(["    eax++;"]*32640), "    esp += 4u; goto xb_out;", "xb_out:", "    XB_SAVE(c);", "}"])
    chunks = list(units(0x401000, source))
    assert max(map(len, chunks)) <= 400
    text = "\n".join(line for chunk in chunks for line in chunk)
    assert text.count("eax++;") == 32640
    assert len(re.findall(r"pc = xb_fn_00401000_p\d+\(c, pc\)", text)) == 205
    assert len(re.findall(r"pc = xb_fn_00401000_group\d+\(c, pc\)", text)) == 2


def test_packs_and_tls():
    from test_mapping import module, OPT
    from winx86 import pe
    raw = module()
    base = struct.unpack_from("<I", raw, OPT+28)[0]
    struct.pack_into("<II", raw, OPT+168, 0x2100, 24)
    struct.pack_into("<6I", raw, 0x500, base+0x2200, base+0x2208, base+0x2120, base+0x2128, 0, 0)
    struct.pack_into("<I", raw, 0x528, 0)
    struct.pack_into("<I", raw, OPT+224+40+8, 0x209)
    struct.pack_into("<I", raw, OPT+224+40+16, 0x202)
    raw[0x600:0x609] = b"abgarbage"
    x = pe.parse(raw)
    mapped = pe.image(raw, x)
    assert mapped[0x2200:0x2209] == b"ab"+bytes(7)
    assert pe.tls(mapped, x) == dict(start=base+0x2200, end=base+0x2208, index=base+0x2120, zero=0, callbacks=[])
    rows = [dict(dll=d+".dll") for d in ["d3d9", "d3dx9_25", "dinput8", "netapi32", "gdi32"]]
    rows.extend([dict(dll="ddraw.dll", name="DirectDrawCreateEx"), dict(dll="winmm.dll", name="mmioOpenA")])
    assert build.select_packs(rows) == PACKS
    assert build.select_packs(reversed(rows), "d3d7") == PACKS[:-2]+["d3d7", *PACKS[-2:]]


def audit(root):
    m = json.loads((root/"port.json").read_text())
    assert m["packs"] == build.build_inputs(root)[0] == PACKS
    assert m["emitted"] == len(m["roots"]) >= 53573 and m["hook_count"] == m["refused"] == 0
    mods = m["modules"]
    assert [i["base"] for i in mods] == [0x400000, 0x2800000, 0x10000000, 0x10100000, 0x10200000, 0x18000000]
    assert [i["dependencies"] for i in mods] == [[1, 5], [], [1], [], [], []]
    assert m["tls"]["fields"] == [0x241f000, 0x241f008, 0x23fe73c, 0xd70358, 0, 0]
    assert not m["tls"]["callbacks"] and all(not i["tls"] for i in mods[1:])
    tls = next(s for s in mods[0]["sections"] if s["name"] == ".tls")
    assert (tls["rawsize"], tls["vsize"]) == (2, 9)
    assert [i["name"] for i in m["imports"] if i["dll"] == "d3dx9_25.dll"] == D3DX
    exports = {i["path"].lower(): {e["name"]: i["base"]+e["rva"] for e in i["exports"]} for i in mods}
    guest, system = [], set()
    for slot in m["imports"]:
        dll, name = slot["dll"], slot["name"] or "#%d" % slot["ordinal"]
        if dll in exports:
            assert f"{exports[dll][name]:08x}" in m["roots"]
            guest.append((dll, name))
        else:
            system.add((dll, name))
    assert len(guest) == 23 and len(set(guest)) == 15
    assert sum("data_va" in i for i in m["imports"]) == 4
    return system


def script_exports():
    # Preserve the on-disk names and ordinals when media is available.
    # Only metadata enters the synthetic PE, with distinct synthetic RVAs.
    names = {i: f"Export{i}" for i in range(1, 59)}
    known = {11: "AutoStart", 30: "Initialise", 32: "LoadBinary", 40: "Process",
             42: "RestoreState", 45: "SaveState", 56: "UnInitialise"}
    names.update(known)
    if game := os.getenv("W32_BW2_GAME"):
        from w32_discover import data_exports
        from winx86 import pe
        raw = (Path(game)/"PlugIns/ScriptLibraryR.dll").read_bytes()
        x = pe.parse(raw)
        mapped = pe.image(raw, x)
        data = data_exports(mapped, x)
        assert [(e["ordinal"], e["rva"]) for e in data] == [(10, 0x94494)]
        names = {e["ordinal"]: e["names"][0] for e in pe.export_rows(mapped, x)+data}
        assert names.keys() == set(range(1, 59)) and known.items() <= names.items()
    return [dict(ordinal=i, name=name, rva=0x2000 if i == 10 else 0x1010+4*i)
            for i, name in sorted(names.items())]


def companion(media, dll, index, base, path, exports):
    plugin = bytearray(dll)
    struct.pack_into("<I", plugin, 152+28, base)
    struct.pack_into("<I", plugin, 152+16, 0)  # no guest DllMain for this module
    (media/path).parent.mkdir(exist_ok=True)
    (media/path).write_bytes(plugin)
    sha = hashlib.sha256(plugin).hexdigest()
    module = dict(id=index, path=Path(path).name, media=path, sha256=sha, mapped=sha,
                  preferred=base, base=base, size=len(plugin), entry=0, first=2, count=0, exports=exports)
    return module, plugin


def qualify_adapter(log):
    match = re.search(r"adapter=(.+) vendor=([0-9a-f]+) vs=fffe0200 ps=ffff0200", log)
    assert match, log
    name, vendor = match.groups()
    graphics = "X800 SE 2 0 2\nX800 3 0 3"
    halo = 'Vendor = 0x1002 "ATI"\nVendor = 0x10de "nVidia"'
    if game := os.getenv("W32_BW2_GAME"):
        graphics = (Path(game)/"Data/graphics.config").read_text(encoding="cp1252")
    if root := os.getenv("W32_HALO"):
        halo = (Path(root)/"config.txt").read_text(encoding="cp1252")
    rules = [line.rsplit(None, 3) for line in graphics.splitlines()
             if line.strip() and not line.lstrip().startswith(";")]
    assert next(row[1:] for row in rules if row[0].lower() in name.lower()) == ["3", "0", "3"]
    vendors = re.findall(r"(?im)^\s*Vendor\s*=\s*(\S+)", halo)
    assert len(vendors) == (30 if os.getenv("W32_HALO") else 2)
    assert all(int(v, 0) != int(vendor, 16) for v in vendors)


def boot_media(media):
    chunks = b"WAVEJUNK\3\0\0\0abc\xffskip\1\0\0\0a\xffdata\2\0\0\0\x34\x12"
    (media/"odd.wav").write_bytes(b"RIFF"+struct.pack("<I", len(chunks))+chunks)
    header = b"BIKi"+struct.pack("<10I", *range(1, 11))
    (media/"packed.bin").write_bytes(bytes(2*65536-8)+header+bytes(12))
    fonts = Path(os.environ["WINDIR"])/"Fonts"
    font = next((fonts/n).read_bytes() for n in ("arial.ttf", "segoeui.ttf", "tahoma.ttf") if (fonts/n).is_file())
    (media/"font.ttf").write_bytes(struct.pack("<I", len(font))+font)


def test_bw2_guest(tmp_path, compilers):
    checks = {("d3dx9_25.dll", name) for name in D3DX}
    assert len(checks) == 60
    if root := os.getenv("W32_BW2_BUNDLE"):
        checks.update(audit(Path(root)))
    ws = image(tmp_path, [("dbghelp.dll", "SymInitialize")])
    data = ws.buf
    struct.pack_into("<I", data, 152+92, 16)
    struct.pack_into("<II", data, 152+168, 0x5080, 24)
    struct.pack_into("<6I", data, 0x5080, 0x102000, 0x102008, 0x1050a0, 0x1050b0, 0, 0)
    struct.pack_into("<I", data, 376+40+8, 9)
    struct.pack_into("<I", data, 376+40+16, 2)
    data[0x2000:0x2002] = b"ab"
    struct.pack_into("<I", data, 0x50a0, 0xfeed)
    dll = bytearray(data)
    struct.pack_into("<I", dll, 152+28, 0x2800000)
    struct.pack_into("<II", dll, 152+168, 0, 0)
    media = tmp_path/"media"
    media.mkdir()
    mods = []
    for i, (name, base, blob) in enumerate([("sample.exe", ws.base, data), ("dbghelp.dll", 0x2800000, dll)]):
        sha = hashlib.sha256(blob).hexdigest()
        (media/name).write_bytes(blob)
        mods.append(dict(id=i, path=name, sha256=sha, mapped=sha, preferred=base, base=base,
                         size=len(blob), entry=base+4096, first=2*i, count=2-2*i,
                         exports=[dict(ordinal=1, rva=0x1010, name="SymInitialize")] if i else []))
    boot_media(media)
    module, plugin = companion(media, dll, 2, 0x10000000, "PlugIns/ScriptLibraryR.dll", script_exports())
    codec, bink = companion(media, dll, 3, 0x18000000, "binkw32.dll", [
        dict(ordinal=39, name="_BinkOpen@8", rva=0x1000),
        dict(ordinal=16, name="_BinkClose@4", rva=0x1010)])
    mods.extend([module, codec])
    bundle, _ = package(mods, ws.info["imports"], [data, dll, plugin, bink])
    (tmp_path/"image.bin").write_bytes(bundle)
    ws.info["exe_sha256"] = mods[0]["sha256"]
    writer = Writer(tmp_path/"src")
    entries = [*range(0x101000, 0x101050, 16), 0x2801000, 0x2801010, 0x100010b0, 0x18001000, 0x18001010]
    writer.tables(ws, entries, Path("sample.exe"), image_sha=hashlib.sha256(bundle).hexdigest())
    sources = build.runtime(PACKS)+[tmp_path/"src"/n for n in writer.hashes]+[HERE/"w32_bw2.c"]
    rows = [f'    if (!w_export(w_module("{dll}"),"{name}")) w_fail("{dll}!{name}",0);'
            for dll, name in sorted(checks)]
    for i in range(3):
        path = tmp_path/f"bindings{i}.c"
        path.write_text("\n".join(['#include "w32.h"', f"void bindings{i}(void)", "{", *rows[300*i:300*i+300], "}"]))
        sources.append(path)
    assert len(rows) <= 900
    scripts = tmp_path/"scripts.c"
    rows = [f'    {json.dumps(e["name"])},' for e in module["exports"]]
    scripts.write_text("\n".join(['const char *const script_names[]={', *rows, '};']))
    sources.extend([scripts, HERE/"w32_boot_rewind.c"])
    reference = None
    for out, binary in compilers(tmp_path, PACKS, sources, force_matrix=True):
        run = subprocess.run([binary, "--headless", "--trace", "--history-test", "66,61", "--addons", "off", "--install-key", KEY,
                              "--image", tmp_path/"image.bin", "--media", media, "--save", out/"save"],
                             cwd=tmp_path, text=True, capture_output=True, timeout=30)
        log = run.stderr
        assert run.returncode == 0 and "hook_count=0" in log and "BW2 passed" in log, log
        qualify_adapter(log)
        assert "preview cancelled frame=66" in log and "checkpoint resume=60 target=61" in log
        assert "rewind committed frame=61" in log and re.search(r"nonzero_samples=[1-9]", log)
        frames = re.findall(r"^frame=\d+ .*xrgb=(\w+) .*audio=(\w+)", log, re.M)
        assert len(frames) == 71 and frames[61:66] == frames[66:] and frames[61][1] != frames[62][1]
        reference = reference or frames
        assert reference == frames
        print(out.name, "BW2 F6", frames[59:66])
        assert (out/"save/Documents/Black & White 2/Profiles/Player/Profile.ini").read_bytes() == b"test"
        assert not (media/"Documents").exists()
