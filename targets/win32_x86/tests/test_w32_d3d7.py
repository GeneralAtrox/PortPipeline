"""Headless D3D7 guest using production PE dispatch and the base's WARP device.
Nearest existing: test_w32_stage.py covers 8-bit DD and GDI, without D3D.
"""
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys

import pytest

from test_w32_port import HERE, Writer, build, compilers, image

pytestmark = pytest.mark.skipif(sys.platform != "win32", reason="Windows SDK required")
PACKS = ["ddraw", "audio", "input", "gdi", "avi", "d3d_common", "d3d7"]

# Static import names in ascending IAT order. No executable bytes are used.
IMPORTS = {
    "AVIFIL32.dll": ("AVIFileOpenA AVIFileInfoA AVIStreamRelease AVIStreamRead AVIStreamInfoA AVIStreamReadFormat "
                      "AVIFileInit AVIFileRelease AVIFileExit AVIFileGetStream "),
    "DDRAW.dll": ("DirectDrawCreateEx DirectDrawEnumerateExA "),
    "DINPUT.dll": ("DirectInputCreateA DirectInputCreateEx "),
    "DSOUND.dll": ("#1 "),
    "GDI32.dll": ("CreateICA GetDeviceCaps DeleteDC "),
    "KERNEL32.dll": ("FreeEnvironmentStringsA FreeEnvironmentStringsW WideCharToMultiByte GetModuleFileNameA "
                      "GetEnvironmentStrings GetEnvironmentStringsW SetHandleCount GetStdHandle GetFileType "
                      "GetEnvironmentVariableA HeapDestroy HeapCreate VirtualFree HeapFree WriteFile RaiseException "
                      "GetCPInfo GetACP GetOEMCP HeapAlloc VirtualAlloc HeapReAlloc GetCurrentProcess "
                      "SetFilePointer MultiByteToWideChar GetStringTypeA GetStringTypeW LCMapStringA LCMapStringW "
                      "SetStdHandle RtlUnwind UnhandledExceptionFilter TerminateProcess ExitProcess GetVersion "
                      "GetCommandLineA GetStartupInfoA QueryPerformanceCounter GetLocaleInfoA GetModuleHandleA "
                      "DebugBreak GetVersionExA LoadLibraryA OutputDebugStringA GetProcAddress "
                      "QueryPerformanceFrequency FreeLibrary GetTickCount CreateMutexA GetLastError Sleep "
                      "ReleaseMutex CompareFileTime FindClose FindNextFileA FindFirstFileA GetFileTime CreateFileA "
                      "DeleteFileA ReadFile SetEndOfFile GetLocalTime FlushFileBuffers CloseHandle "),
    "MSVFW32.dll": ("ICLocate ICDecompress ICSendMessage ICClose "),
    "USER32.dll": ("AdjustWindowRect GetWindowLongA UpdateWindow ClientToScreen SetWindowPos GetDC ReleaseDC "
                    "SetFocus PostQuitMessage DefWindowProcA InvalidateRect GetClientRect LoadIconA LoadCursorA "
                    "MessageBoxA GetSystemMetrics CreateWindowExA ShowCursor ShowWindow PeekMessageA "
                    "DestroyWindow GetMessageA PostMessageA GetForegroundWindow SetForegroundWindow "
                    "UnregisterClassA SetWindowTextA DispatchMessageA TranslateMessage RegisterClassA "),
    "WINMM.dll": ("mixerGetLineControlsA mixerSetControlDetails mixerClose mixerGetNumDevs mixerOpen "
                   "mixerGetDevCapsA mixerGetLineInfoA mixerGetControlDetailsA mciSendCommandA "),
    "ole32.dll": ("CoCreateInstance CoInitialize CoUninitialize "),
}
SLOTS = [(dll, name) for dll, names in IMPORTS.items() for name in names.split()]


def test_imports():
    assert len(SLOTS) == 128
    assert build.select_packs([dict(dll=d, name=n) for d, n in SLOTS]) == PACKS
    assert build.select_packs([], "d3d7") == ["ddraw", "d3d_common", "d3d7"]
    assert build.select_packs([dict(dll="WINMM", name="mixerOpen")]) == ["audio"]
    assert build.select_packs([dict(dll="MSVFW32", name="ICLocate")]) == ["avi"]
    for modules in ([], ["ddraw", "audio", "input"], ["ddraw", "audio", "gdi", "net"], PACKS):
        linked = {p.parent.name for p in build.runtime(modules) if p.is_relative_to(build.RUNTIME)}
        assert linked == {"core", *modules}
    if os.getenv("W32_IGI"):
        import pefile
        with pefile.PE(os.environ["W32_IGI"]) as pe:
            slots = sorted((sym.address, dll.dll.decode(), sym.name.decode() if sym.name else f"#{sym.ordinal}")
                           for dll in pe.DIRECTORY_ENTRY_IMPORT for sym in dll.imports)
        assert [(d, n) for _, d, n in slots] == SLOTS


