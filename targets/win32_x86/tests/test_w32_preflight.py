"""Translated PE32 startup probes and a headless F6 commit through the OS boundary."""
import hashlib
from pathlib import Path
import re
import struct
import subprocess

from test_w32_port import HERE, Writer, build, compilers, image
from w32_discover import Workspace
from w32_startup_resources import sparse_archive, startup_resources
from x86core import func


def fixture(root, monkeypatch, boot=False):
    # Real x86 stdcall dispatch through the synthetic PE's IAT. The C driver
    # continues with failure paths, resource lifetimes and the frame sequence.
    calls = [
        ("kernel32", "GetVersion", []),
        ("kernel32", "IsProcessorFeaturePresent", [10]),
        ("kernel32", "GlobalMemoryStatusEx", [0x102100]),
        ("kernel32", "GetDiskFreeSpaceExW", [0, 0x102140, 0, 0]),
        ("shell32", "SHGetFolderPathA", [0, 5, 0, 0, 0x102180]),
        ("advapi32", "RegCreateKeyExA", [0x80000001, 0x102300, 0, 0, 0, 3, 0, 0x102340, 0]),
        ("kernel32", "CreateFileMappingA", [0xffffffff, 0, 4, 0, 65536, 0]),
        ("user32", "EnumDisplaySettingsA", [0, 0xffffffff, 0x102380]),
    ]
    if boot:
        calls += [
            ("version", "GetFileVersionInfoSizeA", [0x102600, 0]),
            ("version", "GetFileVersionInfoA", [0x102600, 0, 4096, 0x103000]),
            ("version", "VerQueryValueA", [0x103000, 0x102640, 0x102800, 0x102804]),
            ("version", "VerQueryValueA", [0x103000, 0x102680, 0x102808, 0x10280c]),
            ("user32", "MessageBoxA", [0, 0x1026c0, 0x1026e0, 0]),
            ("user32", "DialogBoxParamA", [0x100000, 1, 0, 0, 0]),
            ("ws2_32", "WSAStartup", [0x202, 0x102900]),
            ("wsock32", "gethostbyname", [0x102700]),
            ("user32", "CreateDialogParamA", [0x100000, 1, 0, 0x101010, 11]),
            ("user32", "CreateDialogParamW", [0x100000, 1, 0, 0x101010, 12]),
            ("ws2_32", "WSAGetLastError", []),
        ]
    module = image(root, [(d+".dll", n) for d, n, _ in calls])
    start, data = 0x101040, module.buf
    body = bytearray()
    for i, (_, _, args) in enumerate(calls):
        for value in reversed(args):
            body += b"\x68"+struct.pack("<I", value)
        body += b"\xff\x15"+struct.pack("<I", 0x105004+4*i)
        body += b"\xa3"+struct.pack("<I", 0x102000+4*i)
    body += b"\xc3"
    if boot:
        startup_resources(data)
        for row in module.info["imports"]:
            if row["dll"] == "version.dll":
                row["hmod"] = 0x102810
    assert len(body) <= 960
    struct.pack_into("<I", data, 376+8, 1024)
    data[0x1040:0x1040+len(body)] = body
    struct.pack_into("<I", data, 0x2100, 64)
    struct.pack_into("<H", data, 0x2380+36, 156)
    key = b"Software\\Startup\\Profile\0"
    data[0x2300:0x2300+len(key)] = key
    ws = Workspace.__new__(Workspace)
    ws.base, ws.buf = module.base, data
    ws.imports = {i["slot"]: (i["dll"]+"."+i["name"], "code", None) for i in module.info["imports"]}
    ws.sections = [dict(va=ws.base+4096, vsize=1024, rawsize=1024)]
    ws.functions, ws.starts = {start: dict(addr=start)}, [start]
    monkeypatch.setattr(func, "PORT", True)
    probe = func.translate(ws, start)
    assert probe.c and probe.c.count("xb_import(") == len(calls), probe.blockers
    writer = Writer(root/"src")
    writer.add(start, probe.c, {a: data[a-ws.base:a-ws.base+i.size] for a, i in probe.walk.insns.items()})
    module.info["exe_sha256"] = hashlib.sha256(data).hexdigest()
    (root/"image.bin").write_bytes(data)
    (root/"media").mkdir()
    (root/"media/sample.exe").write_bytes(data)
    (root/"media/archive.big").write_bytes(bytes(65536)+b"land")
    if boot:
        sparse_archive(root/"media/sliding.big")
    entries = [0x101000, 0x101010, start] if boot else [0x101000, start]
    writer.tables(module, entries, Path("sample.exe"))
    return [root/"src"/name for name in writer.hashes] + [HERE/"w32_preflight.c"]


def test_preflight(tmp_path, compilers, monkeypatch):
    run_fixture(tmp_path, compilers, monkeypatch, False)


def test_first_boot(tmp_path, compilers, monkeypatch):
    run_fixture(tmp_path, compilers, monkeypatch, True)


def run_fixture(tmp_path, compilers, monkeypatch, boot):
    packs = ["net"] if boot else []
    sources = build.runtime(packs) + fixture(tmp_path, monkeypatch, boot)
    reference = None
    for out, binary in compilers(tmp_path, packs, sources):
        for mode in ("normal", "rewind"):
            save = out/mode
            cmd = [binary, "--headless", "--fixed-clock", "1", "--addons", "off",
                   "--image", tmp_path/"image.bin", "--media", tmp_path/"media", "--save", save]
            if mode == "rewind":
                cmd += ["--history-test", "3,2"]
            run = subprocess.run(cmd, encoding="utf-8", capture_output=True, cwd=tmp_path, timeout=30)
            log = run.stderr
            assert run.returncode == 0 and "W32 exit=0 frames=4" in log and "hook_count=0" in log, log
            if boot:
                for expected in ['MessageBoxA caption="Intro" text="Missing codec" result=1',
                                 'DialogBoxParamA template="#1" caption="Startup" text="Continue?" cancelled',
                                 'MessageBoxW caption="Video" text="Skip \u2603" result=7',
                                 'PropertySheetW caption="Options" cancelled', 'ShellExecuteA denied file="help.exe"',
                                 'CreateProcessA denied file="setup.exe"', '160 windows recycled',
                                 'modeless init 11', 'modeless init 12']:
                    assert expected in log, log
            frames = re.findall(r"^frame=(\d+) .*?xrgb=(\w+) .*?audio=(\w+)", log, re.M)
            assert [i for i, *_ in frames] == (list("12334") if mode == "rewind" else list("1234")), log
            if mode == "rewind":
                assert "preview cancelled frame=3" in log and "rewind committed frame=2" in log
                assert frames[2] == frames[3]
            print(out.name, mode, frames)
            reference = reference or frames
            assert frames[:2]+frames[-2:] == reference
            assert (save/"Documents/profile.sav").read_bytes() == b"save"
            assert all((save/name).is_dir() for name in ("AppData", "LocalAppData", "ProgramData"))
            assert not (tmp_path/"media/Documents").exists()
