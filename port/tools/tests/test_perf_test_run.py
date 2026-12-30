"""Unit tests for perf_test_run.py and perf_test.py hardening (locks, jobreg, fallbacks, per-core quiet, aborts, guard).
Nearest existing: test_nativiser_timing.py - pure-Python unittest checks without launching games.
"""
import json
import os
import pathlib
import sys
import tempfile
import time
import types
import unittest
from unittest import mock

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1]))
import perf_test as pt  # noqa: E402
import perf_test_run as tr  # noqa: E402
import perf_test_sys as ps  # noqa: E402


class LockTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.lock = pathlib.Path(self.tmp.name) / "perf-tracker.lock"
        self.env = mock.patch.dict(os.environ, {"PERF_TEST_LOCK": str(self.lock)})
        self.env.start()

    def tearDown(self):
        self.env.stop()
        self.tmp.cleanup()

    def test_stale_dead_pid_lock_cleared_and_taken(self):
        self.lock.write_text(json.dumps({"pid": 9999999, "what": "old", "since": "2026-01-01 00:00"}))
        with mock.patch.object(tr, "_alive", return_value=False):
            self.assertTrue(tr.take_lock("new-test"))
        self.assertEqual(tr.lock_holder()["pid"], os.getpid())
        tr.drop_lock()
        self.assertFalse(self.lock.exists())

    def test_corrupt_old_lock_cleared(self):
        self.lock.write_text("{truncated")
        old = time.time() - tr.STALE_CORRUPT_S - 5
        os.utime(self.lock, (old, old))
        self.assertTrue(tr.take_lock("after-corrupt"))
        self.assertEqual(tr.lock_holder()["what"], "after-corrupt")

    def test_corrupt_fresh_lock_not_clobbered(self):
        self.lock.write_text("{")
        self.assertFalse(tr.take_lock("rival"))

    def test_same_pid_take_lock_is_idempotent(self):
        self.assertTrue(tr.take_lock("first"))
        self.assertTrue(tr.take_lock("first"))
        tr.drop_lock()
        self.assertFalse(self.lock.exists())

    def test_live_other_pid_blocks_take_lock(self):
        self.lock.write_text(json.dumps({"pid": 4242, "what": "other", "since": "now"}))
        with mock.patch.object(tr, "_alive", return_value=True):
            self.assertFalse(tr.take_lock("mine"))


class JobregTests(unittest.TestCase):
    def test_active_jobreg_lock_detected(self):
        with tempfile.TemporaryDirectory() as d:
            running = pathlib.Path(d) / "running"
            running.mkdir()
            lf = running / "abc123.lock"
            lf.write_bytes(b"0")
            (running / "abc123.owner").write_text(json.dumps({"pid": 1234, "purpose": "job compile"}))
            with mock.patch.object(ps, "jobreg_folder", return_value=pathlib.Path(d)):
                with mock.patch.object(ps, "probe_os_lock", return_value=True):
                    active = tr.active_jobreg_jobs()
                    self.assertEqual(active, ["pid 1234: job compile"])
                with mock.patch.object(ps, "probe_os_lock", return_value=False):
                    self.assertEqual(tr.active_jobreg_jobs(), [])
                self.assertFalse(ps.probe_os_lock(lf))


class RetryTests(unittest.TestCase):
    def test_retry_bounded_after_contention_abort(self):
        aborted = {"tag": "run1", "rc": "aborted_foreign", "seconds": 2, "cpu_during_p50": 10,
                   "cpu_during_max": 12, "others_share": 0.0, "others_top": [], "valid": False,
                   "why": "another game build ran during the run (aborted early)"}
        with mock.patch.object(tr, "wait_quiet", return_value=(True, 5.0)) as wq, \
             mock.patch.object(pt, "one", return_value=(dict(aborted), pathlib.Path("."))) as one_mock:
            r, _, _, got_quiet = pt._run_with_retries({}, ".", pathlib.Path("."), pathlib.Path("."), "run1", "g t", 1)
        self.assertTrue(got_quiet)
        self.assertEqual(r["rc"], "aborted_foreign")
        self.assertEqual(wq.call_count, tr.MAX_CONTENTION_RETRIES + 1)
        self.assertEqual(one_mock.call_count, tr.MAX_CONTENTION_RETRIES + 1)


