"""Check all generated shard families against actual clang include stamps."""
import json
from pathlib import Path
import subprocess

import pytest

from test_w32_port import build
import w32_compile
from w32_leaf import single_return


def test_all_bundles(tmp_path, monkeypatch):
    paths = []
    kinds = ("adapters", "entries", "slow", "fast", "guest")
    for kind in kinds:
        for i in range(2):
            name = str(i) if kind == "entries" else f"{i:05}"
            p = tmp_path/f"{kind}_{name}.c"
            p.write_text(f'#include "{kind}.inc"\nint {kind}_{i}(void) {{ return VALUE; }}\n')
            paths.append(p)
        (tmp_path/f"{kind}.inc").write_text("#define VALUE 1\n")
    calls = {}
    run = subprocess.run

    def observe(args, **kwargs):
        if isinstance(args, list) and "/showIncludes" in args:
            calls[Path(args[-2]).stem] = args
        return run(args, **kwargs)

    env = build.environment("14.44")
    monkeypatch.setattr(subprocess, "run", observe)

    def compile_set(extra=()):
        calls.clear()
        objects = build.compile_units(tmp_path, paths+list(extra), env, tmp_path, True)
        return {o.stem: json.loads(o.with_suffix(".key").read_bytes()) for o in objects}

    initial = compile_set()
    assert set(calls) == set(initial) == {k+"_bundle_00000" for k in kinds}
    for key, (_, deps) in initial.items():
        kind = key.split("_")[0]
        assert ("/O1" in calls[key]) == (kind == "slow")
        assert ("/O2" in calls[key]) == (kind != "slow")
        files = {Path(d) for d in deps}
        assert tmp_path/f"{kind}.inc" in files
        assert all((p in files) == p.name.startswith(kind+"_") for p in paths)
    assert compile_set() == initial and not calls
    paths[0].write_text(paths[0].read_text().replace("VALUE", "3"))
    (tmp_path/"entries.inc").write_text("#define VALUE 2\n")
    after = compile_set()
    assert set(calls) == {key for key in initial if initial[key] != after[key]} == {
        "adapters_bundle_00000", "entries_bundle_00000"}
    with pytest.raises(ValueError, match="duplicate object"):
        compile_set([tmp_path/"ADAPTERS_00000.cpp"])
    with pytest.raises(ValueError, match="duplicate bundle"):
        compile_set([tmp_path/"entries_bundle_00000.c"])


def test_widths_and_unrelated_units(tmp_path):
    paths = [tmp_path/n for n in ("entries_bad.c", "adapters_0.c", "adapter_000000ff.c", "runtime.c")]
    tables = [tmp_path/f"entries_{i}.c" for i in range(33)]
    assert list(w32_compile.bundles(paths+tables, tmp_path)) == [
        *paths, tmp_path/"entries_bundle_00000.c", tables[-1]]


def test_single_return_requires_exact_body_and_boundaries():
    src = """void xb_fn_00001000(XbCpu *c)
{
    XB_ENTER(c);
    /* 00001000 mov */ eax = 0x2au;
    /* 00001005 ret */ esp += 4u; goto xb_out;
xb_out:
    XB_SAVE(c);
}
"""
    raw = {4096: bytes.fromhex("b82a000000"), 4101: b"\xc3"}
    assert single_return(4096, src, raw)
    assert not single_return(4096, src.replace("    XB_ENTER", "    w_yield(); XB_ENTER"), raw)
    assert not single_return(4096, src, {**raw, 4101: b"\xc2\x04\x00"})
    assert not single_return(4096, src, {4096: raw[4096], 4100: b"\xc3"})
    for body in ("eax = rd32(ecx);", "eax = 0x2bu;", "XB_TICK();", "xb_call(c, 0x4u);"):
        assert not single_return(4096, src.replace("eax = 0x2au;", body), raw)


def test_checked_table_is_one_instruction(tmp_path):
    # The table at the end of a fragment must keep the bounds check,
    # tick, indexed branches and trap together, including in the CFG.
    from types import SimpleNamespace
    from w32_flow import instruction_lines, parse
    from w32_tables import Writer, units

    pc = 0x1000
    source = ['#include "xb_rt.h"', 'void xb_fn_00001000(XbCpu *c)', '{', '    XB_ENTER(c);',
              *['    eax++;']*159,
              '    /* 00001000 jmp */ { u32 t;',
              '        if (eax >= 2u) { XB_SAVE(c); xb_trap(c, 0x1000u, 0xBAD00001u); return; }',
              '        t = rd32(eax * 4u + 0x2000u); XB_TICK(); switch (t) {',
              '        case 0x1007u: if (eax == 0u) goto L_00001007; break;',
              '        case 0x1008u: if (eax == 1u) goto L_00001008; break;',
              '        default: break; } XB_SAVE(c); xb_trap(c, 0x1000u, 0xBAD00001u); return; }',
              'L_00001007:', '    eax++;', 'L_00001008:', *['    eax++;']*250,
              '    esp += 4u; goto xb_out;', 'xb_out:', '    XB_SAVE(c);', '}']
    source = "\n".join(source)
    raw = {pc: bytes.fromhex("ff248500200000")}
    result = SimpleNamespace(c=source, flags={pc: (0, 0, 0, 0)},
                             walk=SimpleNamespace(insns={pc: SimpleNamespace(size=7)}))
    row = next(line for line in instruction_lines(source).splitlines() if "/* 00001000 jmp */" in line)
    assert "case 0x1008u:" in row and row.endswith("return; }")
    steps = parse(result)
    assert steps[159].gotos == ["L_00001007", "L_00001008"]
    assert steps[160].labels == ["L_00001007"]
    writer = Writer(tmp_path/"src")
    assert writer.precise_only(pc, source, raw)
    blocks = list(units(pc, source, instructions=raw, protected=True))
    assert "w_diff(0x00001000u,7u)" in blocks[0][-2]
    assert "w_thread->fault_pc=0x00001000u" in blocks[0][-2]
    assert blocks[0][-2].count("xb_trap(") == 2 and "return 162u;" in blocks[0][-2]
    for i, block in enumerate(blocks):
        writer.write(f"slow_{i:05}.c", block)
    paths = [writer.root/name for name in writer.hashes]
    for version, clang in (("14.38", False), ("14.44", False), ("14.44", True)):
        build.compile_units(tmp_path/("clang" if clang else version), paths, build.environment(version),
                            build.sdk(tmp_path), clang, packs=[])
