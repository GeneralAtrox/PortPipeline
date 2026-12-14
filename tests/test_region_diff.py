"""Synthetic regional fixtures. No original game media or third-party libraries needed."""
import contextlib
import hashlib
import io
import json
import random
import struct
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

from tools import region_diff as rd
from region_diff_assets import AKLZ, inspect, unpack
from region_diff_model import BLOCK, byte_delta
from region_diff_report import render


def rom(code, tag=b"SRAM_V113"):
    buf = bytearray(512)
    buf[160:178] = b"FIXTURE     " + code + b"XX"
    buf[178] = 150
    buf[189] = (-sum(buf[160:189])-25) & 255
    buf[256:256+len(tag)] = tag
    return buf


def disc(code=b"ABCE01", payload=b"asset", name=b"asset.bin"):
    buf = bytearray(0x4000)
    buf[:6] = code
    struct.pack_into(">I", buf, 28, 0xc2339f3d)
    buf[32:36] = b"Test"
    table = struct.pack(">9I", 1 << 24, 0, 3, 1 << 24, 0, 3, 4, 0x3000, len(payload))
    table += b"dir\0" + name + b"\0"
    struct.pack_into(">III", buf, 0x420, 0x1000, 0x2000, len(table))
    for i, start, addr, size in ((0, 256, 0x80003100, 8), (7, 264, 0x80004000, 8)):
        for index, v in ((i, start), (i+18, addr), (i+36, size)):
            struct.pack_into(">I", buf, 0x1000+4*index, v)
    struct.pack_into(">I", buf, 0x1100, 0x48000005)
    buf[0x2000:0x2000+len(table)] = table
    buf[0x3000:0x3000+len(payload)] = payload
    return buf


def entry(name, start, length, directory=False):
    n = 33+len(name)+(len(name) % 2 == 0)
    buf = bytearray(n)
    buf[0], buf[25], buf[32] = n, 2 if directory else 0, len(name)
    struct.pack_into("<I", buf, 2, start)
    struct.pack_into("<I", buf, 10, length)
    buf[33:33+len(name)] = name
    return buf


def iso(saturn=False, bias=0):
    buf = bytearray(24*2048)
    if saturn:
        buf[:16] = b"SEGA SEGASATURN "
        buf[32:56] = b"T-001     V1.00019960101"
        buf[64] = ord("E")
    else:
        buf[:16] = b"SEGA SEGAKATANA "
        buf[48:49] = b"U"
        buf[56:63] = b"0799A10"
        buf[64:88] = b"MK-001    V1.00019990101"
        buf[96:104] = b"BOOT.BIN"
    buf[32768:32774] = b"\1CD001"
    buf[32768+156:32768+190] = entry(b"\0", bias+20, 2048, True)
    records = entry(b"BOOT.BIN;1", bias+21, 4) + entry(b"FOLDER", bias+22, 2048, True)
    buf[40960:40960+len(records)] = records
    buf[43008:43012] = b"boot"
    record = entry(b"TEST.TXT;1", bias+23, 6)
    buf[45056:45056+len(record)] = record
    buf[47104:47110] = b"secret"
    return buf


def raw(buf):
    return b"".join(bytes(16) + buf[i:i+2048] + bytes(288) for i in range(0, len(buf), 2048))


def xbe():
    buf = bytearray(1024)
    buf[:4] = b"XBEH"
    struct.pack_into("<8I", buf, 0x104, 65536, 0, 0, 0, 0, 0x10200, 1, 0x10300)
    struct.pack_into("<I", buf, 0x208, 0x12340056)
    struct.pack_into("<4I", buf, 0x2a0, 1, 0, 1, 5)
    struct.pack_into("<6I", buf, 0x300, 4, 0x12000, 4, 0x3f0, 4, 0x10380)
    buf[0x380:0x385] = b".text"
    struct.pack_into("<II", buf, 0x160, 1, 0x10390)
    struct.pack_into("<8s4H", buf, 0x390, b"XAPI", 1, 0, 1234, 0)
    return buf


def xex():
    buf = bytearray(1024)
    buf[:4] = b"XEX2"
    struct.pack_into(">6I", buf, 16, 256, 2, 0x40006, 64, 0x200ff, 96)
    struct.pack_into(">4I4BI", buf, 64, 123, 0x12345678, 0, 0x1234, 0, 0, 1, 1, 5)
    struct.pack_into(">I8s4H", buf, 96, 20, b"D3D", 2, 0, 1234, 0)
    struct.pack_into(">II", buf, 256+0x180, 1, 0x21)
    return buf


def xiso(data):
    buf = bytearray(36*2048)
    buf[65536:65556] = buf[67564:67584] = b"MICROSOFT*XBOX*MEDIA"
    struct.pack_into("<II", buf, 65556, 33, 2048)
    struct.pack_into("<HHIIBB11s", buf, 67584, 0, 0, 34, len(data), 0, 11, b"default.xbe")
    buf[69632:69632+len(data)] = data
    return buf