class DetectionAndThresholdTests(unittest.TestCase):
    def test_game_exes_and_aligned_thresholds(self):
        for exe in ("xbox_run.exe", "nhlhitz_port.exe", "n64_run.exe", "gba_port.exe", "ymir-qa.exe", "sweep.exe", "xbp_run.exe", "gc_run.exe"):
            self.assertIn(exe, tr.GAME_EXES)
        self.assertEqual(tr.BUSY_OTHERS, 0.15)
        self.assertLessEqual(tr.QUIET_CPU, 15.0)

    def test_two_pegged_cores_on_24_threads_not_quiet(self):
        # 2 cores at 95%, 22 cores at 0% => whole-machine avg is only 7.9%, well under QUIET_CPU!
        sample = [95.0, 92.0] + [0.0] * 22
        why = tr.core_contention([sample, sample])
        self.assertIn("2 cores sustained busy", why)

    def test_idle_24_threads_is_quiet(self):
        s1 = [5.0, 12.0] + [1.0] * 22
        s2 = [2.0, 8.0] + [1.0] * 22
        self.assertEqual(tr.core_contention([s1, s2]), "")

    def test_single_pegged_core_sustained_not_quiet(self):
        s1 = [96.0] + [0.5] * 23
        s2 = [94.0] + [0.5] * 23
        self.assertIn("a core is sustained busy", tr.core_contention([s1, s2]))

    def test_no_psutil_alive_and_foreign_games_fallback(self):
        real_import = __import__

        def block_psutil(name, *args, **kwargs):
            if name == "psutil":
                raise ImportError("no psutil")
            return real_import(name, *args, **kwargs)

        with mock.patch("builtins.__import__", side_effect=block_psutil):
            self.assertFalse(tr._alive(0))
            self.assertFalse(tr._alive(-5))
            self.assertTrue(tr._alive(os.getpid()))
            fake_csv = '"System Idle Process","0","Services","0","8 K"\n"nhlhitz_port.exe","777","Console","1","100 K"\n"ymir-qa.exe","888","Console","1","100 K"\n'
            with mock.patch("subprocess.run", return_value=types.SimpleNamespace(stdout=fake_csv)):
                self.assertEqual(tr.foreign_games(mine=(888,)), ["nhlhitz_port.exe"])


