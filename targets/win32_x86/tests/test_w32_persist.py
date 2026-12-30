"""Independent Win32 launches sharing a portable overlay, with F6 on both."""
from pathlib import Path
import pytest
import re
import subprocess

from test_w32_port import HERE, Writer, build, compilers, image


@pytest.mark.parametrize("default", [False, True])
def test_portable_profile(tmp_path, compilers, default):
    import _winapi
    ws = image(tmp_path)
    writer = Writer(tmp_path/"src")
    writer.tables(ws, [ws.info["entry"]], Path("sample.exe"))
    sources = build.runtime([]) + [tmp_path/"src"/n for n in writer.hashes] + [HERE/"w32_persist.c"]
    media = tmp_path/"media"
    (media/"ProgramData").mkdir(parents=True)
    (media/"sample.exe").write_bytes((tmp_path/"image.bin").read_bytes())
    original = b"[Game]\r\nOld=1\r\n[Other]\r\nKeep=1\r\n"
    (media/"ProgramData/win.ini").write_bytes(original)
    sentinel = tmp_path/"sentinel"
    sentinel.write_bytes(b"unchanged")
    reference = {}
    for out, binary in compilers(tmp_path, [], sources, force_matrix=True):
        save = out/("data/saves" if default else "save")
        save.mkdir(parents=True)
        (save/"alias").hardlink_to(sentinel)
        _winapi.CreateJunction(str(tmp_path), str(save/"link"))
        try:
            for launch in ("1", "2"):
                cmd = [binary, "--headless", "--addons", "off", "--image", tmp_path/"image.bin",
                       "--media", media, *([] if default else ["--save", save]), "--install-key", r"Software\Lionhead Studios Ltd\Black & White",
                       "--launch", launch, "--history-test", "4,2"]
                run = subprocess.run(cmd, cwd=out, capture_output=True, text=True, timeout=30)
                log = run.stderr
                assert run.returncode == 0 and "hook_count=0" in log, log
                assert "preview cancelled frame=4" in log and "rewind committed frame=2" in log
                frames = re.findall(r"^frame=\d+ .*xrgb=(\w+) .*audio=(\w+)", log, re.M)
                if launch == "1":
                    assert len(frames) == 4 and "W32 exit=0 frames=2" in log
                else:
                    assert len(frames) == 6 and frames[2:4] == frames[4:]
                    assert frames[:4] == reference["1"]
                assert frames == reference.setdefault(launch, frames)
                assert (save/"Documents/My Games/Fable/Saves/01.sav").read_bytes() == b"e\0\0\0"
                assert (save/"Documents/Black & White 2/Profiles/Player/profile.dat").read_bytes() == b"d\0\0\0"
                assert b"[Other]\r\nKeep=1" in (save/"ProgramData/win.ini").read_bytes()
                assert (media/"ProgramData/win.ini").read_bytes() == original
                assert sentinel.read_bytes() == b"unchanged" and not (tmp_path/"escape").exists()
                assert not (tmp_path/"win.ini").exists() and not (media/"Documents").exists()
                assert not (save/".w32-registry.tmp").exists()
                print(out.name, launch, frames)
            hive = save/".w32-registry"
            damaged = hive.read_bytes()[:-1]
            hive.write_bytes(damaged)
            bad = subprocess.run(cmd, cwd=out, capture_output=True, text=True, timeout=30)
            assert bad.returncode == 3 and "invalid portable registry" in bad.stderr
            assert hive.read_bytes() == damaged
        finally:
            (save/"link").rmdir()
