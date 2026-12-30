"""Run the adjacent standalone MSVC test binaries from their scratch directory."""
import io
import json
import subprocess
import sys
import tempfile
import threading
import zipfile
from contextlib import redirect_stdout
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import scene_bundle


def log_tests():
    exe = Path("test_port_log.exe").resolve()
    with tempfile.TemporaryDirectory() as cwd:
        path = Path(cwd, "port.log")
        end = b"END: stopped\r\n"
        rows = [f"{i:04d}:{7:04096d}\r\n".encode() for i in range(300)]
        with subprocess.Popen([exe, "live"], cwd=cwd, stdout=subprocess.PIPE, stderr=subprocess.PIPE) as p:
            timer = threading.Timer(8, p.kill)
            timer.start()
            try:
                assert p.stderr.readline().strip() == b"produced"
                data, err = p.communicate(timeout=5)
                assert p.returncode == 0, err
                assert data == path.read_bytes() == b"".join(rows[:128]) + end
            finally:
                timer.cancel()
        # Leave the pipe completely unread through the stop. The file must still drain.
        with subprocess.Popen([exe, "stalled"], cwd=cwd, stdout=subprocess.PIPE) as p:
            try:
                assert p.wait(timeout=8) == 0
                assert path.read_bytes() == b"".join(rows[:128]) + b"CRASH: unresponsive launcher\r\n"
            finally:
                if p.poll() is None:
                    p.kill()
        for flags in (["--headless"], ["--fixed-clock", "1"], ["overflow"], ["exit"]):
            r = subprocess.run([exe, *flags], cwd=cwd, capture_output=True, timeout=10, check=True)
            data = path.read_bytes()
            if flags == ["overflow"]:
                assert b"[port_log: dropped " in data and data.endswith(b"CRASH: sentinel\r\n" + end)
            elif flags == ["exit"]:
                assert data == r.stdout == b"END: main returned\r\n"
            else:
                assert data == r.stdout == b"".join(rows) + end
    print("PASS: blocked file and pipe, lossless drain, overflow marker, crash tail, CRT exit, headless and fixed clock")


def validate(doc, lines):
    assert doc["format"] == "port_hitches_v1" and doc["hitches_seen"] == 3
    assert len(lines) == 2 and all(line.startswith("long tick:") for line in lines)
    assert "(poll" not in lines[0]
    assert "input 1.00 (poll 0.40, events 0.00, scan 0.00, pads 0.00, session 0.00, gamelog 0.60, rumble 0.00)" in lines[1]
    totals = dict(poll=0.799, events=0, scan=0, pads=0, session=0, gamelog=1.2, rumble=0)
    assert doc["input_bucket_totals_ms"] == totals
    assert doc["bucket_totals_ms"]["input"] == 2 and not totals.keys() & doc["bucket_totals_ms"].keys()
    assert doc["worst_draws"][0]["input_parts_ms"] == dict.fromkeys(totals, 0) | {"rumble": 1.5}
    for i, tick in enumerate(doc["worst_ticks"]):
        assert tick["parts_ms"] == {"input": (999+i)/1000, "cpu_other": (106001-i)/1000}
        assert tick["input_parts_ms"] == totals | {"poll": (399+i)/1000, "gamelog": 0.6}
    assert doc["recent_hitches"] == doc["worst_ticks"] + doc["worst_draws"]


def hitch_tests():
    r = subprocess.run([Path("test_hitches.exe").resolve()], capture_output=True, check=True, text=True)
    lines = r.stderr.splitlines()
    with zipfile.ZipFile(io.BytesIO(), "w") as z:
        z.writestr("perf/hitches.json", r.stdout)
        doc = scene_bundle.summary(z)["hitches"]
    validate(doc, lines)
    with redirect_stdout(io.StringIO()) as text:
        scene_bundle.print_hitches(doc)
    assert "input 1.0" in text.getvalue() and "gamelog" not in text.getvalue()
    for wrong in ("parts_ms", "input_parts_ms"):
        bad = json.loads(r.stdout)
        bad["worst_ticks"][0][wrong]["poll"] = 999
        try:
            validate(bad, lines)
        except AssertionError:
            continue
        raise AssertionError(f"accepted corrupt {wrong}")
    print("PASS: HI threshold, tick and draw schema, scene_bundle, 0/2 bad objects accepted")


if __name__ == "__main__":
    log_tests()
    hitch_tests()
