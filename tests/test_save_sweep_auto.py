"""Exercise discovery through sealed, reopened mounts without launching games.

Nearest existing: tests/test_save_synthesis.py - starts with a bound schema and one file.
"""
import hashlib
import json
import os
import random
import struct
import sys
import zlib
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import save_bootstrap as boot
import save_containers as c
from save_layers import Layer
from save_sweep import main
from save_sweep_schema import Grammar, offset
from save_sweep_seal import seal

REF = Path(os.environ.get("PHANGRADE_REFERENCE_SAVES", "reference-saves-not-set"))


def put(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    if isinstance(data, bytes):
        path.write_bytes(data)
    else:
        path.write_text(json.dumps(data), encoding="utf-8")
    return str(path)


def fixture(tmp, console, **spec):
    game = tmp / "game"
    put(game / "port/game.json", dict(id="TEST", target=console))
    args = ["--auto-discover", "--game-dir", str(game), "--out", str(tmp / "out")]
    if spec:
        args += ["--schema", put(tmp / "rules.json", dict(schema_version=2, **spec))]
    return args


def read(path):
    return json.loads(path.read_bytes())


def check(tmp_path):
    root = tmp_path / "out"
    path = root / "discovery/schema.json"
    schema = read(path)
    assert schema["schema_version"] == 2 and "draft" not in schema
    assert main(["validate", "--schema", str(path)]) == 0
    assert not (root / "coverage.json").exists()
    cases = read(root / "plan/manifest.json")["cases"]
    g = Grammar(schema, path.parent)
    outputs = {}
    for row in cases:
        mount = root / "plan" / row["path"]
        data = Layer(g, mount).raw
        g.validate_base(data)
        assert hashlib.sha256(data).hexdigest() == row["file_sha256"]
        outputs[row["id"]] = (mount, data)
    return schema, outputs


def payload(i, size=256):
    raw = bytes([i]) + random.Random(41).randbytes(size - 5)
    return raw + struct.pack(">I", zlib.crc32(raw))


def test_cold_start(tmp_path, monkeypatch):
    args = fixture(tmp_path, "gba_arm7")
    (tmp_path / "game/progress.c").write_text("""
void save_progress() {
    int unlocked = file_bytes[0];
    SRAM_Write(file_bytes, 256);
}
""")
    # Run a script as the port process, retaining real argument formatting, timeout and cwd isolation.
    script = tmp_path / "port.py"
    script.write_text("""
from pathlib import Path
import sys
def arg(name):
    return sys.argv[sys.argv.index(name) + 1]
assert '--headless' in sys.argv and '--live-input' not in sys.argv
assert arg('--fixed-clock') == '1' and arg('--input') == 'A@9'
save = Path(arg('--save-dir'))
assert not list(save.iterdir())
(save / 'gba-TEST.sav').write_bytes({600: %r, 660: %r}[int(arg('--frames'))])
Path(arg('--trace-save-io')).write_text('{"op":"write","console":"gba","offset":0,"size":256}\\n')
""" % (payload(0), payload(7)))
    command = boot.command
    monkeypatch.setattr(boot, "command", lambda *a, **kw: ["{exe}", str(script), *command(*a, **kw)[1:]])
    assert main(["plan", *args, "--exe", sys.executable, "--bootstrap-input", "A@9"]) == 0
    schema, outputs = check(tmp_path)
    assert schema["bootstrap"]["method"] == "headless"
    assert read(tmp_path / "out/discovery/checksum_solution.json")["samples"] == 2
    assert outputs["baseline_fresh_s0"][1] == payload(0)
    assert outputs["unlock_all"][1] == payload(7)
    assert outputs["unlock_all"][0].name == "gba-TEST.sav"
    assert not list((tmp_path / "out").rglob("process.log"))


def card(data):
    image = bytearray(b"\xff" * (6 * 8192))
    entry = bytearray(data[:64])
    struct.pack_into(">H", entry, 54, 5)
    image[8192:8192+64] = entry
    image[5*8192:] = data[64:]
    for start, end, target in [(8192, 16380, 16380), (24580, 32768, 24576)]:
        seal(image, dict(algorithm="gc_card_dual_sum16_be", start=start, end=end, target=target), offset, None)
    return bytes(image)


def sample(tmp, console, i):
    post = tmp / str(i)
    data = payload(i)
    if console == "saturn":
        entry = b"TEST" + bytes(24) + struct.pack(">IH", len(data), 5)
        return put(post / "test.bup", c.pack_bup(entry, data)), 0
    if console == "n64":
        return put(post / "game.mpk", c.inject_note(c.format_mpk(), b"TEST01" + bytes(26), data, slot=2)), 0
    if console == "xbox":
        path = post / "UDATA/00000001/SLOT/progress.bin"
        put(path.with_name("SaveMeta.xbx"), b"title")
        put(path.parent.parent / "TitleMeta.xbx", b"game")
        return put(path, c.xbox_resign(data + bytes(20), "trailer")), 0
    if console == "xbox360":
        return str(c.pack_xcontent(post, c.xcontent_record("User", "Test"), {"data": data, "keep": b"x"})), 0
    if console == "dreamcast":
        vms = c.seal_vms(bytes(72) + struct.pack("<I", 256) + bytes(52) + data + bytes(128), zero=False)
        files = [c.VMUFile.from_vms(vms, name) for name in ("FILE", "SECOND")]
        return put(post / "vmu_save_A1.bin", c.pack_vmu(files)), 128
    if console == "gamecube":
        gci = c.pack_gci(b"TEST01\0\0FILE" + bytes(52), payload(i, 8192))
        return put(post / "MemoryCardA.raw", card(gci)), 64
    return put(post / (console + "-TEST.sav"), data), 0


@pytest.mark.parametrize("console", ["saturn", "n64", "xbox", "xbox360", "dreamcast", "gamecube", "genesis", "gba"])
def test_complete(tmp_path, console):
    samples = [sample(tmp_path, console, i) for i in (0, 1)]
    start = samples[0][1]
    args = fixture(tmp_path, console, save_format=dict(fields=dict(gold=dict(type="u8", ram_addr=4096, max=99))))
    for path, _ in samples:
        args.extend(["--fresh-save", path])
    if console in ("xbox360", "dreamcast"):
        args.extend(["--member", "data" if console == "xbox360" else "FILE"])
    trace = dict(console=console, op="write", offset=start, size=256, guest_buf=4096)
    if console == "gamecube":
        trace.update(offset=40960, extra={"gci_offset": start})
    if console == "n64":
        # MPK writes are bank-relative, explicitly bind against the decoded note.
        spec = read(tmp_path / "rules.json")
        spec["save_format"]["fields"]["gold"]["offset"] = 0
        put(tmp_path / "rules.json", spec)
    args.extend(["--trace", put(tmp_path / "trace.jsonl", trace)])
    assert main(["plan", *args]) == 0
    schema, rows = check(tmp_path)
    assert schema["checksums"][0]["algorithm"] == "crc32"
    assert schema["save_format"]["fields"]["gold"]["offset"] == start
    assert schema["bootstrap"]["trace_sha256"]
    mount, edited = rows["max_progression_safe"]
    expected = payload(99, 8192 if console == "gamecube" else 256)
    assert edited[start:start+len(expected)] == expected
    if console == "xbox":
        assert c.xbox_verify(edited, "trailer")
        assert mount.with_name("SaveMeta.xbx").read_bytes() == b"title"
        assert (mount.parent.parent / "TitleMeta.xbx").read_bytes() == b"game"
    if console == "xbox360":
        assert c.unpack_xcontent(mount)[1]["keep"] == b"x"
    if console == "dreamcast":
        assert c.unpack_vmu(mount.read_bytes())[1] == c.unpack_vmu(Path(samples[0][0]).read_bytes())[1]


def test_donor_scene_selection(tmp_path):
    args = fixture(tmp_path, "gba", save_format=dict(fields=dict(scene=dict(type="u8", offset=0, values=[0, 1, 3]),
                        gold=dict(type="u8", offset=1, max=255)), scene_fields=["scene"]),
                   diverse_plan=dict(dimensions={}))
    donor = put(tmp_path / "test.sav", payload(0))
    args += ["--base-save", "slot=" + donor]
    assert main(["plan", *args]) == 0
    schema, outputs = check(tmp_path)
    assert schema["bootstrap"]["method"] == "donor"
    assert {raw[0] for name, (_, raw) in outputs.items() if name.startswith(("D", "baseline_"))} == {0, 1, 3}
    assert outputs["max_progression_safe"][1][1] == 255
    assert Path(donor).read_bytes() == payload(0)
    assert main(["synthesize", "--schema", str(tmp_path / "out/discovery/schema.json"),
                 "--out", str(tmp_path / "out")]) == 2


def test_errors(tmp_path, capsys):
    args = fixture(tmp_path, "gba", save_format=dict(fields=dict(gold=dict(type="u8", offset=0, max=9))))
    assert main(["validate", *args]) == 2
    assert "cold start needs" in capsys.readouterr().err
    args += ["--fresh-save", put(tmp_path / "test.sav", bytes(64))]
    assert main(["plan", *args]) == 2
    assert "unresolved payload" in capsys.readouterr().err
    assert main(["validate", *args, "--trace", put(tmp_path / "bad", b"oops")]) == 2
    assert "trace line 1" in capsys.readouterr().err
    assert not (tmp_path / "out/discovery").exists()
    assert main(["plan", "--auto-discover", "--game-dir", str(tmp_path / "game"), "--dry-run",
                 "--fresh-save", put(tmp_path / "ok.sav", payload(7)), "--out", str(tmp_path / "none")]) == 0
    assert not (tmp_path / "none").exists()


@pytest.mark.skipif(not REF.exists(), reason="optional reference library")
@pytest.mark.parametrize("console,pattern,at,algorithm,count", [
    ("dreamcast", "dreamcast/evolution/*.dci", 660, "sum16", 2),
    ("dreamcast", "dreamcast/lodoss_eu/*.VMS", 690, "crc32", 11),
    ("gamecube", "gamecube/*/*.gci", 0x1480, "xor32_be", 1)])
def test_archived(tmp_path, console, pattern, at, algorithm, count):
    source = next(REF.glob(pattern))
    original = source.read_bytes()
    raw = c.VMUFile.from_dci(original).data if source.suffix.lower() == ".dci" else original
    args = fixture(tmp_path, console, save_format=dict(fields=dict(probe=dict(type="u8", ram_addr=123))),
                   profiles=dict(unlock_all=dict(set=dict(probe=raw[at] ^ 1))))
    integrations = next((p / "Integrations" for p in ROOT.parents if (p / "Integrations").is_dir()), None)
    if integrations and source.suffix.lower() != ".dci":
        folder = integrations / ("GameCube/SkiesOfArcadia" if console == "gamecube" else "DreamCast/Lodoss")
        if folder.is_dir():
            args[args.index("--game-dir") + 1] = str(folder)
    event = dict(console=console, op="write", guest_buf=123, offset=at, size=1, extra=dict(gci_offset=at))
    args += ["--trace", put(tmp_path / "trace", event), "--base-save", "ref=" + str(source)]
    assert main(["plan", *args]) == 0
    schema, rows = check(tmp_path)
    assert len(schema["checksums"]) == count and schema["checksums"][0]["algorithm"] == algorithm
    assert rows["unlock_all"][1][at] == raw[at] ^ 1
    assert source.read_bytes() == original


@pytest.mark.skipif(not REF.exists(), reason="optional reference library")
@pytest.mark.parametrize("console", ["xbox", "xbox360"])
def test_archived_package(tmp_path, console):
    if console == "xbox":
        source = next((REF / "xbox/MechAssault").rglob("MASave.sav"))
    else:
        source = REF / "xbox360/SoulcaliburIV/SC4SaveData"
    original = source.read_bytes()
    args = fixture(tmp_path, console, checksums=[dict(algorithm="none")],
                   save_format=dict(fields=dict(probe=dict(type="u8", offset=64, max=255))))
    from save_layers import package
    if console == "xbox360":
        with package(source) as pkg:
            initial = pkg.read(pkg.find("savedata.bin"))
    else:
        initial = original
    spec = read(tmp_path / "rules.json")
    spec["profiles"] = dict(unlock_all=dict(set=dict(probe=initial[64] ^ 1)))
    put(tmp_path / "rules.json", spec)
    assert main(["plan", *args, "--base-save", "ref=" + str(source)]) == 0
    schema, rows = check(tmp_path)
    edited = rows["unlock_all"][1]
    assert edited[64] == initial[64] ^ 1 and source.read_bytes() == original
    if console == "xbox":
        assert c.xbox_verify(edited, "header")
    else:
        assert schema["container"]["member"] == "savedata.bin"
        from save_layers import stage_package
        mounted = rows["unlock_all"][0]
        staged = stage_package(mounted, mounted.parent)
        assert c.unpack_xcontent(staged)[1]["savedata.bin"] == edited


def test_replay_and_gated_export(tmp_path, monkeypatch):
    from save_sweep_png import SIGNATURE, chunk
    args = fixture(tmp_path, "gba", save_format=dict(fields=dict(gold=dict(type="u8", offset=0, max=99))))
    args += ["--fresh-save", put(tmp_path / "gba-TEST.sav", payload(0)), "--exe", sys.executable, "--workers", "1"]
    seen = []

    def replay(cmd, directory, *unused):
        assert "--headless" in cmd and "--live-input" not in cmd
        assert cmd[cmd.index("--stop-at") + 1] == "600"
        data = (Path(cmd[cmd.index("--save-dir") + 1]) / "gba-TEST.sav").read_bytes()
        assert data == payload(data[0])
        seen.append(data[0])
        (directory / "run.log").write_text("EXIT: --stop-at reached after 600 frames (code 0)\n")
        header = struct.pack(">2I5B", 4, 3, 8, 2, 0, 0, 0)
        raw = (bytes([0, data[0]]) + bytes(range(10, 21))) * 3
        image = SIGNATURE + chunk(b"IHDR", header) + chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b"")
        (directory / "shots/frame_000600.png").write_bytes(image)
        return 0, False, 1.0

    monkeypatch.setattr("save_sweep.execute", replay)
    assert main(["run", *args]) == 0
    assert seen == [0, 99]
    out = tmp_path / "out"
    assert read(out / "coverage.json")["status"] == "PASS"
    export = ["synthesize", "--schema", str(out / "discovery/schema.json"), "--out", str(out)]
    assert main(["synthesize", "--auto-discover", "--out", str(out)]) == 0
    assert (out / "saves/max_progression_safe/save/gba-TEST.sav").read_bytes() == payload(99)
    put(tmp_path / "gba-TEST.sav", payload(1))
    assert main(export) == 2


