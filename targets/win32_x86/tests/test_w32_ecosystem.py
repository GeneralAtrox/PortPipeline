"""PE32 import pack behavior, guest ownership and commit-to-frame replay."""
from pathlib import Path
import re
import subprocess

from test_w32_port import HERE, Writer, build, compilers, image


def test_import_pack_rewind(tmp_path, compilers):
    module = image(tmp_path)
    writer = Writer(tmp_path/"src")
    writer.tables(module, [0x101000], Path("sample.exe"))
    media = tmp_path/"media"
    media.mkdir()
    (media/"sample.exe").write_bytes((tmp_path/"image.bin").read_bytes())
    packs = build.select_packs([], ["audio", "gdi", "net"])
    sources = build.runtime(packs) + [tmp_path/"src"/s for s in writer.hashes] + [HERE/"w32_ecosystem.c"]
    reference = None
    for out, binary in compilers(tmp_path, packs, sources):
        for mode in ("normal", "rewind"):
            cmd = [binary, "--headless", "--fixed-clock", "1", "--addons", "off", "--image", tmp_path/"image.bin",
                   "--media", media, "--save", out/mode]
            if mode == "rewind":
                cmd += ["--history-test", "3,2"]
            p = subprocess.run(cmd, cwd=tmp_path, text=True, capture_output=True, timeout=30)
            assert p.returncode == 0 and "hook_count=0" in p.stderr, p.stderr
            frames = re.findall(r"^frame=(\d+) .*?xrgb=(\w+) .*?audio=(\w+)", p.stderr, re.M)
            assert [f[0] for f in frames] == list("12334" if mode == "rewind" else "1234"), p.stderr
            if mode == "rewind":
                assert "rewind committed frame=2" in p.stderr and frames[2] == frames[3]
            reference = reference or frames
            assert frames[:2] + frames[-2:] == reference
