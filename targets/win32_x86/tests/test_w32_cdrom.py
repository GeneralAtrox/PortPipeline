"""Exercise the virtual optical drive via the headless Win32 import dispatcher."""
from pathlib import Path
import re
import subprocess

from test_w32_port import HERE, Writer, build, compilers, image


def test_optical_drive(tmp_path, compilers):
    import _winapi
    ws = image(tmp_path)
    writer = Writer(tmp_path/"src")
    writer.tables(ws, [ws.info["entry"]], Path("sample.exe"))
    sources = build.runtime([]) + [tmp_path/"src"/name for name in writer.hashes] + [HERE/"w32_cdrom.c"]
    media, disc = tmp_path/"media", tmp_path/"Test Disc"
    media.mkdir()
    (media/"sample.exe").write_bytes((tmp_path/"image.bin").read_bytes())
    (media/"A.dat").write_bytes(b"original")
    (disc/"Data").mkdir(parents=True)
    (disc/"Data/A.dat").write_bytes(b"abcd")
    (disc/"Data/B.dat").write_bytes(b"efgh")
    (tmp_path/"outside").write_bytes(b"outside")
    _winapi.CreateJunction(str(tmp_path), str(disc/"link"))
    reference = None
    try:
        for out, binary in compilers(tmp_path, [], sources, force_matrix=True):
            cmd = [binary, "--headless", "--addons", "off", "--image", tmp_path/"image.bin", "--media", media]

            def run(*args):
                return subprocess.run([*cmd, *args], cwd=out, capture_output=True, text=True, timeout=30)

            absent = run("--save", out/"absent")
            assert absent.returncode == 4 and "hook_count=0" in absent.stderr, absent.stderr
            for invalid, save in [(disc, disc/"save"), (disc/"missing", out/"save"), (disc/"link", out/"save")]:
                bad = run("--cdrom", invalid, "--save", save)
                assert bad.returncode == 3 and "CD-ROM" in bad.stderr, bad.stderr
                assert not save.exists()
            for i, args in enumerate([[], ["--cdrom-label", "GAME_DISC"]]):
                save = out/f"save{i}"
                p = run("--save", save, "--cdrom", disc, "--expect", args[-1] if args else disc.name,
                        "--history-test", "4,2", *args)
                assert p.returncode == 0 and "hook_count=0" in p.stderr, p.stderr
                assert "rewind committed frame=2" in p.stderr and "preview cancelled frame=4" in p.stderr
                frames = re.findall(r"^frame=\d+ .*xrgb=(\w+) .*audio=(\w+)", p.stderr, re.M)
                assert len(frames) == 6 and frames[2:4] == frames[4:] and len(set(frames)) == 4
                reference = reference or frames
                assert frames == reference
                assert (save/"A.dat").read_bytes() == b"C" and (media/"A.dat").read_bytes() == b"original"
                assert (disc/"Data/A.dat").read_bytes() == b"abcd" and (disc/"Data/B.dat").read_bytes() == b"efgh"
                assert {p.name for p in disc.iterdir()} == {"Data", "link"}
                print(out.name, frames)
    finally:
        (disc/"link").rmdir()
