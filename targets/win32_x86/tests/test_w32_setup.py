"""Compare the shipped C path to discovery + package on synthetic PE32s."""
import hashlib
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys

import pytest

from test_mapping import OPT, module, extended
from test_w32_port import build, TOOLS
from w32_bundle import package, prepare
import w32_profile


def launch_defaults(optical):
    if optical:
        return r"Software\Lionhead Studios Ltd\Black & White", "-NOINETCONN"
    return r"Software\Electronic Arts\Black and White 2", "NOFULLSCREEN"


def iso_image(files, joliet):
    """Small ISO with a reviewed prefix. No OS mounts or external tools."""
    buf = bytearray(96*2048)
    def both(n):
        return struct.pack("<I", n) + struct.pack(">I", n)

    def entry(name, sector, size, folder):
        raw = name.encode("utf-16be" if joliet else "ascii")
        n = (34+len(raw)) & ~1
        return bytes([n, 0])+both(sector)+both(size)+bytes(7)+bytes([2*folder])+bytes(6)+bytes([len(raw)])+raw+bytes(n-33-len(raw))

    def sector(no, data):
        assert len(data) <= 2048
        buf[no*2048:no*2048+len(data)] = data

    for i, kind in enumerate(([1, 2] if joliet else [1])+[255], 16):
        desc = bytearray(2048)
        desc[:7] = bytes([kind])+b"CD001\x01"
        if kind == 2:
            desc[88:91] = b"%/E"
        desc[128:132] = b"\0\x08\x08\0"
        desc[156:190] = bytes([34, 0])+both(20)+both(2048)+bytes(7)+b"\2"+bytes(6)+b"\1\0"
        sector(i, desc)
    pool = iter(range(21, 96))
    def directory(no, rows):
        entries = []
        for name in sorted({key.split("/")[0] for key in rows}):
            child = next(pool)
            if name in rows:
                sector(child, rows[name])
                entries.append(entry(name+";1", child, len(rows[name]), False))
            else:
                group = {k[len(name)+1:]: v for k, v in rows.items() if k.startswith(name+"/")}
                directory(child, group)
                entries.append(entry(name, child, 2048, True))
        sector(no, b"".join(entries))
    directory(20, {"Game/"+k: v for k, v in files.items()})
    return buf


def media(root, long_names):
    folder = root/"Original Files"
    (folder/"Plug Ins").mkdir(parents=True)
    (folder/"Data").mkdir()
    (folder/"Data/Scene.dat").write_bytes(b"scene"*300)
    (folder/"private.save").write_bytes(b"excluded")
    exe = folder/("runblack.exe" if long_names else "white.exe")
    dll = folder/"Plug Ins/X.dll"
    plain = folder/"Other.dll"
    base = 0x400000
    raw = module()
    struct.pack_into("<H", raw, 0x96, 2)
    struct.pack_into("<I", raw, OPT+28, base)
    struct.pack_into("<I", raw, 513, 0)
    struct.pack_into("<III", raw, 0x4c0, 0x80000012, 0x2110, 0x80000011)
    raw[0x512:0x517] = b"Cell\0"
    # Four import descriptors and a zero terminator after all name/slot data.
    raw.extend(bytes(256))
    struct.pack_into("<I", raw, OPT+224+40+16, 768)
    struct.pack_into("<II", raw, OPT+104, 0x2280, 100)
    raw[0x680:0x694] = raw[0x480:0x494]
    struct.pack_into("<5I", raw, 0x694, 0x21a0, 0, 0, 0x2190, 0x21c0)
    raw[0x590:0x59b] = b"MSVCRT.DLL\0"
    struct.pack_into("<I", raw, 0x5a0, 0x21b0)
    raw[0x5b2:0x5b9] = b"_osver\0"
    # Translate a real first frame. GetDC(NULL), then PatBlt a white
    # 32x32 rectangle into the guest screen. No host window is opened.
    for i, (dll_name, function) in enumerate([(b"user32.dll", b"GetDC"), (b"gdi32.dll", b"PatBlt")]):
        pos = 0x600+i*64
        rva = pos+0x1c00
        struct.pack_into("<5I", raw, 0x6a8+20*i, rva+32, 0, 0, rva, rva+40)
        raw[pos:pos+len(dll_name)] = dll_name
        raw[pos+18:pos+18+len(function)] = function
        struct.pack_into("<I", raw, pos+32, rva+16)
    code = (b"\x6a\x00\xff\x15"+struct.pack("<I", base+0x2228) +
            bytes.fromhex("68 62 00 ff 00 6a 20 6a 20 6a 00 6a 00 50 ff 15") +
            struct.pack("<I", base+0x2268)+b"\x31\xc0\xc3")
    raw[517:517+len(code)] = code
    exe.write_bytes(raw)

    lib = extended(not long_names)
    # The special (TLS) path preserves unsorted relocation order in metadata.
    lib[0x414:0x418] = lib[0x416:0x418]+lib[0x414:0x416]
    # Move the export table beyond both relocation blocks.
    struct.pack_into("<II", lib, OPT+96, 0x2040, 0x40)
    struct.pack_into("<6I", lib, 0x450, 17, 3, 3, 0x2068, 0x2090, 0x209c)
    struct.pack_into("<III", lib, 0x468, 0x1000, 0x2120, 0x1000)
    struct.pack_into("<II", lib, OPT+104, 0, 0)
    struct.pack_into("<IIIHHH", lib, 0x490, 0x20c0, 0x20d0, 0x21b0, 1, 0, 0)
    lib[0x4c0:0x4c5] = b"Cell\0"
    lib[0x4d0:0x4d6] = b"Alias\0"
    name = b"Long"+b"A"*(120 if long_names else 2)+b"\0"
    lib.extend(bytes(256))
    struct.pack_into("<I", lib, OPT+224+40+16, 768)
    lib[0x5b0:0x5b0+len(name)] = name
    # Both DLL entry points and the TLS callback use stdcall with three arguments.
    lib[517:520] = b"\xc2\x0c\x00"
    dll.write_bytes(lib)
    other = module()
    other[517:520] = b"\xc2\x0c\x00"
    plain.write_bytes(other)
    return [exe, dll, plain]


