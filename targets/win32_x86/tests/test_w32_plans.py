"""Pinned import inventories must fail closed on guest, identity and hook drift."""
import json

import pytest
from test_w32_port import TOOLS
from verify_w32_plans import COUNTS, PINS, from_plan, partition


def test_pins():
    pins = json.loads(PINS.read_bytes())
    assert PINS.parent == TOOLS
    assert set(pins) == set(COUNTS)-{"q2gl"}
    assert sum(sum(counts) for counts in COUNTS.values()) == 8341


def test_guest_and_plan_validation(tmp_path, monkeypatch):
    path = tmp_path/"port.json"
    pins = {"demo.exe": "a", "lib.dll": "b"}
    plan = dict(hook_count=0, modules=[
        dict(path="demo.exe", sha256="a", exports=[]),
        dict(path="LIB.DLL", sha256="b", exports=[dict(name="Get", ordinal=8)])],
        imports=[dict(dll="lib.dll", name="Get"), dict(dll="lib.dll", name=None, ordinal=8),
                 dict(dll="oleaut32.dll", name=None, ordinal=2)])
    monkeypatch.setitem(COUNTS, "fixture", (1, 2))
    path.write_text(json.dumps(plan))
    assert partition("fixture", *from_plan(path, pins)) == ["oleaut32.dll\t#2\n"]
    with pytest.raises(ValueError, match="module set"):
        from_plan(path, {**pins, "lib.dll": "c"})
    plan["imports"][1]["ordinal"] = 9
    path.write_text(json.dumps(plan))
    with pytest.raises(ValueError, match="missing guest"):
        partition("fixture", *from_plan(path, pins))
    path.write_text(json.dumps({**plan, "hook_count": 1}))
    with pytest.raises(ValueError, match="hooks"):
        from_plan(path, pins)
