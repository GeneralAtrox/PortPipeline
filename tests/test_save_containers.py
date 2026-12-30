"""Layer A invariants, corruption plants and optional read-only archive cross-checks.

Nearest existing: tests/test_save_sweep_diverse.py - tests field mutation and sweep planning.
"""
import hashlib
import hmac
import os
import struct
import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / "tools"), str(ROOT / "targets/xbox360_ppc/tools")]
import save_containers as c
from save_sweep_schema import Grammar
from save_sweep_seal import crc16_ccitt
from stfs import BLOCK, Package, PackageError

REF = Path(os.environ.get("PHANGRADE_REFERENCE_SAVES", "reference-saves-not-set"))


def flip(raw, pos):
    b = bytearray(raw)
    b[pos] ^= 1
    return bytes(b)


def test_crc_and_dci():
    assert crc16_ccitt(b"123456789") == 0x31c3
    buf = bytearray(1024)
    struct.pack_into("<4HI", buf, 64, 1, 0, 0, 0, 100)
    sealed = c.seal_vms(bytes(buf), zero=False)
    grammar = Grammar({"schema_version": 1, "save_format": {"container": "binary_file"},
                       "checksum": {"algorithm": "crc16_ccitt", "target": 70, "end": 740}}, ROOT)
    assert grammar.encode(buf) == sealed
    assert grammar.encode(sealed) == sealed
    assert c.inspect_vms(flip(sealed, 739))["verified"] is False
    assert c.inspect_vms(flip(sealed, 740))["verified"]
    assert c.inspect_vms(bytes(buf))["verified"] is None
    with pytest.raises(ValueError):
        c.VMUFile.from_vms(flip(sealed, 639), "BAD")
    a = c.VMUFile.from_vms(sealed, "A")
    b = c.VMUFile.from_vms(sealed, vmi=c.VMUFile.from_vms(sealed, "B").vmi())
    assert c.VMUFile.from_dci(a.dci()) == a
    card = c.pack_vmu([a, b])
    assert [x.name for x in c.unpack_vmu(card)] == [b"A", b"B"]
    with pytest.raises(ValueError):
        c.unpack_vmu(flip(card, 254 * 512 + 199 * 2))
    with pytest.raises(ValueError):
        c.pack_vmu([a, a])
    with pytest.raises(ValueError):
        c.VMUFile.from_vms(sealed, vmi=a.vmi()[:-1])
    struct.pack_into("<I", buf, 72, 0)
    header = c.seal_vms(bytes(buf) + b"Z" * 8192, zero=False)
    info = c.inspect_vms(header)
    assert (info["mode"], info["crc_end"], info["payload_offset"], info["payload_size"]) == (
        "header", 640, 1024, 8192)
    assert c.inspect_vms(flip(header, 1024))["verified"]


@pytest.mark.parametrize("cart", [False, True])
def test_bup(cart):
    data = b"a" * 513
    d = struct.pack(">12s11sBIIH", b"TEST", b"save", 1, 100, 513, 0)
    bup = c.pack_bup(d, data)
    assert c.unpack_bup(bup) == (d, data)
    sbup = c.pack_sbup([c.unpack_bup(bup)], cart=cart)
    assert sbup[:8] == b"SBUP\0\0\0\1"
    entry, payload = c.unpack_sbup(sbup, cart=cart)[0]
    assert payload == data and int.from_bytes(entry[-2:], "big") == (3 if cart else 10)
    assert c.pack_sbup([c.unpack_bup(c.pack_bup(entry, data))], cart=cart) == sbup
    for raw in [sbup[:-1], sbup + b"0", flip(sbup, 41), flip(sbup, 45), flip(sbup, 7)]:
        with pytest.raises(ValueError):
            c.unpack_sbup(raw, cart=cart)
    for raw in [bup[1:], flip(bup, 47), flip(bup, 48)]:
        with pytest.raises(ValueError):
            c.unpack_bup(raw)


def test_notes():
    blank = c.format_mpk()
    entry = b"TEST01" + bytes(10) + b"\x21" * 16
    first = c.inject_note(blank, entry, bytes(512), channel=2)
    assert first[:65536] == blank[:65536] and first[98304:] == blank[98304:]
    bank = first[65536:98304]
    assert bank[257] == (121 * 3 + 6 + 1) & 255
    assert bank[256:512] == bank[512:768]
    assert bank[774:777] == b"\0\5\2"
    assert c.unpack_mpk(first, 2)[0][1] == bytes(512)
    replaced = c.inject_note(bank, entry, b"x" * 256, slot=0)
    assert c.unpack_mpk(replaced)[0][1] == b"x" * 256
    for off in [32, 257, 512, 775]:
        with pytest.raises(ValueError):
            c.unpack_mpk(flip(bank, off))
    with pytest.raises(ValueError):
        c.unpack_mpk(bank[:776] + b"\0" + bank[777:])
    with pytest.raises(ValueError):
        c.inject_note(bank, entry, bytes(123 * 256))