def recipe(root, paths, optical):
    folder = paths[0].parent
    key, tail = launch_defaults(optical)
    spec = dict(game="black-and-white" if optical else "black-and-white-2", edition="Synthetic",
                recipeRevision="r1", runnerVersion="PC fixture 1", installKey=key,
                guestArgs=tail, files=["Data/Scene.dat"], iso=dict(file="owned.iso", prefix="Game"))
    files = {p.relative_to(folder).as_posix(): p.read_bytes() for p in [*paths, folder/"Data/Scene.dat"]}
    (root/"owned.iso").write_bytes(iso_image(files, True))
    if optical:
        (root/"CD").mkdir()
        (root/"CD/Read.me").write_bytes(b"disc")
        (root/"extra.iso").write_bytes(iso_image({"Read.me": b"disc"}, False))
        spec.update(disc=dict(root="CD", label="MY DISC", files=["Read.me"], iso=dict(file="extra.iso", prefix="Game")))
    path = root/"recipe.json"
    path.write_text(json.dumps(spec))
    return path


def generate(root, optical):
    paths = media(root, optical)
    spec = recipe(root, paths, optical)
    out = root/"private"
    cmd = [sys.executable, TOOLS/"gen_win32_x86.py", paths[0], "--out", out, "--pc-profile", spec]
    for p in paths[1:]:
        cmd += ["--dll", p]
    subprocess.run(cmd, check=True, timeout=60)
    work, mods, rows = prepare(paths, root/"reference")
    reference, directory = package(mods, rows, [w.buf for w in work])
    assert reference == (out/"workspace/image.bin").read_bytes()
    assert reference[4] == 1+optical and mods[0]["dependencies"] == [1]
    assert mods[1]["tls"]["callbacks"] and mods[1]["highlow"]
    assert len(mods[1]["exports"]) == 4 and mods[1]["exports"][2]["name"] == ""
    assert rows[0]["data_va"] == rows[1]["data_va"] and rows[3]["data_va"] == 0x20000000
    assert rows[6]["delay"] and rows[6]["attrs"] == 1-optical
    src = (out/"src/pc_profile.c").read_text()
    assert directory in src and str(root) not in src and "private.save" not in src
    return out, reference


@pytest.fixture(scope="session", params=[False, True], ids=["v1", "v2"])
def runners(request, tmp_path_factory):
    root = tmp_path_factory.mktemp("profile")
    out, reference = generate(root, request.param)
    cache = Path(os.getenv("W32_TEST_HOST_CACHE", tmp_path_factory.getbasetemp()))/"pc-host"
    graphics = "d3d7" if request.param else "ddraw,d3dx9"
    binaries = []
    for name in ("14.38", "14.44", "clang"):
        compiler = "clang-cl" if name == "clang" else "msvc"
        version = "14.38" if name == "14.38" else "14.44"
        runner = build.build(out, [graphics+",audio,input,net"], compiler, msvc_version=version,
                             cache=cache, thin_lto=name == "clang" and not request.param)
        assert runner.name == "port.exe"
        raw = runner.read_bytes()
        assert b"RSDS" not in raw and b"PC fixture 1" in raw
        assert reference not in raw
        build.check_runner(runner, [root, Path.home(), build.BASE])
        # Ship just the release pair. No private map, profile or image.
        run = root/name
        run.mkdir()
        shutil.copy2(out/"SDL3.dll", run)
        binaries.append(Path(shutil.copy2(runner, run)))
    return root, request.param, reference, binaries


