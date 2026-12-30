"""SH-4 store ordering and the optional CFG layout budget."""
from pathlib import Path
import struct
import sys

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "translator"))
from sh4translate import structure, translate as tx, translate_rendering

PC = 0x8c010000


def emit(op, simplify=()):
    image = tx.Image(struct.pack("<3H", op, 0x000b, 0x0009), PC)
    return tx.translate_function(image, PC, tx.Signature.generic(PC), simplify=simplify)


@pytest.mark.parametrize("op,size,store", [
    (0x2444, 1, "wr8(r4 - 1u, (u8)r4);"),
    (0x2445, 2, "wr16(r4 - 2u, (u16)r4);"),
    (0x2446, 4, "wr32(r4 - 4u, r4);"),
])
def test_predec_alias_stores_old_value(op, size, store):
    src = emit(op)
    assert src.index(store) < src.index(f"r4 -= {size}u;")


def test_predec_distinct_registers():
    src = emit(0x2456)
    assert src.index("r4 -= 4u;") < src.index("wr32(r4, r5);")


@pytest.mark.parametrize("primary,leaders,structured", [
    (4096, 513, True),
    (4097, 512, True),
    (4097, 513, False),
])
def test_structure_budget(monkeypatch, primary, leaders, structured):
    # Keep discovery and emission real. Only change the counts seen at render time.
    render = tx.FunctionTranslator.render
    passes = []

    def sized_render(self, items):
        self.primary = set(range(primary))
        self.leaders = set(range(leaders))
        return render(self, items + [("code", "sw_ = 1u;")])

    def record(name):
        def run(body):
            passes.append(name)
            return body
        return run

    monkeypatch.setattr(tx.FunctionTranslator, "render", sized_render)
    monkeypatch.setattr(structure, "structure", record("structure"))
    monkeypatch.setattr(translate_rendering, "pr_switches", record("switches"))
    src = emit(0x2456, simplify=("struct",))
    assert passes == (["structure", "switches"] if structured else ["switches"])
    assert "sw_ = 0" in src
