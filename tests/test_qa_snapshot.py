"""Synthetic QASNAP01 producer/consumer checks and paused-helper integration."""
import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest

from tools.qa import lockstep_snapshot_runner as runner
from tools.qa.emu_parity_diff import pixels

ROOT = Path(__file__).resolve().parents[1]


@unittest.skipUnless(sys.platform == "win32", "Dreamcast kit requires MSVC x86")
class Snapshot(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cfg = ROOT / "config.local.json"
        vc = (json.loads(cfg.read_text(encoding="utf-8-sig")).get("vcvars") if cfg.exists() else None)
        if not vc or not (vcvars := Path(vc).with_name("vcvars32.bat")).is_file():
            raise unittest.SkipTest("no local MSVC x86 toolchain")
        temp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(temp.cleanup)
        cls.work = Path(temp.name)
        cls.exe = cls.work / "fixture.exe"
        (cls.work / "port_config.h").write_text(
            '#define PORT_GAME_ID "Fixture"\n#define PORT_IMAGE_BASE 0x8c010000u\n'
            '#define PORT_ENTRY_ADDR 0x8c010000u\n#define PORT_QA_TX_ONLY 1\n')
        dirs = ("port/base", "port/runtime", "port/pvr", "targets/dreamcast_sh4/runtime_rd")
        sources = ("tests/qa_snapshot_fixture.c", "port/base/qa_export.c", "port/base/qa_snapshot.c", "port/base/path_utf8.c",
                   "port/base/qa_export_gpu.c", "port/base/scene_host.c", "port/base/frame_capture.c",
                   "port/base/zip_mem.c", "port/base/zip_deflate.c",
                   "port/runtime/dc_qa_snapshot.c", "port/pvr/pvr_gpu_pack.c")
        cmd = ["cl", "/nologo", "/W4", "/WX", "/std:c11", "/O2", "/Gy", "/utf-8", "/I.",
               *("/I" + str(ROOT / d) for d in dirs), *(ROOT / src for src in sources),
               "/Fefixture.exe", "/link", "/WX", "/OPT:REF", "/LARGEADDRESSAWARE",
               "/DYNAMICBASE:NO", "/BASE:0x5a000000", "shell32.lib", "d3d11.lib", "user32.lib"]
        bat = cls.work / "build.bat"
        bat.write_text(f'@call "{vcvars}" >nul\n@' + subprocess.list2cmdline(cmd) + "\n")
        subprocess.run(["cmd.exe", "/d", "/c", bat], cwd=cls.work, check=True)

    def capture(self, tier):
        path = self.work / (tier + ".qasnap")
        subprocess.run([self.exe, tier, f"60:{path}"], check=True)
        rtc, tape = runner.snapshot_info(path, 60, 2, tier)
        self.assertEqual(rtc, 946684801)
        self.assertEqual(tape[:8], b"PORTREC1")
        data = path.read_bytes()
        chunks = {}
        for i in range(runner.HEADER.unpack_from(data)[7]):
            tag, _, _, region, offset, size, raw = runner.CHUNK.unpack_from(data, 64 + i*32)
            self.assertEqual((offset % 16, size), (0, raw))
            chunks[tag.rstrip(b"\0"), region] = data[offset:offset+size]
        return path, chunks

    def test_native_window(self):
        bundle = self.work / "native"
        subprocess.run([self.exe, "window", bundle], check=True)
        meta = json.loads((bundle / "meta.json").read_text())
        self.assertTrue(meta["complete"])
        self.assertEqual(meta["dropped_events"], 0)
        self.assertEqual(meta["snapshot_base_vblank"], 60)
        self.assertEqual(meta["determinism"]["rtc_seed"], 946684801)
        self.assertEqual(meta["vblanks_simulated"], 2)
        for name in ("draws", "vblank_digests"):
            records = (bundle / (name + ".jsonl")).read_text().splitlines()
            self.assertEqual([json.loads(line)["vblank"] for line in records], [1] + [2]*(50 if name == "draws" else 1))
        folder = bundle / "passes/frame_000002"
        doc = json.loads((folder / "passes.json").read_text())
        self.assertTrue(doc["complete"])
        self.assertEqual(doc["requested_frame_vblank"], 2)
        rows = doc["passes"]
        self.assertEqual([p["kind"] for p in rows],
                         ["bg_clear", "opaque", "punch_through", "modvol", "translucent", "present"])
        self.assertEqual([p["draws_in_pass"] for p in rows], [0, 1, 0, 0, 49, 0])
        black, red, green = bytes(3), bytes([255, 0, 0]), bytes([0, 255, 0])
        for i, rgb in enumerate([black, red, red, red, green, green]):
            self.assertEqual(rows[i]["file"], f"pass_{i:02}.png")
            self.assertEqual(pixels(folder / rows[i]["file"]), ((2, 2), rgb * 4))
        self.assertEqual(struct.unpack("<4h", (bundle / "audio.wav").read_bytes()[44:]), (61, 0, 62, 0))

    def test_machine(self):
        _, chunks = self.capture("machine")
        self.assertEqual(struct.unpack_from("<I", chunks[b"MMIO", 0], 0x8044), (0x00800005,))
        self.assertEqual(struct.unpack_from("<I", chunks[b"MMIO", 0], 0x80d0), (0x100,))
        self.assertEqual(chunks[b"RAM0", 0][65536:65552], b"\x55"*9 + b"\0" + b"\x79"*5 + b"*")
        self.assertEqual(struct.unpack_from("<III", chunks[b"CPU0", 0], 60),
                         (0x8c00f400, 0x8c010010, 0x8c010014))

    def test_gpu_and_seal(self):
        path, chunks = self.capture("gpupack")
        for i in range(2):
            mmio = chunks[b"MMIO", i]
            self.assertEqual(len(mmio), 65536)
            self.assertEqual(struct.unpack_from("<I", mmio, 0x8044)[0], (0x00800005, 5)[i])
            self.assertEqual(struct.unpack_from("<I", mmio, 0x80d0)[0], (0x100, 0x110)[i])
            self.assertEqual(len(chunks[b"GPU0", i]), 356)
            self.assertEqual(chunks[b"VRAM", i][0], i+3)
            self.assertEqual(chunks[b"ARAM", i][0], i+41)
            self.assertEqual(struct.unpack_from("<4I", chunks[b"FIFO", i], 0),
                             (0x41544344, 2, 61+i, 1-i))
        self.assertEqual(chunks[b"FIFO", 0][4472+28], 99)
        tape = runner.slice_inputs(chunks[b"PADS", 0], 0, 2)
        self.assertEqual(struct.unpack_from("<III", tape, 16), (0, 0, 3))
        self.assertEqual(struct.unpack_from("<III", tape, 32), (1, 1, 4))
        with path.open("r+b") as f:
            f.seek(-33, 2)
            f.write(b"\xff")
        with self.assertRaisesRegex(ValueError, "SHA-256"):
            runner.snapshot_info(path, 60, 2, "gpupack")

    def test_xbox_pack(self):
        path = self.work / "xbox.qasnap"
        subprocess.run([self.exe, "xbox", f"60:{path}"], check=True)
        self.assertEqual(runner.snapshot_info(path, 60, 2, "gpupack", "xbox"), (946684801, b""))
        with self.assertRaisesRegex(ValueError, "header"):
            runner.snapshot_info(path, 60, 2, "gpupack")
        with path.open("r+b") as f:
            f.seek(-33, 2)
            f.write(b"\xff")
        with self.assertRaisesRegex(ValueError, "SHA-256"):
            runner.snapshot_info(path, 60, 2, "gpupack", "xbox")

    def test_partial_does_not_replace(self):
        path = self.work / "keep.qasnap"
        path.write_bytes(b"old")
        subprocess.run([self.exe, "partial", path], check=True)
        self.assertEqual(path.read_bytes(), b"old")
        self.assertFalse(list(self.work.glob("*.tmp")))

    def test_paired_processes(self):
        script = self.work / "process.py"
        script.write_text(FAKE, encoding="utf-8")
        out = self.work / "run"
        cmd = [sys.executable, runner.__file__, "--port", sys.executable, "--helper", sys.executable,
               "--port-arg", script, "--helper-arg", script, "--disc", "test.gdi", "--out", out,
               "--vblank", "60", "--frames", "2"]
        proc = subprocess.run(cmd, capture_output=True, text=True)
        self.assertEqual(proc.returncode, 1, proc.stdout + proc.stderr)
        result = json.loads((out / "summary.json").read_text())
        self.assertEqual(result["first_diverging_vblank"], 62)
        self.assertEqual(result["differences"]["pass"]["role"], "opaque")
        self.assertIn("DIVERGED", (out / "summary.md").read_text())
        helper = self.work / "paired.state"
        helper.write_bytes(b"Flycast")
        cmd[cmd.index(out)] = self.work / "state"
        proc = subprocess.run([*cmd, "--helper-state", helper], capture_output=True, text=True)
        self.assertEqual(proc.returncode, 1, proc.stdout + proc.stderr)
        report = json.loads((self.work / "state/summary.json").read_text())
        self.assertIn("sim", report["checked"])
        cmd[cmd.index(self.work / "state")] = self.work / "xbox"
        proc = subprocess.run([*cmd, "--console", "xbox"], capture_output=True, text=True)
        self.assertEqual(proc.returncode, 1, proc.stdout + proc.stderr)
        report = json.loads((self.work / "xbox/summary.json").read_text())
        self.assertEqual((report["checked"], report["first_diverging_vblank"]), (["passes", "frames", "draws"], 62))


FAKE = r'''
from pathlib import Path
import json, sys, subprocess, wave
sys.path.insert(0, "port/tools")
from dpimg import Image

def arg(key):
    return sys.argv[sys.argv.index(key)+1]

helper = "--qa-step-frames" in sys.argv
if helper:
    assert arg("--qa-step-frames") == "2"
    if "--qa-start-paused" not in sys.argv:  # Xbox: the pack alone, no disc or tape
        assert (arg("--qa-vblanks"), arg("--qa-export"), sys.argv[-1]) == ("2", "meta,frames,draws,passes", "2")
        assert Path(arg("--qa-load-snapshot")).read_bytes()[:8] == b"QASNAP01" and "--qa-input" not in sys.argv
    elif "--qa-load-state" in sys.argv:
        assert Path(arg("--qa-load-state")).read_bytes() == b"Flycast"
        assert arg("--qa-rtc-seed") == "946684801"
    else:
        assert Path(arg("--qa-load-snapshot")).is_file()
        assert Path(arg("--qa-input")).read_bytes()[:8] == b"PORTREC1"
else:
    assert arg("--qa-start-vblank") == "60"
    if "--state-save" in sys.argv:
        assert arg("--state-save") == "60:1"
        state = Path(arg("--data-directory")) / "states/slot1.state"
        state.parent.mkdir()
        state.write_bytes(b"PGSTATE")
    else:
        mode, key = ("xbox", "--qa-emit-snapshot") if "--qa-emit-snapshot" in sys.argv else ("gpupack", "--qa-dump-snapshot")
        subprocess.run([Path(__file__).with_name("fixture.exe"), mode, arg(key)], check=True)
root = Path(arg("--qa-export-dir" if helper else "--qa-export"))
assert arg("--qa-pass-dump-frame") == "2"
passes = root / "passes/frame_000002"
passes.mkdir(parents=True)
(root / "frames").mkdir()
(root / "meta.json").write_text(json.dumps(dict(schema="phangrade.emu_export.v1", complete=True,
    determinism=dict(rtc_seed=946684801), dropped_events=0, snapshot_base_vblank=60,
    vblanks_simulated=2, vblanks_captured=[1,2])))
(root / "vblank_digests.jsonl").write_text("".join(json.dumps(dict(vblank=i, audio={"samples_total":i}))+"\n"
                                                   for i in (1, 2)))
for i in (1, 2):
    Image.new("RGB", (2,2)).save(str(root / "frames" / f"frame_{i:06}.png"))
Image.new("RGB", (2,2), (255*helper,0,0)).save(str(passes / "pass_00.png"))
(passes / "passes.json").write_text(json.dumps(dict(passes=[dict(index=0, kind="opaque", file="pass_00.png")])))
(root / "draws.jsonl").write_text('{"vblank":2,"n":0,"k":"draw"}\n')
with wave.open(str(root / "audio.wav"),"wb") as f:
    f.setparams((2,2,44100,0,"NONE",""))
    f.writeframes(bytes(8))
'''
