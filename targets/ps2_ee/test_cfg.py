"""R5900 switch recovery and an independent simple-path oracle for dominance."""
import random

import pytest

from targets.ps2_ee.ee_image import Image
from targets.ps2_ee.eetranslate import cfg
from targets.ps2_ee.eetranslate.emit import emit


def oracle(edges, entry):
    """Intersect every simple entry path. Removing cycles cannot hide a path avoiding a vertex."""
    dom = {}

    def visit(node, path):
        path = path | {node}
        dom[node] = dom.get(node, path) & path
        for child in edges[node]:
            if child not in path:
                visit(child, path)

    visit(entry, set())
    return {v: max(ds - {v}, key=lambda d: len(dom[d]), default=entry) for v, ds in dom.items()}


@pytest.mark.parametrize("edges", [
    [[]],
    [[0, 1], [1, 0], [0, 1]],                      # entry backedge and unreachable predecessor
    [[1, 2, 3], [4], [4], [4], [5], []],           # three-way diamond
    [[1, 2], [3], [3], [1, 2, 4], [2]],            # irreducible
    [[1], [2, 5], [3], [2, 4], [1], [], [7], [6]],  # nested loops and dead SCC
    [[3, 3], [2], [3, 4], [1], [0, 2]],            # duplicates and non-address order
])
def test_pathological_graphs(edges):
    graph = dict(enumerate(edges))
    assert cfg.immediate_dominators(graph, 0) == oracle(graph, 0)


def test_random_graphs():
    rng = random.Random(5900)
    for size in range(1, 9):
        for _ in range(100):
            edges = {v: [w for w in range(size) if rng.random() < 0.32] for v in range(size)}
            entry = rng.randrange(size)
            assert cfg.immediate_dominators(edges, entry) == oracle(edges, entry), edges


def test_long_chain_is_iterative():
    graph = {n: [n+1] for n in range(4000)}
    graph[4000] = [0]
    assert cfg.immediate_dominators(graph, 0) == {v: max(0, v-1) for v in graph}


START, TABLE = 0x1000, 0x20000
CASES = [0x1300, 0x1308, 0x1310]
RET = [0x03e00008, 0]               # jr ra, nop
BASE = 0x3c030002                    # lui v1, 2
BOUND = 0x2c810003                   # sltiu at, a0, 3
OUT = 0x10200400                     # beq at, zero, outside
UPDATE = 0x24840001                  # addiu a0, a0, 1
SCALE = 0x00041080                   # sll v0, a0, 2
JUMP = [SCALE, 0x00431021, 0x8c420000, 0x00400008, 0]  # addu, lw, jr v0, nop
GUARD = [BOUND, OUT, BASE]


def recover(words, targets=CASES, extra=None, **kwargs):
    code = {}

    def put(pc, data):
        code.update((pc + 4*i, word) for i, word in enumerate(data))

    put(START, words)
    put(TABLE, targets)
    for pc in CASES:
        put(pc, RET)
    for pc, data in (extra or {}).items():
        put(pc, data)
    nodes, tables = cfg.discover(Image([], code=code), START, 0x1400, **kwargs)
    emit(nodes, tables, "fn_00001000")
    return tables


def test_nearer_compare_on_one_arm_does_not_shrink_table():
    # beq a1,zero,join skips the misleading sltiu on one path.
    words = GUARD + [0x10a00002, 0, BOUND-2] + JUMP
    assert recover(words) == {START + 4*9: CASES}


def test_dead_compare_and_base_are_not_definitions():
    words = GUARD + [0x10000003, 0, BOUND-2, BASE+1] + JUMP
    assert list(recover(words).values()) == [CASES]


@pytest.mark.parametrize("prefix", [
    [0x10a00003, BASE, BOUND, 0],                  # compare on one arm
    [0x10000002, BASE, BOUND],                     # unreachable compare
    [BOUND, UPDATE, OUT, BASE],                   # changed between comparison and guard
    [0x10a00002, BOUND, BOUND-1, OUT, BASE],       # incompatible incoming predicates
    [0x10a00002, 0, BOUND, OUT, BASE],             # one path has no predicate
    [BOUND, BASE],                                 # no guard
    [BOUND, 0x24010001, OUT, BASE],                # predicate clobbered
    [BOUND, 0x14200400, BASE],                     # out-of-range reaches jr
    [BOUND, 0x10200001, BASE],                     # both outcomes reach jr
    GUARD + [0x10a00002, 0, UPDATE],               # index changed on one arm
    GUARD + [0x10a00002, 0, UPDATE, 0x14c0fffe, 0],  # loop-carried write
    GUARD + [0x0c000800, 0, BASE],                 # caller-saved index
])
def test_unproven_limit_is_refused(prefix):
    with pytest.raises(ValueError, match="without a limit"):
        recover(prefix + JUMP)