def test_gci():
    header = b"TEST01" + bytes(58)
    raw = c.pack_gci(header, bytes(16384))
    assert raw[56:58] == b"\0\2"
    assert c.pack_gci(*c.unpack_gci(raw)) == raw
    with pytest.raises(ValueError):
        c.unpack_gci(flip(raw, 57))


@pytest.mark.parametrize("kind", ["vmu", "dci", "gci", "sbup", "bup", "mpk", "trailer"])
def test_export_import(kind, tmp_path):
    save = c.VMUFile.from_vms(bytes(512), "DATA")
    entry = struct.pack(">12s11sBIIH", b"GAME", b"save", 1, 100, 8, 2)
    raw = {"vmu": c.pack_vmu([save]), "dci": save.dci(), "gci": c.pack_gci(bytes(64), bytes(8192)),
           "sbup": c.pack_sbup([(entry, bytes(8))]), "bup": c.pack_bup(entry, bytes(8)),
           "mpk": c.inject_note(c.format_mpk(), b"TEST01" + bytes(26), bytes(512)),
           "trailer": c.xbox_resign(bytes(35), "trailer")}[kind]
    source = tmp_path / "input"
    source.write_bytes(raw)
    folder, output = tmp_path / "export", tmp_path / "output"
    c.main([str(source), "--kind", kind, "--unpack", str(folder)])
    c.main([str(folder), "--kind", kind, "--pack", str(output)])
    assert output.read_bytes() == raw


def test_virtual_hmac():
    data = b"test"
    digest = hmac.digest(bytes(16), data, "sha1")
    for kind, prefix, suffix in [("header", struct.pack("<I", 28), b""),
                                  ("framed", b"AAAA\4\0\0\0", b"ZZZZ\x14\0\0\0"),
                                  ("trailer", b"", b"")]:
        raw = prefix + (bytes(20) + data if kind == "header" else data + suffix + bytes(20))
        sealed = c.xbox_resign(raw, kind)
        assert digest in sealed and c.xbox_verify(sealed, kind)
        assert not c.xbox_verify(flip(sealed, len(prefix)), kind)
        assert c.xbox_resign(sealed, kind) == sealed
    assert c.xbox_resign(data, "raw") == data and c.xbox_verify(data, "raw") is None
    with pytest.raises(ValueError):
        c.xbox_resign(data, "header")


def test_xcontent(tmp_path):
    record = c.xcontent_record("Package", "Test \u2603")
    files = {"a/b": b"test"}
    root = c.pack_xcontent(tmp_path, record, files)
    assert len(record) == 308 and c.unpack_record(record)["display"] == "Test \u2603"
    assert c.unpack_xcontent(root) == (record, files)
    with pytest.raises(ValueError):
        c.pack_xcontent(tmp_path, c.xcontent_record("Bad", "Bad"), {"../x": b""})
    assert not (tmp_path / "Bad").exists()


def sha(data):
    return hashlib.sha1(data).digest()


def build_con():
    # L1 copy 1 selects L0 copies 0 and 1. A nonconsecutive member crosses the boundary.
    pages = [bytearray(BLOCK) for _ in range(177)]
    pages[2][:4] = b"data"
    pages[2][40:44] = b"\4\2\0\0"
    pages[2][47:56] = b"\1\0\0\xff\xff" + struct.pack(">I", BLOCK + 1)
    pages[3][0], pages[176][0] = 65, 66
    for h, ix, src, nxt in [(0, 0, 2, 0xffffff), (0, 1, 3, 170), (175, 0, 176, 0xffffff)]:
        pages[h][ix*24:ix*24+24] = sha(pages[src]) + b"\x80" + nxt.to_bytes(3, "big")
    pages[173][:21] = sha(pages[0]) + b"\x80"
    pages[173][24:45] = sha(pages[175]) + b"\xc0"
    head = bytearray(BLOCK)
    head[:4] = b"CON "
    struct.pack_into(">II", head, 0x340, BLOCK, 1)
    head[0x379:0x37e] = b"\x24\0\2\1\0"
    head[0x381:0x399] = sha(pages[173]) + struct.pack(">I", 171)
    head[0x32c:0x340] = sha(head[0x344:])
    return bytes(head) + b"".join(pages)


def check_con(path, tmp_path):
    pkg = Package(path)
    with pkg.fh:
        folder = pkg.stage(pkg.title_id, tmp_path / "extract")
        record, files = c.unpack_xcontent(folder)
        assert c.unpack_record(record)["name"] == path.name
        assert pkg.repack(files) == path.read_bytes()
        key, data = next(iter(files.items()))
        assert pkg.read(pkg.find(key)) == data
        edited = flip(data, len(data) - 1)
        dest = tmp_path / "updated"
        dest.write_bytes(pkg.repack({key: edited}))
        with pytest.raises(PackageError):
            pkg.repack({key: edited[:-1]})
    changed = Package(dest)
    with changed.fh:
        staged = changed.stage(changed.title_id, tmp_path / "edited")
        assert c.unpack_xcontent(staged)[1][key] == edited
    return files


