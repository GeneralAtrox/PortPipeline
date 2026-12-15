"""End-to-end fault controls. This file doubles as a tiny headless capture producer.

Only this producer knows the plant names. The real CLI measures its files,
process handles, timings and UDP peer results exactly as for a port.
"""
import hashlib
import json
import os
from pathlib import Path
import random
import socket
import struct
import subprocess
import sys
from tempfile import TemporaryDirectory
import time
import unittest
import wave

from PIL import Image

ROOT = Path(__file__).resolve().parents[1]
PLANTS = {
    "PLANT_AUDIO_CROWD_6DB": "1",
    "PLANT_AUDIO_GAP_15MS": "1",
    "PLANT_AUDIO_MUTED_CHANNEL": "1",
    "PLANT_AUDIO_CLIPPING": "1",
    "PLANT_SAVE_CORRUPT_CRASH": "5C",
    "PLANT_STEM_DEAD_MUTE": "1 stems",
    "PLANT_WIDE_4X3_SCISSOR": "2B",
    "PLANT_FLICKER_ABA": "2C",
    "PLANT_ADDONS_LEAK": "2D",
    "PLANT_PERF_20MS_SLEEP": "3",
    "PLANT_NET_VISIBILITY_LEAK": "4",
    "PLANT_RESOURCE_LEAK_HANDLE_OR_MEM": "5A",
    "PLANT_BOUNDARY_RETURN_PERTURB_LEAK": "5B",
}


def pcm(gain=1, gap=False, left=1):
    rng = random.Random(716)

    def sample(i):
        v = 0 if gap and 2800 <= i < 3520 else int(gain*rng.randint(-3500, 3500))
        v = max(-32767, min(32767, v))
        return struct.pack("<hh", left*v, v)

    return b"".join(map(sample, range(16000)))


SAVE = b"GOOD"*128


def save(fault):
    """A cartridge with one 512-byte save: written on a fresh start, read on every other."""
    folder = option("--save-dir")
    if not folder:
        return
    path = Path(folder)/"fixture.sav"
    if not path.is_file():
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(SAVE)
    elif fault == "PLANT_SAVE_CORRUPT_CRASH" and path.read_bytes() != SAVE:
        os._exit(3)


def option(key, default=None):
    return sys.argv[sys.argv.index(key)+1] if key in sys.argv else default


def peer(log, fault):
    host = option("--xbox-net-host")
    port = int(host or option("--xbox-net-join").split(":")[1])
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as udp:
        udp.settimeout(4)
        if host:
            udp.bind(("127.0.0.1", port))
            request, addr = udp.recvfrom(1024)
            udp.sendto(request, addr)
        else:
            udp.sendto(b"same inputs", ("127.0.0.1", port))
            request = udp.recv(1024)
    clock = os.getenv("DP_BOUNDARY_PERTURB") == "clock"
    if clock:
        log.write("QA boundary: clock\n")
    if fault == "PLANT_BOUNDARY_RETURN_PERTURB_LEAK":
        request += bytes([clock])
    if fault == "PLANT_NET_VISIBILITY_LEAK" and "net" in Path.cwd().parts:
        request += option("--msaa").encode()
    digest = hashlib.sha256(request).hexdigest()[:16]
    log.write(f"internal {option('--internal-res')} MSAA {option('--msaa')}\n")
    log.write(f"online: seat={int(not host)} ticks=120 hash={digest} checks=1 resyncs=0 jitter=0 barrier=1\n")


def produce():
    fault = os.getenv("QA_TEST_FAULT")
    with Path(option("--log")).open("w") as log:
        if "--xbox-net-frames" in sys.argv:
            return peer(log, fault)
        save(fault)
        handles = []
        if fault == "PLANT_RESOURCE_LEAK_HANDLE_OR_MEM":
            count = {"reload2": 24, "reload3": 48}.get(Path.cwd().name, 0)
            handles.extend(open(os.devnull, "rb") for _ in range(count))
            time.sleep(.08)
        if option("--audio-pcm"):
            gain = {"PLANT_AUDIO_CROWD_6DB": 2, "PLANT_AUDIO_CLIPPING": 12}.get(fault, 1)
            if option("--audio-stem") and fault != "PLANT_STEM_DEAD_MUTE":
                gain *= .7
            Path(option("--audio-pcm")).write_bytes(pcm(gain, fault == "PLANT_AUDIO_GAP_15MS",
                                                        int(fault != "PLANT_AUDIO_MUTED_CHANNEL")))
        for frame in option("--shot-frames", "").split(","):
            if not frame:
                continue
            picture = Image.new("RGB", (160, 90), (80, 80, 80))
            if fault == "PLANT_WIDE_4X3_SCISSOR" and option("--aspect"):
                picture.paste("black", (0, 0, 20, 90))
                picture.paste("black", (140, 0, 160, 90))
            if fault == "PLANT_FLICKER_ABA" and frame == "115":
                picture.paste("white", (20, 0, 50, 90))
            picture.save(f"shots/frame_{frame}.png")
        start = time.perf_counter()
        slow = fault == "PLANT_PERF_20MS_SLEEP"
        if slow:
            time.sleep(.020)
        ms = (time.perf_counter()-start)*1000
        log.write(f"play summary: make_ms 0.1/{ms:.3f}/{ms:.3f} fallback={int(slow)}\n")
        hooks = fault == "PLANT_ADDONS_LEAK" and option("--addons") == "off"
        log.write(f"addons: active 00000000, guest hooks {int(hooks)}\n")
        for handle in handles:
            handle.close()