class MainLaptopAndAbortTests(unittest.TestCase):
    def test_main_laptop_guard(self):
        with mock.patch("platform.node", return_value="Main-PC"), mock.patch.object(pt, "MAIN_LAPTOP", "MAIN-PC"):
            with mock.patch.dict(os.environ, {}, clear=False):
                os.environ.pop("MAIN_LAPTOP_OK", None)
                self.assertFalse(pt.main_laptop_allowed(from_ui=False))
                self.assertTrue(pt.main_laptop_allowed(from_ui=True))
            with mock.patch.dict(os.environ, {"MAIN_LAPTOP_OK": "final-timing"}):
                self.assertTrue(pt.main_laptop_allowed(from_ui=False))
        with mock.patch("platform.node", return_value="OTHER-PC"):
            with mock.patch.dict(os.environ, {}, clear=False):
                os.environ.pop("MAIN_LAPTOP_OK", None)
                self.assertTrue(pt.main_laptop_allowed(from_ui=False))

    def test_run_bounded_aborts_on_foreign_game(self):
        class FakeProc:
            pid = 55555

            def __init__(self):
                self.rc = None

            def poll(self):
                return self.rc

            def wait(self, timeout=None):
                self.rc = -1
                return -1

        fp = FakeProc()
        with tempfile.TemporaryDirectory() as d:
            out_txt = pathlib.Path(d) / "out.txt"
            with mock.patch("subprocess.Popen", return_value=fp), \
                 mock.patch.object(tr, "cpu_snapshot", return_value={}), \
                 mock.patch.object(tr, "sample_cpu", return_value=(10.0, None)), \
                 mock.patch.object(ps, "proc_cpu_seconds", return_value=0.0), \
                 mock.patch.object(tr, "foreign_games", return_value=["xbox_run.exe"]), \
                 mock.patch.object(tr, "_kill_tree") as kill_mock, \
                 mock.patch.object(tr, "others_since", return_value={"share": 0.0, "seconds": 0.0, "top": []}):
                rc, _, cpu, _ = tr.run_bounded(["fake"], d, out_txt, 60, {}, sample_s=0.01)
            self.assertEqual(rc, "aborted_foreign")
            kill_mock.assert_called_once_with(55555)
            self.assertEqual(cpu[0][2], 1)

    def test_run_bounded_aborts_on_sustained_non_self_cpu(self):
        class FakeProc:
            pid = 66666

            def __init__(self):
                self.rc = None

            def poll(self):
                return self.rc

            def wait(self, timeout=None):
                self.rc = -1
                return -1

        fp = FakeProc()
        with tempfile.TemporaryDirectory() as d:
            out_txt = pathlib.Path(d) / "out.txt"
            with mock.patch("subprocess.Popen", return_value=fp), \
                 mock.patch.object(tr, "cpu_snapshot", return_value={}), \
                 mock.patch.object(tr, "sample_cpu", return_value=(40.0, None)), \
                 mock.patch.object(ps, "proc_cpu_seconds", return_value=0.0), \
                 mock.patch.object(tr, "foreign_games", return_value=[]), \
                 mock.patch.object(tr, "_kill_tree") as kill_mock, \
                 mock.patch.object(tr, "others_since", return_value={"share": 0.0, "seconds": 0.0, "top": []}):
                rc, _, cpu, others = tr.run_bounded(["fake"], d, out_txt, 60, {}, sample_s=0.01)
            self.assertEqual(rc, "aborted_busy")
            kill_mock.assert_called_once_with(66666)
            self.assertEqual(len(cpu), tr.ABORT_BUSY_STREAK)
            self.assertGreater(others["share"], tr.BUSY_OTHERS)

    def test_wait_quiet_called_before_every_run_and_sampled(self):
        with tempfile.TemporaryDirectory() as d:
            gd = pathlib.Path(d)
            (gd / "perf" / "tests").mkdir(parents=True)
            exe = gd / "xbp_run.exe"
            exe.write_bytes(b"stub")
            (gd / "perf" / "tests" / "lvl1.json").write_text(json.dumps({
                "console": "xbox", "exe": "xbp_run.exe", "disc": "d.iso", "stop_at": 100, "measure_from": 10,
            }))
            good_run = {"tag": "r", "rc": 0, "seconds": 1, "cpu_during_p50": 5, "cpu_during_max": 8,
                        "others_share": 0.01, "others_top": [], "valid": True, "why": "",
                        "p50_ms": 10.0, "p99_ms": 12.0, "over_bar": 0, "late_per_1000": 0.0,
                        "worst": {"ms": 12.0, "tick": 20, "cause": "game code"}}
            with mock.patch("platform.node", return_value="OTHER-PC"), \
                 mock.patch.object(tr, "wait_quiet", return_value=(True, 5.0)) as wq, \
                 mock.patch.object(pt, "one", return_value=(good_run, gd)), \
                 mock.patch.object(tr, "drop_lock"):
                rc = pt.main(["run", "--game", str(gd), "--test", "lvl1", "--runs", "3", "--profile", "on", "--history", "off", "--work", str(gd / "w")])
            self.assertEqual(rc, 0)
            self.assertEqual(wq.call_count, 4)  # run1, run2, run3, sampled


if __name__ == "__main__":
    unittest.main()