def test_two_parent_levels():
    # A sparse file object selects the inactive-numbered copies at both boundaries.
    class HashPages:
        def seek(self, offset):
            self.offset = offset

        def read(self, size):
            assert size == 1
            return b"\x40" if self.offset in (29243 * BLOCK + 44, 29245 * BLOCK + 20) else b"\0"

    pkg = Package.__new__(Package)
    pkg.sex, pkg.separation, pkg.allocated = 1, 2, 28901
    pkg.first, pkg.fh = 0, HashPages()
    assert pkg._level2() == 29243
    assert pkg._level1(28900) == 29245
    assert pkg.active_hash_block(28900) == 29247
    assert pkg.data_block(28900) == 29248
    assert list(pkg._parents())[-1] == (29243, 0x381)


def test_con(tmp_path):
    path = tmp_path / "synthetic"
    raw = build_con()
    path.write_bytes(raw)
    assert check_con(path, tmp_path)["data"] == b"A" + bytes(4095) + b"B"
    for page in [173, 175, 176]:
        path.write_bytes(flip(raw, (1 + page) * BLOCK))
        pkg = Package(path)
        with pkg.fh, pytest.raises(PackageError):
            pkg.stage(pkg.title_id, tmp_path / "bad")


@pytest.mark.skipif(not (REF / "dreamcast").exists(), reason="optional VMU corpus")
def test_archived_vmu():
    modes = set()
    for p in (REF / "dreamcast").rglob("*"):
        ext = p.suffix.lower()
        if ext == ".vmi":
            sidecar = c.inspect(p)
            if not p.with_suffix(".vms").exists():
                data = [c.VMUFile.from_dci(q.read_bytes()) for q in p.parent.glob("*.dci")]
                assert any(x.name == sidecar["name"].encode("latin1") and len(x.data) == sidecar["size"] for x in data)
            continue
        if ext == ".vms":
            meta = p.with_suffix(".vmi").read_bytes()
            f = c.VMUFile.from_vms(p.read_bytes(), vmi=meta)
            assert f.vmi(template=meta) == meta
        elif ext == ".dci":
            f = c.VMUFile.from_dci(p.read_bytes())
            assert f.dci() == p.read_bytes()
        elif ext == ".bin":
            files = c.unpack_vmu(p.read_bytes())
            assert c.unpack_vmu(c.pack_vmu(files)) == files
            continue
        else:
            continue
        info = c.inspect_vms(f.data)
        modes.add(info["mode"])
        assert info["verified"] is not False
        assert c.seal_vms(f.data) == f.data
        assert c.unpack_vmu(c.pack_vmu([f])) == [f]
        if p.name == "evolution-1999.154.dci":
            assert info["crc"] == 0x7b45 and info["crc_end"] == 3848
            assert sum(f.data[640:640+0xc84]) & 65535 == 0xd99d
    assert modes == {"standard", "header", "zero"}


@pytest.mark.skipif(not (REF / "xbox").exists(), reason="optional UDATA corpus")
def test_archived_udata():
    layouts = {"Deathrow": "framed", "PhantomCrash": "raw", "NHLHitz2003": "trailer", "MechAssault": "header"}
    seen = set()
    for path in (REF / "xbox").rglob("*"):
        if not path.is_file() or path.suffix.lower() in (".xbx", ".ini"):
            continue
        layout = layouts[path.relative_to(REF / "xbox").parts[0]]
        seen.add(layout)
        raw = path.read_bytes()
        sealed = c.xbox_resign(raw, layout)
        if layout == "raw":
            assert raw == sealed
        else:
            assert not c.xbox_verify(raw, layout)
            assert c.xbox_verify(sealed, layout)
            assert c.xbox_resign(sealed, layout) == sealed
    assert seen == set(layouts.values())


@pytest.mark.skipif(not (REF / "gamecube").exists(), reason="optional GCI corpus")
def test_archived_gci():
    raw = next((REF / "gamecube").rglob("*.gci")).read_bytes()
    assert c.pack_gci(*c.unpack_gci(raw)) == raw
    schema = {"schema_version": 1, "save_format": {"container": "gci"},
              "checksum": {"algorithm": "xor32_be", "start": 0x1480, "end": 0x467c, "target": 0x467c}}
    assert Grammar(schema, ROOT).encode(raw) == raw


SC4 = REF / "xbox360/SoulcaliburIV/SC4SaveData"


@pytest.mark.skipif(not SC4.exists(), reason="optional CON corpus")
def test_archived_con(tmp_path):
    assert len(check_con(SC4, tmp_path)["savedata.bin"]) == 813692