def fixture(root):
    # Replace the default fixture symbol so the 512-byte section holds all 128 slots.
    ws = image(root, SLOTS[1:])
    ws.info["imports"][0].update(dll=SLOTS[0][0], name=SLOTS[0][1])
    writer = Writer(root/"src")
    writer.tables(ws, list(range(0x101000, 0x101050, 16)), Path("sample.exe"))
    tests = ["w32_dx7.c", "w32_dx7_format.c", "w32_dx7_io.c", "w32_dx7_stream.c"]
    return [root/"src"/name for name in writer.hashes] + [HERE/name for name in tests]


def run(binary, root, i):
    media = root/"media"
    media.mkdir(exist_ok=True)
    shutil.copy2(root/"image.bin", media/"sample.exe")
    cmd = [binary, "--headless", "--warp", "--addons", "off", "--size", "640x480", "--image",
           root/"image.bin", "--media", media, "--save", root/f"save{i}"]
    if i == 2:
        cmd.extend(["--history-test", "2,1"])
    if i == 3:
        cmd.extend(["--verify-route", "1,1,2"])
    if i == 8:
        cmd.extend(["--fixed-clock", "1", "--trace-route", "--checkpoint-test", "1", "--history-test", "66,61"])
    elif i >= 4:
        cmd.append("--wall-clock")
    if i == 5:
        cmd.extend(["--history-test", "2,1"])
    if i == 7:
        cmd.append("--first-frame")
    if i == 6:
        cmd.append("--trace-route")
    p = subprocess.run(cmd, cwd=root, capture_output=True, text=True, timeout=60)
    assert p.returncode == 0 and "hook_count=0" in p.stderr, p.stderr + p.stdout
    if i == 6:
        assert "DX7 packed formats=48 mixed batch + state block passed" in p.stderr
    if i == 8:
        assert "checkpoint resume=60 target=61" in p.stderr and "rewind committed frame=61" in p.stderr
        assert re.findall(r"^frame=\d+ .*xrgb=([0-9a-f]+)", p.stderr, re.M) == ["3b40d5c5"] * 72
        return
    if i == 7:
        assert "W32 exit=0 frames=1 nonblank=1" in p.stderr
        return
    if i < 3:
        assert "pcm=1804f5b5" in p.stderr
    if i in (4, 5):
        assert "xrgb=" not in p.stderr and "resolved live hash=3b40d5c5" in p.stderr
        if i == 4:
            assert "live Flip+Blt readbacks=0" in p.stderr
        else:
            assert "historical GPU pick frame=1" in p.stderr and "rewind committed frame=1" in p.stderr
        print(p.stderr)
        return
    assert "128 static, 7 dynamic" in p.stderr and "pick=1,3" in p.stderr
    hashes = re.findall(r"frame=\d+ .*xrgb=([0-9a-f]+) nonblank=1", p.stderr)
    if i == 3:
        assert "route pixel=" in p.stderr and "route begin=1 end=2" in p.stderr
        assert "rewind committed frame=1" in p.stderr
        for scene in ("first", "last"):
            assert (root/f"route_{scene}.bmp").read_bytes()[:2] == b"BM"
    if i == 2:
        assert "historical GPU pick frame=1" in p.stderr and "rewind committed frame=1" in p.stderr
        assert len(hashes) == 3 and hashes[1] == hashes.pop()
    assert len(hashes) == 2 and hashes[0] == hashes[1], p.stderr
    print(p.stderr)
    return hashes


def test_warp(tmp_path, compilers):
    sources = build.runtime(PACKS) + fixture(tmp_path)
    reference = None
    for out, binary in compilers(tmp_path, PACKS, sources, force_matrix=True):
        link = (out/"link.rsp").read_text(encoding="utf-16")
        assert all(str(out/"obj"/(p.stem+".obj")) in link for p in sources)
        hashes = run(binary, tmp_path, 0)
        reference = reference or hashes
        assert run(binary, tmp_path, 1) == hashes == reference
        assert run(binary, tmp_path, 2) == hashes
        assert run(binary, tmp_path, 3) == hashes
        assert hashes == ["3b40d5c5"] * 2
        run(binary, tmp_path, 4)
        run(binary, tmp_path, 5)
        assert run(binary, tmp_path, 6) == hashes
        run(binary, tmp_path, 7)
        run(binary, tmp_path, 8)
