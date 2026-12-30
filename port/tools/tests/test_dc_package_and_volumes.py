"""Game-free checks for Dreamcast native definitions and TA dump diagnostics."""
import json
from pathlib import Path
import sys
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import dc_native_c
import ta_volumes


def test_definition_index_is_per_package_load(tmp_path):
    folder = tmp_path / "native_c"
    folder.mkdir()
    manifest = folder / "manifest.json"
    spec = {"functions": {"1000": "start", "1002": "other"}}
    manifest.write_text(json.dumps(spec))
    first = folder / "a.c"
    first.write_text("/* void start(void) {} */\nu32 start(void);\nu32\nstart(/* no args */void) {}")
    (folder / "b.c").write_text("f32 start(float x) {}\nstatic const u32 *other(u32 a, float b) {}")
    pkg = dc_native_c.NativeC({"dir": tmp_path})
    with patch.object(Path, "read_text", side_effect=AssertionError("lookup reread source")):
        assert pkg.defined("start") == ("u32", [])
        assert pkg.defined("other") == ("static const u32 *", ["u32 a", "float b"])
        assert pkg.defined("absent") is None
    first.write_text("u64 start(void) {}")
    assert dc_native_c.NativeC({"dir": tmp_path}).defined("start") == ("u64", [])
    manifest.write_text(json.dumps(dict(spec, sources=["b.c"])))
    assert dc_native_c.NativeC({"dir": tmp_path}).defined("start") == ("f32", ["float x"])


def test_open_volume_only_relaxes_matching_mesh_edges(tmp_path):
    path = tmp_path / "dump.txt"

    def check(words):
        path.write_text("pass 0 list 1\n0: " + " ".join(f"{w:08x}" for w in words))
        return ta_volumes.check(path)

    def mesh(mode, pcw=0, z=0x3f800000):
        header = [0x81000000 | pcw, mode << 29] + [0] * 6
        return header + [0xe0000000, 0, 0, z, z, 0, z, 0, z, z] + [0] * 6

    assert check(mesh(1) + mesh(2)) == []
    faults = check(mesh(1) + mesh(1, 0x40) + mesh(2))
    assert len(faults) == 1 and "volume 1" in faults[0] and "3 open edges" in faults[0]
    assert "open edges" in check(mesh(0))[0]
    assert "3 bad 1/w" in check(mesh(1, z=0))[0]
    assert "no volume parameter" in check(mesh(2) + [0x20000000] * 8)[0]
