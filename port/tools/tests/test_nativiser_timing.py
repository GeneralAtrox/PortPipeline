"""Executable invariants for the portable cycle planner.
Nearest existing: nativiser_wait.py - handles C polls without clock ranges.
"""
from dataclasses import replace
from pathlib import Path
import random
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from nativiser_timing import (ConsoleTimingSpec, TimingCFG, TimingOp, Slice,
                              PURE, TIME_OBS, TIME_STALL, SCHED_SYNC, Leaf,
                              coalesce_ebb, hoist_counted_loops,
                              summarize_leaf_cycles, collapse_poll_loops)


SPEC = ConsoleTimingSpec("cpu.now", "event", "steps",
                         lambda a, n: 0x4000 <= a <= 0x5000-n,
                         lambda a, n: 0 <= a <= 0x1000-n,
                         lambda op: op.effect,
                         lambda a, n, offset: f"next({a},{n},{offset})" if a == 0x8000 else None)
ALU = TimingOp(4)
READ = TimingOp(8, address=0x4000, width=2, invariant=True, writes=frozenset("z"))
POLL = TimingOp(10, control="poll", target=1, reads=frozenset("z"))
COUNT = TimingOp(10, control="count", target=1, writes=frozenset("n"))
CALL = TimingOp(18, control="call", target=1)
RET = TimingOp(16, TIME_STALL, control="return", width=4, guarded=True)
JUMP = TimingOp(10, control="jump", target=2)


def cfg(*ops):
    return TimingCFG({1: ops})


class Coalescing(unittest.TestCase):
    def test_order_and_classification(self):
        self.assertLess(PURE, TIME_OBS)
        self.assertLess(TIME_OBS, TIME_STALL)
        self.assertLess(TIME_STALL, SCHED_SYNC)
        self.assertEqual(SPEC.effect(READ), PURE)
        self.assertEqual(SPEC.effect(replace(READ, address=0xffe)), PURE)
        for a, store in ((0xfff, False), (0x4fff, False), (0, True)):
            self.assertEqual(SPEC.effect(replace(READ, address=a, store=store)), SCHED_SYNC)
        self.assertEqual(replace(SPEC, classify_op=lambda _: PURE).effect(RET), TIME_STALL)

    def test_offsets_reset_only_on_publication(self):
        ops = [ALU, READ, TimingOp(2, TIME_OBS), ALU, TimingOp(4, TIME_STALL),
               TimingOp(12, SCHED_SYNC), ALU]
        charges = coalesce_ebb(SPEC, ops)
        self.assertEqual([c.offset for c in charges], [4, 12, 14, 4, 8, 12, 4])
        self.assertEqual([i for i,c in enumerate(charges) if c.flush], [2, 4, 5])
        self.assertEqual([i for i,c in enumerate(charges) if c.check], [4, 5])
        self.assertEqual([i for i,c in enumerate(charges) if c.exit], [5])

    def test_guarded_cold_access(self):
        store = TimingOp(12, SCHED_SYNC, width=4, guarded=True, store=True)
        fast = coalesce_ebb(SPEC, [ALU, store, ALU])
        self.assertTrue(fast[1].cold and fast[1].check)
        self.assertFalse(fast[1].flush)
        self.assertEqual([c.offset for c in fast], [4, 16, 20])
        normal = coalesce_ebb(SPEC, [ALU, store, ALU], False)
        self.assertTrue(normal[1].flush and normal[1].exit)
        self.assertEqual(normal[2].offset, 4)

    def test_variable_and_control(self):
        for op in [TimingOp(4, maximum=130), CALL]:
            self.assertTrue(coalesce_ebb(SPEC, [op])[0].flush)
        for args in [(-1, None), (8, 6)]:
            with self.assertRaises(ValueError):
                TimingOp(args[0], maximum=args[1])

    def test_custom_symbols(self):
        self.assertIn("event - cpu.now", SPEC.slice_expr(4))
        self.assertEqual(SPEC.commit("k", 12, 3), "cpu.now += (k) * 12u; steps += (k) * 3u;")
        with self.assertRaises(ValueError):
            SPEC.slice_expr(0)


