"""Capture one retail Xbox 360 frame with XeniaRedux on a private profile.

Nearest existing: targets/xbox360_ppc/port/tools/xb_xtr_diff.py inspects saved
GPU traces. This driver boots the retail image and replays a vblank input list.
"""
import argparse
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
from port.tools.ptrec_to_fcmr import spans


def replay(ptrec, frame):
    buttons = {2: "B", 4: "A", 8: "START", 16: "UP", 32: "DOWN", 64: "LEFT", 128: "RIGHT",
               512: "Y", 1024: "X", 65536: "LB", 131072: "RB", 262144: "LS",
               524288: "RS", 1048576: "BACK", 2097152: "GUIDE"}
    for start, end, (mask, left, right, x, y) in spans(ptrec, frame):
        names = [name for bit, name in buttons.items() if bit & mask]
        names.extend(name for name, held in (("LT", left), ("RT", right), ("LUP", y < -64),
                     ("LDOWN", y > 64), ("LLEFT", x < -64), ("LRIGHT", x > 64)) if held)
        for name in names:
            yield f"{name}@{start}+{end-start}"


def capture(image, frame, out, *, exe=None, input_script="", ptrec=None, timeout=240):
    default = next((p / "Tools/Emulators/XeniaRedux/build/bin/Windows/Release/xenia_canary.exe"
                    for p in ROOT.parents if (p / "Tools/Emulators/XeniaRedux").is_dir()), None)
    exe = exe or os.getenv("XENIA_REDUX") or shutil.which("xenia_canary") or default
    if not exe or not Path(exe).is_file():
        raise FileNotFoundError("set XENIA_REDUX to the XeniaRedux executable")
    if frame < 1 or not Path(image).is_file() or Path(image).name.lower() == "image.bin":
        raise ValueError("give a positive vblank and a retail XEX or disc image")
    with tempfile.TemporaryDirectory(prefix="xenia-") as folder:
        work = Path(folder)
        script = work / "input.txt"
        if not input_script and ptrec:
            input_script = "\n".join(replay(ptrec, frame))
        script.write_text(re.sub(r"\b([LR])S(UP|DOWN|LEFT|RIGHT)@", r"\1\2@", input_script), encoding="ascii")
        cmd = [str(Path(exe).resolve()), "--headless=true", "--no_window=true", "--apu=nop",
               f"--storage_root={work}", f"--replay_input=@{script}", f"--snapshot_vblanks={frame}",
               f"--snapshot_dir={work}", f"--exit_after_vblanks={frame + 1}", str(Path(image).resolve())]
        subprocess.run(cmd, cwd=work, timeout=timeout, check=True,
                       creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        return shutil.copyfile(work / f"vblank_{frame:06d}.png", out)


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--image", required=True, type=Path)
    ap.add_argument("--frame", required=True, type=int)
    ap.add_argument("--out", required=True, type=Path)
    ap.add_argument("--exe", type=Path)
    ap.add_argument("--timeout", type=int, default=240)
    inputs = ap.add_mutually_exclusive_group()
    inputs.add_argument("--input", dest="input_script")
    inputs.add_argument("--ptrec", type=Path)
    args = ap.parse_args()
    args.input_script = args.input_script or ""
    try:
        print(capture(**vars(args)))
    except (ValueError, OSError, subprocess.SubprocessError) as exc:
        ap.error(str(exc))
