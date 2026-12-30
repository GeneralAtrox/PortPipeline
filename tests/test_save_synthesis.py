"""Differential recovery and offline profile packing, without a game executable."""
import json
import random
import struct
import sys
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import save_containers as c
from save_checksum_solver import solve
from save_layers import Layer
from save_sweep_schema import Grammar, offset, read_inputs
from save_sweep_seal import seal
from save_synthesize import synthesize


def sealed(data, *checks):
    out = bytearray(data)
    for check in checks:
        seal(out, check, offset, None)
    return bytes(out)


@pytest.mark.parametrize("algo", [
    dict(algorithm="sum8", complement="ones"),
    dict(algorithm="sum16", byte_order="le", word_size=1, complement="twos"),
    dict(algorithm="sum32", byte_order="be", dual_inv_offset=68),
    dict(algorithm="gc_card_dual_sum16_be"), dict(algorithm="crc16_ccitt"),
    dict(algorithm="crc32", byte_order="le"), dict(algorithm="xor16_le"), dict(algorithm="xor32_be")
])
def test_solver(algo):
    check = dict(algo, start=0, end=64, target=64)
    samples = [sealed(random.Random(i).randbytes(64) + bytes(8), check) for i in range(4)]
    result = solve(samples)
    assert result["volatile_ranges"] and not result["mode_c_needed"]
    found, = result["checksums"]
    assert found["target"] == 64
    assert found.get("dual_inv_offset") == algo.get("dual_inv_offset")
    probe = random.Random(5).randbytes(64) + bytes(8)
    assert sealed(probe, found) == sealed(probe, check)
    assert solve([*samples, probe])["mode_c_needed"]


def test_odd_crc_sections():
    def section(b):
        return sealed(bytes(4) + b, dict(algorithm="crc32", start=4, target=0, byte_order="le"))
    samples = [bytes(32) + section(bytes([i])*17) + bytes(3) + section(bytes([i])*28) for i in (1, 2)]
    assert [r["target"] for r in solve(samples)["checksums"]] == [32, 56]


def schema(kind, **options):
    return dict(schema_version=2, bootstrap=dict(method="fixture"), container=dict(kind=kind, **options),
                base_saves=dict(fresh_s0="source"),
                checksums=[dict(algorithm="crc32", layer="payload", start=0, end=252, target=252)],
                save_format=dict(container="binary_file", relative_path="save.bin",
                                 fields=dict(unlock_mask=dict(type="u8", offset=0, values=[0, 7]),
                                             gold=dict(type="u8", offset=1, max=99),
                                             scene=dict(type="u8", offset=2), preview=dict(type="u8", offset=3)),
                                 scene_fields=["scene"], mirror_ranges=[[0, 4, 8]],
                                 coupled_rules=[dict(when_mutated=["scene"], require_pair_in="scenes",
                                                     auto_set=dict(preview="$pair.label"))]),
                tables=dict(scenes=[dict(scene=i, label=3*i) for i in range(4)]),
                diverse_plan=dict(primary=dict(table="scenes"), dimensions=dict(unlock_mask=[0, 7])))


def test_profiles(tmp_path):
    spec = schema("raw")
    data = sealed(bytes(12) + random.Random(61).randbytes(244), *spec["checksums"])
    (tmp_path / "source").write_bytes(data)
    path = tmp_path / "schema.json"
    path.write_text(json.dumps(spec))
    out = tmp_path / "out"
    report = synthesize(path, out)
    g = Grammar(spec, tmp_path)
    scenes = set()
    for row in report["cases"]:
        name = row["id"]
        b = (out / name / "save.bin").read_bytes()
        assert b[12:252] == data[12:252] and b[:4] == b[8:12]
        if name == "fuzz_negative":
            with pytest.raises(ValueError):
                g.validate_base(b)
            continue
        g.validate_base(b)
        if name.startswith("per_scene_"):
            scenes.add(b[2])
            assert b[3] == 3*b[2]
        elif name == "unlock_all":
            assert b[0] == 7
        elif name == "max_progression_safe":
            assert b[1] == 99
    assert scenes == set(range(4)) and len(report["cases"]) == 7