class Counted(unittest.TestCase):
    def test_expiry_and_wrap(self):
        plan = hoist_counted_loops(SPEC, cfg(TimingOp(24), COUNT))[1]
        self.assertEqual((plan.clocks, plan.steps), (34, 2))
        for now in (0, 79, 0xfffffff0):
            for delta, n in ((-1,0), (0,0), (1,0), (34,0), (35,1), (68,1), (69,2)):
                self.assertEqual(plan.passes(now, (now+delta) & 0xffffffff), n)
        self.assertEqual(plan.passes(0, 488, 0), 0)
        self.assertEqual(plan.passes(0, 488, 2), 2)

    def test_closed_form_matches_single_steps(self):
        rng = random.Random(68000)
        for _ in range(2000):
            cost = rng.randint(1, 160)
            now, left = rng.getrandbits(32), rng.randint(0, 65535)
            budget = rng.randint(0, 1600)
            n = 0
            while n < left and (n+1)*cost < budget:
                n += 1
            self.assertEqual(Slice(cost, 2, "").passes(now, (now+budget)&0xffffffff, left), n)

    def test_range_proof_required(self):
        dynamic = TimingOp(12, TIME_STALL, width=2, guarded=True)
        self.assertFalse(hoist_counted_loops(SPEC, cfg(dynamic, COUNT)))
        self.assertIn(1, hoist_counted_loops(SPEC, cfg(replace(dynamic, invariant=True), COUNT)))

    def test_reject_nonconstant_and_wrong_latch(self):
        for ops in [(CALL, COUNT), (replace(ALU, maximum=12), COUNT),
                    (replace(ALU, reads=COUNT.writes), COUNT),
                    (replace(ALU, writes=COUNT.writes), COUNT), (TimingOp(8, TIME_OBS), COUNT),
                    (replace(COUNT, target=2),), (replace(COUNT, clocks=0),),
                    (replace(COUNT, store=True),), (ALU,), ()]:
            self.assertFalse(hoist_counted_loops(SPEC, cfg(*ops)), ops)


class Summary(unittest.TestCase):
    def test_acyclic_tail(self):
        graph = TimingCFG({0:(CALL,), 1:(ALU,JUMP), 2:(ALU,RET)})
        self.assertEqual(summarize_leaf_cycles(SPEC, graph), {1:Leaf(34,4), 2:Leaf(20,2)})

    def test_refuse_recursive_or_incomplete(self):
        for body in [(CALL, RET), (replace(RET, guarded=False),), (TimingOp(6, TIME_OBS), RET),
                     (JUMP,), (replace(JUMP,target=1),), (replace(ALU,maximum=6), RET), ()]:
            self.assertFalse(summarize_leaf_cycles(SPEC, TimingCFG({0:(CALL,),1:body})), body)
        cycle = TimingCFG({0:(CALL,), 1:(JUMP,), 2:(replace(JUMP,target=1),)})
        self.assertFalse(summarize_leaf_cycles(SPEC, cycle))


class Polling(unittest.TestCase):
    def test_plain_and_observed(self):
        plan = collapse_poll_loops(SPEC, cfg(READ, POLL))[1]
        self.assertEqual(plan.passes(18, 54), 1)
        self.assertEqual(plan.passes(18, 55), 2)
        device = replace(READ, address=0x8000, effect=TIME_OBS, idempotent=True)
        observed = collapse_poll_loops(SPEC, cfg(ALU, device, POLL))[1]
        self.assertIn("next(32768,2,12)", observed.limit)
        self.assertIn("event", observed.limit)

    def test_taint_propagates_but_does_not_survive_overwrite(self):
        copy = replace(ALU, reads=READ.writes, writes=frozenset("f"))
        branch = replace(POLL, reads=copy.writes)
        self.assertIn(1, collapse_poll_loops(SPEC, cfg(READ, copy, branch)))
        overwrite = replace(ALU, writes=READ.writes)
        self.assertFalse(collapse_poll_loops(SPEC, cfg(READ, overwrite, POLL)))

    def test_reject_unsafe_polls(self):
        for bad in (dict(store=True), dict(invariant=False), dict(address=None),
                    dict(effect=TIME_STALL), dict(effect=TIME_OBS),
                    dict(effect=TIME_OBS, idempotent=True, address=0x8110),
                    dict(reads=READ.writes), dict(maximum=9), dict(control="call")):
            self.assertFalse(collapse_poll_loops(SPEC, cfg(replace(READ, **bad), POLL)), bad)
        for bad in (dict(target=0), dict(reads=frozenset("c")), dict(width=1),
                    dict(writes=frozenset("n"))):
            self.assertFalse(collapse_poll_loops(SPEC, cfg(READ, replace(POLL, **bad))), bad)


if __name__ == "__main__":
    unittest.main()
