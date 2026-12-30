"""Donor-free caller graph, field and draft checks. Real integrations are read-only.

Nearest existing: tests/test_save_sweep_diverse.py - starts after schema authoring.
"""
import json
import os
import sys
import time
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
from save_discover import discover, main
from save_sweep import main as sweep
from save_sweep_schema import read_inputs, validate_draft


def put(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(data if isinstance(data, str) else json.dumps(data), encoding="utf8")


def test_three_hops_and_draft(tmp_path):
    game = tmp_path / "Dreamcast/Test"
    put(game / "test.c", """
void seal_progress() {
    u16 n = 0;
    n += data[i];
    unlock[13] |= 7;
    counter[2]++;
    if (file_data[4] == 1) return;
    wr16(r5 + 0x24u, n);
    rd32(0x8c200000u);
}
void load_progress() {
    wr32(0x8c200000u, 1);
    rd16(r5 + 0x24u);
}
void writer(){
    seal_progress();
    buSaveFile(0, "SAVE.001", 0x8c123456u, 4u);
}
void reader(){
    buLoadFile(0, "ALSO.DAT", 0x8c123456u, 4u);
    load_progress();
}
void menu(){ writer(); }
void top(){ menu(); }
void outside(){ top(); }
""")
    out = tmp_path / "out"
    args = ["--game", str(game), "--out", str(out)]
    assert main(args) == 0
    before = {p.name: p.read_bytes() for p in out.iterdir()}
    assert main(args) == 0
    assert before == {p.name: p.read_bytes() for p in out.iterdir()}
    r = json.loads(before["save_discovery.json"])
    assert r["callers_by_depth"]["top"] == 3 and "outside" not in r["callers_by_depth"]
    assert r["slots"] == ["SAVE.001"] and r["companion_candidates"] == ["ALSO.DAT", "SAVE.001"]
    assert r["persistent_globals"] == ["0x8c200000"]
    assert {x["size"] for x in r["buffers"]} == {2048}
    assert r["checksum_candidates"][0]["algorithm"] == "sum16"
    assert "load_progress" in r["hop2_deserializers"]
    rows = r["accesses"]["seal_progress"]
    assert {hint for row in rows for hint in row["hints"]} >= {"enum", "counter", "unlock", "bitfield"}
    assert any(row["offset"] == 36 and row["bits"] == 16 for row in rows)
    schema = out / "schema.json"
    assert sweep(["validate", "--schema", str(schema)]) == 0
    with pytest.raises(ValueError, match="base save"):
        read_inputs(schema, None, None, [])
    base = tmp_path / "fresh"
    base.write_bytes(bytes(32))
    grammar, bases, _ = read_inputs(schema, None, None, ["fresh=" + str(base)])
    assert grammar.field(bases["fresh"][0], "field_4_8") == 0
    invalid = json.loads(schema.read_bytes())
    invalid["save_format"]["fields"]["field_4_8"]["type"] = "bogus"
    with pytest.raises(ValueError):
        validate_draft(invalid, out)


def test_shared_leaf(tmp_path):
    g = tmp_path / "GameCube/Test"
    put(g / "io.c", """
void shared() { inspect_bytes(); }
void save() { shared(); CARDWrite(file, buf, 8192, 0); }
void load() { CARDRead(file, buf, 8192, 0); shared(); }
""")
    result = discover(g)
    assert result["shared_io_helpers"] == ["shared"]
    assert result["checksum_candidates"][0]["algorithm"] == "unknown"


def test_catalog_and_harness(tmp_path):
    g = tmp_path / "sample"
    put(g / "port/game.json", {"target": "dreamcast_sh4"})
    d = g / "decomp"
    put(d / "state/library_functions.json", {"functions": {"8c020000": {"name": "buLoadFile"}}})
    put(d / "state/catalog.json", {"functions": [{"addr": "8c011000", "strings": ["DATA.003"]}]})
    put(d / "harness/8c011000/meta.json", {"callees": [{"addr": "8c020000"}], "globals": ["8c123454"]})
    r = discover(g)
    assert r["hop1_wrappers"] == ["8c011000"] and r["filenames"] == ["DATA.003"]
    assert r["global_references"]["8c011000"] == ["0x8c123454"]


@pytest.mark.parametrize("console,body,api", [
    ("SegaSaturn", "r2 = rd32(0x06000354u); r1 = rd32(r2 + 16u);", "BUP_Write"),
    ("GameCube", 'CARDRead(file, 0x80200000, 8192, 0);', "CARDRead"),
    ("N64", "osPfsReadWriteFile(p, 0, 1, 0, 256, 0x80001234);", "osPfsReadWriteFile"),
    ("N64", "osEepromLongWrite(q, 0, 0x80001000, 128);", "osEepromLongWrite"),
    ("Megadrive", "wr8(0xa130f1, 1);", "SRAM_bus"),
    ("GBA", "wr8(0x0e004321u, 1);", "SRAM_Flash_bus"),
    ("Xbox", 'WriteFile(h, 0x111111, 44, n, 0);', "WriteFile"),
    ("Xbox360", "XamContentCreateEx(device, content);", "XamContentCreateEx"),
])
def test_platforms(tmp_path, console, body, api):
    g = tmp_path / console / "Demo"
    put(g / "gen/txchunk_01.c", "void wrapper() { " + body + " }")
    r = discover(g)
    assert api in {a for v in r["hop0_anchors"].values() for a in v}
    if console == "N64":
        assert r["buffers"][0]["size"] in (128, 256)


def test_checksums(tmp_path):
    g = tmp_path / "GameCube/Test"
    put(g / "tx.c", """
void helper() {
    u32 n = 0;
    n += words[i];
    result ^= rd32(r2);
    crc16(buf);
    table[i] = poly ^ 0xedb88320u;
    custom_hash(buf);
}
void writer() {
    helper();
    CARDWrite(slot, buf, 8192, 0);
}
""")
    r = discover(g)
    assert {c["algorithm"] for c in r["checksum_candidates"]} >= {"sum32", "xor32", "crc16", "crc32", "custom"}
    assert r["mode_c_needed"] and all(c["function"] == "helper" for c in r["checksum_candidates"])


def test_ordinals_and_xdk(tmp_path):
    g = tmp_path / "Xbox360/Sample"
    put(g / "gen/tables.c", "const XbImp xb_imp_table[] = { {0x82012340u, 0, 615}, {0x82012350u, 1, 615} };")
    put(g / "gen/fn_82100000.c", "void fn_82100000() { tc_call(0x82012340u, &a); }")
    r = discover(g)
    assert r["hop0_anchors"] == {"82012340": ["XamContentFlush"]}
    assert r["hop1_wrappers"] == ["82100000"]
    x = tmp_path / "Xbox/Sample"
    put(x / "lib/xdk_functions.tsv", "address\tname\n00011111\t_XCalculateSignatureUpdate@12\n")
    put(x / "gen/00022222.c", "void xb_fn_00022222() { XBP_DIRECT_CALL(c, 1, 0x11111u, xb_fn_00011111); }")
    assert discover(x)["checksum_candidates"][0]["algorithm"] == "xbox_xcalcsig"


INTEGRATIONS = Path(os.environ.get("PHANGRADE_INTEGRATIONS", next(
    (p / "Integrations" for p in ROOT.parents if (p / "Integrations").is_dir()), ROOT / "Integrations")))


@pytest.mark.parametrize("folder", ["DreamCast/DynamiteCop", "DreamCast/Speed Devils", "DreamCast/Lodoss",
                                    "GameCube/SkiesOfArcadia", "SegaSaturn/SaturnBomberman",
                                    "Xbox/Deathrow", "Xbox360/TooHuman"])
def test_real_discovery(folder, tmp_path):
    game = INTEGRATIONS / folder
    if not game.is_dir():
        pytest.skip("optional integration")
    start = time.perf_counter()
    main(["--game", str(game), "--out", str(tmp_path)])
    r = json.loads((tmp_path / "save_discovery.json").read_bytes())
    print(folder, round(time.perf_counter() - start, 2), "seconds")
    assert sweep(["validate", "--schema", str(tmp_path / "schema.json")]) == 0
    anchors, wrappers, names = r["hop0_anchors"], r["hop1_wrappers"], r["filenames"]
    assert anchors and max(r["callers_by_depth"].values()) <= 3
    spans = {(x["buffer"], x["size"]) for x in r["buffers"]}
    if game.name == "DynamiteCop":
        assert "buSaveFile" in anchors["8c0aadc0"] and "8c09a1f4" in wrappers
        assert {"D_COP_PL.REC", "D_COP_PL.TRI"} <= set(names) and ("0x8c4f4dc8", 432) in spans
    elif game.name == "Speed Devils":
        assert "8c0e28cc" in anchors and {"SPEEDDEV.SYS", "SPEEDDEV.DAT"} <= set(names)
        assert ("0x8c124098", 8192) in spans and any(x["slots"] == 4 for x in r["buffers"] if "slots" in x)
    elif game.name == "Lodoss":
        assert "LODOSS__.001" in names and "0x8c4feae4" in r["global_references"]["8c0be4c0"]
        assert len(r["sections"]) == 10 and r["sections"][-1]["end"] == 30308
        assert any(c["algorithm"] == "crc32" for c in r["checksum_candidates"])
    elif game.name == "SkiesOfArcadia":
        assert "SA_LEGENDS.%03d" in names
        assert {("0x8030b7f4", 0x16a0), ("0x80310b3c", 0xd58), ("0x80310a1c", 0x120)} <= spans
        assert any(c["algorithm"] == "xor32" and c.get("candidate_target") == 0x31fc
                   for c in r["checksum_candidates"])
    elif game.name == "SaturnBomberman":
        assert {"BUP_Write", "BUP_Read", "BUP_Dir"} <= {a for v in anchors.values() for a in v}
    elif game.name == "Deathrow":
        assert "XCreateSaveGame" in anchors["0018dd6e"] and "000fab70" in wrappers
        assert any(c["algorithm"] == "xbox_xcalcsig" and c["function"] == "000fab70"
                   for c in r["checksum_candidates"])
    else:
        assert "XamContentFlush" in anchors["8312eb8c"]
        assert {"%s_UserProfile", "%s_SaveGame%d", r"save:\savegame.txt"} <= set(names)
        assert {"0x832e2614", "0x83254320"} <= set(r["global_references"]["827748f0"])
