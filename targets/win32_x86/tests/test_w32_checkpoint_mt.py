"""Exercise the production supervisor with two cooperative guest workers.
Set W32_CHECKPOINT_BENCH=1 separately to measure 200 warm captures per size.
"""
from pathlib import Path
import os
import re
import subprocess

from test_w32_port import HERE, Writer, build, compilers, image


def test_checkpoint_workers(tmp_path, compilers):
    ws = image(tmp_path)
    media = tmp_path/"media"
    media.mkdir()
    (media/"sample.exe").write_bytes(ws.buf)
    writer = Writer(tmp_path/"src")
    writer.tables(ws, [0x101000, 0x101010, 0x101020], Path("sample.exe"))
    sources = build.runtime([])+[tmp_path/"src"/n for n in writer.hashes]+[HERE/"w32_checkpoint_mt.c"]
    bench = os.getenv("W32_CHECKPOINT_BENCH")
    reference = None
    for out, binary in compilers(tmp_path, [], sources, force_matrix=not bench):
        def run(*args):
            cmd = [binary, "--headless", "--fixed-clock", "1", "--addons", "off", "--trace-route",
                   "--image", tmp_path/"image.bin", "--media", media, "--save", out/"save", *args]
            result = subprocess.run(cmd, capture_output=True, text=True, cwd=tmp_path, timeout=90)
            log = result.stderr
            assert result.returncode == 0 and "hook_count=0" in log and "workers complete" in log, log[-3000:]
            return log

        if bench:
            for pages in (256, 512):
                log = run("--rewind-seconds", "60", "--dirty", str(pages))
                rows = re.findall(r"^checkpoint frame=.*?us=(\d+).*?state=(\d+).*?copied=(\d+) scan=(\d+) copy=(\d+)", log, re.M)
                assert len(rows) == 220, log[-3000:]
                print(out.name, pages, "state", rows[-1][1])
                for name, col in zip(("us", "copied", "scan", "copy"), (0, 2, 3, 4)):
                    data = sorted(int(r[col]) for r in rows[20:])
                    print(name, "p50/p95/p99/max", [data[i] for i in (99, 189, 197, 199)])
            continue
        for target in (0, 60, 121, 187, 119, 122):
            options = {119: "--fenced", 121: "--twice", 122: "--extra"}
            args = [options[target], "1"] if target in options else []
            log = run("--history-test", f"240,{target}", *args) if target else run("--rewind-seconds", "60")
            assert "workers complete pcm=8602efd9 xrgb=c1b5b301" in log
            frames = re.findall(r"^frame=(\d+) .*?xrgb=(\w+) .*?audio=(\w+)", log, re.M)
            if reference is None:
                reference = frames
                assert len(reference) == 252
            if target == 121:
                assert frames == reference[:240]+reference[121:193]+reference[65:]
                assert "checkpoint resume=60 target=65" in log and log.count("checkpoint resume=") == 2
            else:
                assert frames == (reference[:240]+reference[target:] if target else reference)
            if target == 119:
                assert "checkpoint skipped frame=60 " in log and "checkpoint skipped frame=120 " in log
                assert "checkpoint frame=180 " in log and "checkpoint resume=" not in log
                assert "rewind committed frame=119" in log
            elif target == 122:
                assert "checkpoint frame=120 " in log and "checkpoint resume=" not in log
                assert "rewind committed frame=122" in log
            elif target:
                assert f"checkpoint resume={target//60*60} target={target}" in log, log[-3000:]
                assert f"rewind committed frame={target}" in log
            print(out.name, target, re.search("workers complete.*", log)[0])