def test_no_fabricated_base_at_join():
    # A different base on either path. Neither may be used to read a table.
    assert recover(GUARD + [0x10a00002, 0, BASE+1] + JUMP) == {}


def test_dominating_guard_at_higher_address():
    # The entry skips the dispatch, checks the index and jumps back to it.
    words = [0x10000006, 0] + JUMP + GUARD + [0x1000fff7, 0]
    assert list(recover(words).values()) == [CASES]


def test_likely_annuls_only_the_not_taken_slot():
    assert list(recover([BASE, BOUND, 0x50200400, UPDATE] + JUMP).values()) == [CASES]
    # bnel at,zero,dispatch executes the slot on the only path to the table.
    assert list(recover([BOUND, 0x54200003, BASE] + RET + JUMP).values()) == [CASES]


def test_delay_slot_entered_as_normal_instruction():
    # The initial jump enters a likely branch's slot directly, then falls through.
    words = [0x10000002, 0, 0x50200400, BASE, BOUND, OUT, 0] + JUMP
    assert list(recover(words).values()) == [CASES]


def test_jr_reads_target_before_slot_and_deduplicates_cases():
    assert list(recover(GUARD + JUMP[:-1] + [0x24020000], CASES[:2]+CASES[:1]).values()) == [CASES[:2]]


def test_table_edges_rechecked_after_discovery():
    # The first case can re-enter after the guard with an unchecked index.
    back = 0x08000000 | ((START + 12) >> 2)
    with pytest.raises(ValueError, match="without a limit"):
        recover(GUARD + JUMP, extra={CASES[0]: [back, UPDATE]})


def test_case_can_contain_another_switch():
    nested = GUARD + JUMP
    nested[2] = BASE+1
    tables = recover(GUARD + JUMP, extra={CASES[2]: nested, TABLE+0x10000: CASES})
    assert tables == {START+24: CASES, CASES[2]+24: CASES}


def test_ordinary_tail_call_and_catalogue_mode():
    assert recover([0x03200008, 0]) == {}   # jr t9
    assert recover([0x08000402, 0] + GUARD + JUMP, tails=True) == {}


def test_equivalent_compares_in_incoming_slots():
    # As in S.L.A.I., the taken arm uses the slot's predicate. The other
    # replaces it before the join. Neither individual compare dominates.
    words = [0x10a00003, BOUND, UPDATE, BOUND, OUT, BASE] + JUMP
    assert list(recover(words).values()) == [CASES]


def test_guard_dominates_loop_with_invariant_index():
    words = GUARD + [0x14a0ffff, 0] + JUMP
    assert list(recover(words).values()) == [CASES]


def test_64_bit_index_normalization():
    # dsll32 v0,a0,0 / dsra32 v0,v0,0 / dsll v0,v0,2
    words = GUARD + [0x0004103c, 0x0002103f, 0x000210b8] + JUMP[1:]
    assert list(recover(words).values()) == [CASES]


def test_unconditional_branch_keeps_slot_and_has_no_false_edge():
    code = {START: 0x10840002, START+4: UPDATE, START+12: RET[0], START+16: 0}
    nodes, tables = cfg.discover(Image([], code=code), START, START+20)
    source = emit(nodes, tables, "fn_00001000")
    assert "int taken" not in source and "tc_tail" not in source
    assert source.index("c->r[4]") < source.index("goto L100c;")


def test_invalid_target_and_slot_are_still_refused():
    with pytest.raises(ValueError, match="leaves the function"):
        recover(GUARD + JUMP, [CASES[0], CASES[1]+1, CASES[2]])
    with pytest.raises(ValueError, match="branch in a delay slot"):
        recover([OUT] + RET)