def invoke(binary, *args, code=0):
    result = subprocess.run([binary, *args], cwd=binary.parent, capture_output=True, timeout=30)
    assert result.returncode == code, result.stderr
    assert b"W32 entry" not in result.stderr and b"gfx:" not in result.stdout
    if code in (1, 4, 5):
        assert b"error:" in result.stderr and len(result.stderr) < 2048
    return result


def setup(binary, work, source, *args, code=0):
    invoke(binary, "--setup-only", "--no-dialog", "--data-directory", work, "--disc", source, *args, code=code)
    return work/"assets"


def verify(binary, assets, code=0):
    invoke(binary, "--verify-assets", "--assets", assets, code=code)


def test_seal(tmp_path):
    out, _ = generate(tmp_path, False)
    chunk = out/"src/pc_files_0.inc"
    chunk.write_bytes(chunk.read_bytes()+b" ")
    with pytest.raises(ValueError, match="stale PC inventory"):
        build.build_inputs(out)
    manifest = json.loads((out/"port.json").read_bytes())
    manifest["pc_profile"] = {}
    (out/"port.json").write_text(json.dumps(manifest))
    with pytest.raises(ValueError, match="incomplete PC inventory"):
        build.build_inputs(out)


def test_recipe_bounds():
    for path in ("../bad", "C:/game", "a//b", "a.", "x/aux", "file:ads", "a\\b", "/abs"):
        with pytest.raises(ValueError):
            w32_profile.relative(path)
    for field in ("hook_count", "refused", "refusals"):
        m = dict(hook_count=0, refused=0, refusals={}, modules=[{}])
        m[field] = 1
        with pytest.raises(ValueError):
            w32_profile.check(m)


def test_build_paths(tmp_path):
    path = tmp_path/"fixture.bin"
    for name in (str(tmp_path), tmp_path.as_posix().upper()):
        for encoding in ("utf-8", "utf-16-le"):
            path.write_bytes(b"data"+name.encode(encoding))
            with pytest.raises(ValueError, match="local build path"):
                build.check_runner(path, [tmp_path])
    assert build.release_env(dict(CL="/Zi", LINK="/DEBUG", LIB="sdk")) == dict(LIB="sdk")


def test_reject_malformed_pe(tmp_path):
    # Exercise the parser itself. Setup normally catches these mutations even
    # earlier at the raw-identity check, before the mapper sees any bytes.
    source = tmp_path/"parser.c"
    source.write_text(r"""
#include "setup/w32_pe_map.c"
#include "setup/w32_pe_imports.c"
#include "setup/w32_pe_tables.c"
int main(void)
{
    PcModule m={0};
    m.rec.base=0x10000000;
    m.rec.size=0x3000;
    u8 raw[0x600];
    FILE *f=NULL;
    if (fopen_s(&f,"synthetic.bin","rb") || fread(raw,1,sizeof raw,f)!=sizeof raw) return 1;
    fclose(f);
    return parse(&m,raw,sizeof raw,1) && pc_tables(&m) && pc_imports(&m) ? 0 : 5;
}
""")
    support = tmp_path/"support.c"
    support.write_text(r"""
#include "setup/w32_setup.h"
/* No profile, filesystem lookup or sealing in this raw parser test. */
const PcProfile pc_profile={0};
int pc_plain(const char *p) { (void)p; abort(); }
int pc_join(char *s,const char *d,const char *p) { (void)s; (void)d; (void)p; abort(); }
int port_sha256_hex(const void *p,size_t n,char h[65]) { (void)p; (void)n; (void)h; abort(); }
""")
    env = build.environment("14.44")
    (tmp_path/"w32_active.inc").write_text(build.registration([]))
    inc = [tmp_path, build.RUNTIME/"core", build.RUNTIME, build.SHARED, build.BASE, build.sdk(tmp_path)/"include"]
    cc = Path(env["VCTOOLSINSTALLDIR"])/"bin/Hostx64/x64/cl.exe"
    subprocess.run([cc, "/nologo", "/std:c11", "/utf-8", "/Gy", "/O2", "/W4", "/WX", "/fp:strict",
                    "/DW32_PORT=1", "/DNOMINMAX", "/DWIN32_LEAN_AND_MEAN", *(f"/I{i}" for i in inc),
                    source, support, "/link", "/opt:ref"], cwd=tmp_path, env=env, check=True, timeout=60)
    for pos, value in [(0, None), (0x408, 0xa001), (0x40a, 0x3001), (0x450, 0x2030),
                       (0x458, 77), (0x48c, 0x3000), (0x490, 0x2fff), (0x504, 0), (0x540, 2)]:
        raw = extended()
        if value is not None:
            struct.pack_into("<H", raw, pos, value)
        (tmp_path/"synthetic.bin").write_bytes(raw)
        run = subprocess.run([tmp_path/"parser.exe"], cwd=tmp_path, timeout=5)
        assert run.returncode == (0 if value is None else 5), hex(pos)