class RegionDiff(unittest.TestCase):
    def setUp(self):
        self.stack = contextlib.ExitStack()
        self.addCleanup(self.stack.close)
        self.root = Path(self.stack.enter_context(tempfile.TemporaryDirectory()))

    def write(self, name, data):
        p = self.root / name
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_bytes(data)
        return p

    def load(self, name, data):
        return rd.read_media(self.stack, self.write(name, data))

    def test_gba_metadata(self):
        for tag in (b"FLASH_V123", b"FLASH512_V133", b"FLASH1M_V102", b"SRAM_F_V103", b"EEPROM_V125"):
            m = self.load(tag.decode()+".gba", rom(b"AAAP", tag))
            self.assertEqual((m.region, m.header["Save library"]), ("Europe", tag.decode()))
            self.assertIn("(valid)", m.header["Header checksum"])

    def test_cli_gba_public_outputs(self):
        a = self.write("personal.gba", rom(b"BYGE"))
        data = rom(b"BYGP")
        data[400:410] = b"secrettext"
        b = self.write("private.gba", data)
        out, js = self.root / "out.md", self.root / "out.json"
        rd.main([str(a), str(b), "--out", str(out), "--json", str(js)])
        text = out.read_text(encoding="utf8")
        report = json.loads(js.read_bytes())
        self.assertIn("12 differing bytes", text)
        self.assertIn("gba-45475942.sav", text)
        for value in ("secrettext", "personal.gba", str(self.root)):
            self.assertNotIn(value, text + str(report))
        self.assertEqual(report["comparisons"][0]["executable"]["ranges"], [[175,176],[189,190],[400,410]])

    def test_rounding(self):
        a = self.load("a.gba",rom(b"BYGE"))
        b = self.load("b.gba",rom(b"BYGP"))
        report = rd.compare([a,b])
        for m in report["builds"]:
            m["main_binary"]["size"] = 33554432
        self.assertIn("99.999994", render(report))

    def test_delta_boundaries(self):
        rng = random.Random(10)
        for n in (1, 10000, BLOCK+10):
            a, b = rng.randbytes(n), rng.randbytes(n+5)
            self.assertEqual(byte_delta(a, b)["differing_bytes"], sum(x != y for x,y in zip(a,b))+5)
        a = bytes(BLOCK-1)
        self.assertEqual(byte_delta(a+b"aa", a+b"bbb", True)["ranges"], [[BLOCK-1,BLOCK+2]])

    def test_gamecube(self):
        a = self.load("a.iso", disc())
        b = self.load("b.gcm", disc(b"ABCJ01", b"assets", b"ASSET.BIN"))
        p = rd.compare([a,b])["comparisons"][0]
        self.assertEqual(p["assets"]["counts"]["resized"], 1)
        self.assertEqual(p["assets"]["spelling"]["dir/asset.bin"], "dir/ASSET.BIN")
        self.assertEqual(p["executable"]["sections"], {".text0": 0, ".data0": 0})
        self.assertEqual(p["executable"]["functions"]["exact"], 1)
        self.assertEqual(b.region, "Japan")

    def test_partial_gamecube(self):
        builds = [self.load(str(i)+".iso", disc()[:end]) for i,end in enumerate((0x3001,0x3000,0x4000))]
        report = rd.compare(builds)
        self.assertEqual(len(report["comparisons"]), 3)
        self.assertEqual(builds[0].label, "USA 1")
        for p in report["comparisons"]:
            self.assertEqual(p["assets"]["counts"]["unreadable"], 1)
            self.assertFalse(p["assets"]["counts"]["modified"])
        self.assertIn("1 is partial", render(report))

    def test_gamecube_moves(self):
        a = self.load("a.iso", disc())
        b = self.load("b.iso", disc(name=b"renamed.bin"))
        stats = rd.compare([a,b])["comparisons"][0]["assets"]
        self.assertEqual(stats["moves"], [("dir/asset.bin","dir/renamed.bin")])
        self.assertEqual(stats["counts"]["left_only"], 1)

    def test_rvz(self):
        p = self.write("a.rvz", b"rvz")
        with patch("region_diff_nintendo.shutil.which", return_value=None):
            with self.assertRaisesRegex(ValueError, "dolphin-tool"):
                rd.read_media(self.stack,p)

        def convert(args, check):
            Path(args[args.index("-o")+1]).write_bytes(disc())
        with patch("region_diff_nintendo.shutil.which", return_value="tool"), \
             patch("region_diff_nintendo.subprocess.run", side_effect=convert):
            self.assertEqual(rd.read_media(self.stack,p).sha256, hashlib.sha256(disc()).hexdigest())

    def test_sega_mixed(self):
        for saturn in (False,True):
            base = "sat" if saturn else "dc"
            audio = b"!"*2352
            self.write(base+"/track one.bin", raw(iso(saturn)) + audio)
            a = self.load(base+"/a.cue", b'FILE "track one.bin" BINARY\nTRACK 01 MODE1/2352\n'
                          b'INDEX 01 00:00:00\nTRACK 02 AUDIO\nINDEX 01 00:00:24\n')
            self.write(base+"/cooked.bin", iso(saturn, 45000))
            self.write(base+"/audio.raw", audio)
            b = self.load(base+"/b.gdi", b"2\n1 45000 4 2048 cooked.bin 0\n2 45024 0 2352 audio.raw 0\n")
            report = rd.compare([a,b])
            self.assertEqual(report["comparisons"][0]["audio_equal"], [2])
            self.assertEqual(a.main, b"boot")
            self.assertEqual(a.files,b.files)
            self.assertEqual(len(a.files),2)
            self.assertNotIn("secret", json.dumps(report)+render(report))
            self.assertEqual(a.console,"Sega Saturn" if saturn else "Dreamcast")
            if not saturn:
                self.assertEqual(a.header["VGA flag"],"Set")

    def test_saturn_cdda1(self):
        cue = (b'FILE "disc.bin" BINARY\nTRACK 01 MODE1/2352\nINDEX 01 00:00:00\n'
               b'TRACK 02 AUDIO\nINDEX 00 00:00:24\nINDEX 01 00:00:25\n')
        audio = bytes(2352) + b"!" * (2 * 2352)

        def read(folder, start, sectors, name=b"CDDA1;1"):
            data = iso(saturn=True)
            struct.pack_into("<I", data, 32768+80, start+sectors)
            record = entry(name, start, sectors*2048)
            data[40960:43008] = record + data[40960:43008-len(record)]
            self.write(folder+"/disc.bin", raw(data) + audio)
            return self.load(folder+"/disc.cue", cue)

        for length in (1, 2):
            disc = read(str(length), 25, length)
            self.assertEqual(set(disc.files), {"BOOT.BIN", "FOLDER/TEST.TXT"})
            self.assertEqual(disc.tracks[1]["sha256"], hashlib.sha256(audio).hexdigest())
        self.assertIn("CDDA1", read("regular", 23, 1).files)
        for args in (("pregap", 24, 2), ("overrun", 25, 3), ("other", 25, 2, b"OTHER;1")):
            with self.assertRaisesRegex(ValueError, "outside track"):
                read(*args)

    def test_sega_displacement(self):
        data = bytes(range(128))
        self.assertEqual(rd.sega_blocks(data, data[:32]+b"xx"+data[32:]),
                         {"eligible": 4, "matched": 4, "stationary": 1})

    def test_gdi_multiple_data_tracks(self):
        data = iso(False,45000)
        self.write("a.bin",data[:21*2048])
        self.write("b.bin",data[21*2048:])
        m = self.load("tracks.gdi",b"2\n3 45000 4 2048 a.bin 0\n5 45021 4 2048 b.bin 0\n")
        self.assertEqual(m.files["FOLDER/TEST.TXT"]["size"],6)
        self.assertEqual(m.main,b"boot")

    def test_original_xbox(self):
        self.write("game/default.xbe", xbe())
        a = rd.read_media(self.stack,self.root/"game")
        b = self.load("disc.iso",xiso(xbe()))
        c = self.load("test.xbe",xbe())
        self.assertEqual(a.header["Title ID"],"12340056")
        self.assertEqual(a.executable["sdk"],["XAPI 1.0.1234"])
        self.assertEqual(a.files,b.files)
        self.assertEqual(b.executable["sections"],c.executable["sections"])
        self.assertIsNone(rd.compare([b,c])["comparisons"][0]["assets"])

    def test_xbox360(self):
        m = self.load("example.xex",xex())
        self.assertEqual(m.header["Title ID"],"00001234")
        self.assertEqual(m.executable["sdk"],["D3D 2.0.1234"])
        self.assertEqual(m.executable["sections"]["Pages 0"]["size"],131072)
        self.assertEqual(m.save["Savegame ID"],"00000005")

    def test_assets(self):
        tex = b"GVRT" + struct.pack("<I",12)+bytes(4)+struct.pack(">HH",4,8)+b"data"
        def pack(data):
            return AKLZ+struct.pack(">I",len(data))+b"".join(b"\xff"+data[i:i+8] for i in range(0,len(data),8))
        info = inspect(pack(tex),pack(tex+b"more"),".mld")
        self.assertEqual(info["textures"]["shared"],1)
        self.assertEqual(info["aklz"]["differing_bytes"],4)
        self.assertEqual(unpack(b"\x01A\xee\xf0",4),b"AAAA")
        self.assertEqual(unpack(b"\x01A\x01\x00",4,1),b"AAAA")
        def ghq(value):
            return struct.pack("<IIHIIH",10,21,0,1,1,0)+value
        self.assertEqual(inspect(ghq(b"a"),ghq(b"b"),".ghq")["archive"]["changed"],[0])

    def test_invalid(self):
        with self.assertRaises(ValueError):
            self.load("short.gba",b"")
        with self.assertRaises(ValueError):
            self.load("bad.gcm",disc()[:0x2001])
        with self.assertRaises(ValueError):
            rd.compare([self.load("a.gba",rom(b"BYGE")),self.load("b.iso",disc())])
        with self.assertRaises(SystemExit), contextlib.redirect_stderr(io.StringIO()):
            rd.main(["a.gba"])


if __name__ == "__main__":
    unittest.main()
