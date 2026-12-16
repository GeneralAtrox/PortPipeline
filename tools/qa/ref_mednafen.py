"""Capture a Saturn .mcm movie frame from stock Mednafen's PNG QuickTime stream.

Nearest existing: targets/saturn_sh2/tools/sat_gpu_oracle.py runs the chip
oracle. The retail route needs a matching Mednafen movie with its initial state.
Use --skip to account for any recorded lead-in before the first movie frame.
"""
import argparse
import ctypes
from ctypes import wintypes
from io import BytesIO
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import time

import psutil
from PIL import Image

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
from tools.qa.ref_xemu import HiddenProcess

PNG = b"\x89PNG\r\n\x1a\n"
END = b"\x00\x00\x00\x00IEND\xaeB\x60\x82"


def extract(data, frame):
    """Consume complete PNG samples, retaining a partial sample between reads."""
    while frame:
        start = data.find(PNG)
        if start < 0:
            del data[:-7]
            break
        end = data.find(END, start + 8)
        if end < 0:
            del data[:start]
            break
        end += len(END)
        frame -= 1
        if not frame:
            with Image.open(BytesIO(data[start:end])) as image:
                return 0, image.convert("RGB")
        del data[:end]
    return frame, None


def private_key(proc, key):
    """Only the child SDL window on our private desktop receives this key."""
    user = ctypes.windll.user32
    handles = []

    @ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
    def visit(hwnd, unused):
        pid = wintypes.DWORD()
        user.GetWindowThreadProcessId(hwnd, ctypes.byref(pid))
        name = ctypes.create_unicode_buffer(128)
        user.GetClassNameW(hwnd, name, len(name))
        if pid.value == proc.pid and name.value.startswith("SDL"):
            handles.append(hwnd)
        return True

    user.EnumDesktopWindows(wintypes.HANDLE(proc.desk), visit, 0)
    if len(handles) != 1:
        raise RuntimeError(f"expected one private SDL window, found {len(handles)}")
    hwnd = wintypes.HWND(handles[0])
    scan = user.MapVirtualKeyW(key, 0) << 16
    user.PostMessageW(hwnd, 0x100, key, scan | 1)
    time.sleep(.075)
    user.PostMessageW(hwnd, 0x101, key, scan | 0xc0000001)
    time.sleep(.075)


def wait_movie(proc, video, slot, deadline, desktop):
    child = psutil.Process(proc.pid)
    while not video.exists() or not video.stat().st_size:
        if proc.poll() is not None or time.monotonic() >= deadline:
            raise RuntimeError("Mednafen failed to start recording")
        time.sleep(.02)
    offset = 0
    if desktop:
        time.sleep(.3)  # SDL begins consuming input after initial video setup
        private_key(proc, 0x75)  # F6, enter frame-advance mode
        offset = video.stat().st_size
        time.sleep(.1)
        if offset != video.stat().st_size:
            raise RuntimeError("Mednafen did not pause before movie loading")
        private_key(proc, 0x76)  # F7, load movie
    until = min(deadline, time.monotonic() + 1)
    while proc.poll() is None and time.monotonic() < until:
        if any(Path(f.path) == slot for f in child.open_files()):
            if desktop:
                private_key(proc, 0x77)  # F8, resume
            return offset
        time.sleep(.02)
    return None


def capture(disc, movie, frame, out, *, exe=None, firmware=None, skip=0, timeout=240):
    saturn = next((p / "Integrations/SegaSaturn" for p in ROOT.parents
                   if (p / "Integrations/SegaSaturn").is_dir()), None)
    exe = exe or os.getenv("MEDNAFEN") or shutil.which("mednafen") or (
        saturn and saturn / "mednafen-1.32.1-win64/mednafen.exe")
    if not exe or not Path(exe).is_file():
        raise FileNotFoundError("set MEDNAFEN or give --exe")
    if frame < 1 or skip < 0 or Path(movie).suffix.lower() != ".mcm":
        raise ValueError("expected positive frame, nonnegative skip and a Saturn .mcm movie")
    with tempfile.TemporaryDirectory(prefix="mednafen-") as folder:
        home = Path(folder)
        slot = home / "route.mcm"
        shutil.copyfile(movie, slot)
        deadline = time.monotonic() + timeout
        for desktop in ([False, True] if os.name == "nt" else [False]):
            if record(exe, disc, home, slot, frame + skip, out, firmware or (saturn and saturn / "BIOS"),
                      deadline, desktop):
                return Path(out)
        raise RuntimeError("movie playback unconfirmed, refusing a cold-boot frame")


def record(exe, disc, home, slot, remaining, out, firmware, deadline, desktop):
    folder = str(home)
    video = home / ("private.mov" if desktop else "dummy.mov")
    env = dict(os.environ, SDL_VIDEODRIVER="dummy", SDL_AUDIODRIVER="dummy",
               MEDNAFEN_HOME=folder, MEDNAFEN_NOSTDREDIR="1")
    # A stock build that ignores buttons held since startup needs a key
    # transition. SDL dummy has no HWND, so use an isolated desktop there.
    if desktop:
        env["SDL_VIDEODRIVER"] = "windows"
    cmd = [str(Path(exe).resolve()), "-force_module", "ss", "-video.driver", "softfb",
           "-sound", "0", "-nothrottle", "1", "-filesys.path_movie", folder,
           "-filesys.fname_movie", slot.name, "-command.advance_frame", "keyboard 0x0 63",
           "-command.run_normal", "keyboard 0x0 65",
           "-command.load_movie", "keyboard 0x0 64" if desktop else "mouse 0x0 cursor_x-",
           "-qtrecord.vcodec", "png", "-qtrecord", str(video)]
    if firmware:
        cmd += ["-filesys.path_firmware", str(Path(firmware).resolve())]
    cmd.append(str(Path(disc).resolve(strict=True)))
    if os.name == "nt":
        proc = HiddenProcess(cmd, home, env)
    else:
        proc = subprocess.Popen(cmd, cwd=home, env=env, creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
    try:
        offset = wait_movie(proc, video, slot, deadline, desktop)
        if offset is None:
            return False
        data = bytearray()
        while time.monotonic() < deadline and proc.poll() is None:
            if video.exists():
                with video.open("rb") as stream:
                    stream.seek(offset)
                    data.extend(stream.read(4 << 20))
                    offset = stream.tell()
                remaining, image = extract(data, remaining)
                if image:
                    image.save(out)
                    return Path(out)
            time.sleep(0.02)
        raise RuntimeError(f"Mednafen stopped or timed out, {remaining} frames missing")
    finally:
        if proc.poll() is None:
            if os.name == "nt":
                proc.stop(0)
            else:
                proc.kill()
                proc.wait()


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__)
    for key in ("disc", "movie", "out"):
        ap.add_argument("--" + key, type=Path, required=True)
    ap.add_argument("--frame", type=int, required=True)
    ap.add_argument("--exe", type=Path)
    ap.add_argument("--firmware", type=Path)
    ap.add_argument("--skip", type=int, default=0)
    ap.add_argument("--timeout", type=int, default=240)
    try:
        print(capture(**vars(ap.parse_args())))
    except (OSError, ValueError, RuntimeError, psutil.Error) as exc:
        ap.error(str(exc))