@pytest.mark.parametrize("kind", ["sbup", "mpk", "udata", "xcontent", "gci", "vmu", "vms", "v1"])
def test_pack(tmp_path, kind):
    spec = schema(kind)
    spec.pop("diverse_plan")
    checks = spec["checksums"]
    src = tmp_path / "source"
    payload = sealed(bytes(256), *checks)
    if kind == "sbup":
        entry = b"TEST" + bytes(24) + struct.pack(">IH", len(payload), 5)
        raw = c.pack_sbup([(entry, payload)])
    elif kind == "mpk":
        raw = c.inject_note(c.format_mpk(), b"TEST01" + bytes(26), payload)
    elif kind == "xcontent":
        spec["container"]["member"] = "folder/test.bin"
        c.pack_xcontent(tmp_path, c.xcontent_record("source", "Test"), {"folder/test.bin": payload, "keep": b"one"})
    elif kind == "udata":
        spec["container"]["layout"] = "trailer"
        raw = c.xbox_resign(payload + bytes(20), "trailer")
        checks[:0] = solve([raw], "xbox")["checksums"][-1:]
        assert checks[0]["algorithm"] == "xbox_xcalcsig"
    elif kind in ("vms", "vmu", "gci"):
        start = 128 if kind != "gci" else 64
        if kind == "gci":
            raw = c.pack_gci(bytes(64), payload.ljust(8192, b"\0"))
        else:
            spec["container"]["vms_filename"] = "FILE.DAT"
            raw = c.seal_vms(bytes(72) + struct.pack("<I", 256) + bytes(52) + payload + bytes(128), zero=False)
            checks.insert(0, dict(layer="container", algorithm="dc_vms_crc16_ccitt", start=0, end=384, target=70))
        for field in spec["save_format"]["fields"].values():
            field["offset"] += start
        spec["save_format"]["mirror_ranges"] = [[start, start+4, start+8]]
        checks[-1].update(start=start, end=start+252, target=start+252)
    else:
        spec["schema_version"] = 1
        del spec["container"]
        raw = payload
    if kind != "xcontent":
        src.write_bytes(raw)
    path = tmp_path / "schema.json"
    path.write_text(json.dumps(spec))
    g, _, _ = read_inputs(path, None, None, [])
    out = tmp_path / "out"
    synthesize(path, out, profiles=["unlock_all", "fuzz_negative"])
    for name in ("unlock_all", "fuzz_negative"):
        dest = out / name / "save.bin"
        if kind == "xcontent":
            dest /= "source"
            assert c.unpack_xcontent(dest)[1]["keep"] == b"one"
        data = Layer(g, dest).raw if kind != "v1" else dest.read_bytes()
        if name == "unlock_all":
            assert g.field(g.validate_base(data), "unlock_mask") == 7
        else:
            with pytest.raises(ValueError):
                g.validate_base(data)


def test_trace_bounds_and_corrupt_witness():
    check = dict(algorithm="crc32", byte_order="be", start=11, end=57, target=57)
    samples = [sealed(random.Random(i).randbytes(90), check) for i in range(3)]
    trace = [dict(offset=11, size=46)]
    assert solve(samples, trace=trace)["checksums"] == [dict(layer="payload", **check)]
    assert solve([*samples, random.Random(8).randbytes(90)], trace=trace)["mode_c_needed"]


def test_existing_vmu_preserves_unallocated_bytes(tmp_path):
    spec = schema("dc_vmu", vms_filename="SLOT")
    data = c.seal_vms(bytes(72) + struct.pack("<I", 256) + bytes(436), zero=False)
    card = bytearray(c.pack_vmu([c.VMUFile.from_vms(data, "SLOT"), c.VMUFile.from_vms(data, "OTHER")]))
    card[42] = 71
    src = tmp_path / "card"
    src.write_bytes(card)
    layer = Layer(Grammar(spec, tmp_path), src)
    dest = tmp_path / "changed"
    layer.write(dest, data[:130] + b"x" + data[131:])
    out = dest.read_bytes()
    assert out[42] == 71 and c.unpack_vmu(out)[1].data == data
    assert c.unpack_vmu(out)[0].data[130] == 120


def test_v2_rejects_bad_metadata(tmp_path):
    for field, bad in [("container", {"kind": "bogus"}), ("bootstrap", {"trace_sha256": "x"}),
                       ("mirror_ranges", [[64, 32, 9]]), ("checksums", [{"layer": "other"}])]:
        with pytest.raises(ValueError):
            Grammar({**schema("raw"), field: bad}, tmp_path)