class SweepPlants(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        sys.path.insert(0, str(ROOT))
        from tools.qa_baselines import capture
        parent = ROOT / "tests/.work"
        parent.mkdir(exist_ok=True)
        folder = TemporaryDirectory(dir=parent)
        cls.addClassCleanup(folder.cleanup)
        cls.tmp = Path(folder.name)
        manifest = dict(game="fixture", console="xbox", exe=str(Path(__file__).resolve()),
                        source=str(cls.tmp/"audio.pcm"), net=True, scenes=[
                            dict(id="arena", frame=120, fast=True, world=True, leak_limits={"handles": 12},
                                 stems=["music", "sfx", "voices"])])
        (cls.tmp/"fixture.json").write_text(json.dumps(manifest))
        (cls.tmp/"audio.pcm").write_bytes(pcm())
        Image.new("RGB", (160, 90), (80, 80, 80)).save(cls.tmp/"reference.png")
        with wave.open(str(cls.tmp/"reference.wav"), "wb") as stream:
            stream.setparams((2, 2, 48000, 0, "NONE", "not compressed"))
            stream.writeframes(pcm())
        capture(cls.tmp/"base/xbox/fixture/arena", "synthetic clean control", 120,
                cls.tmp/"reference.wav", cls.tmp/"reference.png")

    def sweep(self, fault=""):
        out = self.tmp/(fault or "clean")
        result = subprocess.run(
            [sys.executable, ROOT/"tools/qa_sweep.py", "--tier", "fast", "--game", "fixture",
             "--console", "xbox", "--scene", "arena", "--manifests", self.tmp,
             "--baselines", self.tmp/"base", "--out", out, "--timeout", "12"],
            env=dict(os.environ, QA_TEST_FAULT=fault), capture_output=True, text=True, timeout=60)
        self.assertEqual(result.returncode, int(bool(fault)), (result.stdout, result.stderr))
        report = json.loads((out/"qa_report.json").read_text(encoding="utf-8"))
        self.assertEqual(report["status"], "FAIL" if fault else "PASS", report)
        gates = report["scenes"][0]["gates"]
        self.assertEqual({k for k, v in gates.items() if v["status"] != "PASS"},
                         {PLANTS[fault]} if fault else set(), gates)
        if fault:
            self.assertEqual(gates[PLANTS[fault]]["status"], "FAIL")
            self.assertTrue(gates[PLANTS[fault]]["metrics"], gates)
        if fault == "PLANT_PERF_20MS_SLEEP":
            self.assertEqual(len(gates["3"]["issues"]), 2)
        self.assertTrue((out/"QA_REPORT.md").is_file())

    def test_promote(self):
        from tools import qa_promote
        from unittest.mock import patch
        root = self.tmp/"promotion"
        root.mkdir()
        dump = root/"20300101-120000.json"
        dump.write_text(json.dumps({"scene": {"frame": 88, "vblank": 100}}))
        dump.with_suffix(".ptrec").write_bytes(b"recording")
        dump.with_suffix(".state").write_bytes(b"state")
        with patch.object(qa_promote, "ROOT", root):
            row = qa_promote.promote(dump, "fixture", "from_f9", manifests=root, console="xbox")
            self.assertEqual(json.loads((root/"fixture.json").read_text())["scenes"], [row])
            self.assertEqual((root/row["replay"]).read_bytes(), b"recording")
            self.assertEqual((root/row["state"]).read_bytes(), b"state")
            with self.assertRaises(ValueError):
                qa_promote.promote(dump, "fixture", "from_f9", manifests=root)

    def test_clean(self):
        self.sweep()


for plant in PLANTS:
    setattr(SweepPlants, "test_"+plant, lambda self, name=plant: self.sweep(name))


if __name__ == "__main__":
    if "--iso" in sys.argv:
        produce()
    else:
        unittest.main()
