"""Hardware faults, demand I/O and actual parked-fiber F6 commits."""
from pathlib import Path
import re
import struct
import subprocess

from test_w32_port import HERE, Writer, build, compilers, image
from w32_startup_resources import sparse_archive


def test_wave_c(tmp_path, compilers):
    ws = image(tmp_path)
    media = tmp_path/"media"
    media.mkdir()
    (media/"sample.exe").write_bytes(ws.buf)
    archive = media/"archive.big"
    sparse_archive(archive)
    with archive.open("r+b") as f:
        f.truncate(2 << 30)
        for i in range(193):
            f.seek(i << 16)
            f.write(struct.pack("<I", 0xcafe0000+i))
        f.seek((2 << 30)-4)
        f.write(struct.pack("<I", 0xabcdef12))
    writer = Writer(tmp_path/"src")
    writer.tables(ws, [0x101000], Path("sample.exe"))
    sources = build.runtime([])+[tmp_path/"src"/n for n in writer.hashes]+[HERE/"w32_wave_c.c"]
    reference = None
    for out, binary in compilers(tmp_path, [], sources, force_matrix=True):
        cmd = [binary, "--headless", "--fixed-clock", "1", "--addons", "off", "--trace",
               "--image", tmp_path/"image.bin", "--media", media, "--save", out/"save"]

        def run(*args):
            return subprocess.run([*cmd, *args], capture_output=True, text=True, cwd=tmp_path, timeout=45)

        for mode, fault in [("null", "00000000"), ("wrap", "fffffffe")]:
            p = run("--fault", mode)
            assert p.returncode == 3 and f"read fault VA={fault}" in p.stderr, p.stderr
        for target in (0, 123, 300, 67, 274):
            p = run("--history-test", f"360,{target}") if target else run("--rewind-seconds", "60")
            log = p.stderr
            assert p.returncode == 0 and "hook_count=0" in log, log[-3000:]
            assert "archive windows=192 journal growth=0" in log
            assert "Wave C complete pcm=bd4617fd xrgb=a434d39c" in log
            frames = re.findall(r"^frame=(\d+) .*?xrgb=(\w+) .*?audio=(\w+)", log, re.M)
            if reference is None:
                reference = frames
                assert len(reference) == 380
            assert frames == (reference[:360]+reference[target:] if target else reference)
            if target:
                assert f"checkpoint resume={target//60*60} target={target}" in log, log[-2000:]
                assert f"rewind committed frame={target}" in log
            else:
                print(out.name, [line for line in log.splitlines() if line.startswith(
                    ("checked=", "checkpoint frame=", "Wave C complete"))])