def test_reject_wrong_trace_and_package(tmp_path, capsys):
    args = fixture(tmp_path, "xbox360")
    args += ["--fresh-save", put(tmp_path / "broken", b"CON ")]
    assert main(["validate", *args]) == 2
    assert "STFS" in capsys.readouterr().err
    trace = put(tmp_path / "wrong", dict(console="xbox"))
    assert main(["validate", *args, "--trace", trace]) == 2
    assert "wrong trace console" in capsys.readouterr().err
    assert not (tmp_path / "out/discovery").exists()


def test_integrity_and_member_selection(tmp_path, capsys):
    args = fixture(tmp_path, "dreamcast")
    path, _ = sample(tmp_path, "dreamcast", 0)
    args += ["--base-save", "test=" + path]
    assert main(["plan", *args]) == 2
    assert "--member" in capsys.readouterr().err
    data = bytearray(Path(path).read_bytes())
    data[199 * 512 + 130] ^= 1
    Path(path).write_bytes(data)
    assert main(["plan", *args, "--member", "FILE"]) == 2
    assert "CRC" in capsys.readouterr().err
    assert not (tmp_path / "out/discovery").exists()
    with pytest.raises(ValueError, match="BAT checksums"):
        list(c.card_gcis(bytes([255]) * 6 * 8192))
