"""Exercise the actual run_bounded timeout with a compiler-like child process."""
import os
from pathlib import Path
import runpy
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

import psutil


@unittest.skipUnless(os.name == "nt", "Windows process ownership")
class TimeoutTests(unittest.TestCase):
    def test_timeout_stops_only_our_family(self):
        with tempfile.TemporaryDirectory() as folder, patch.dict(os.environ, DECOMP_PROJECT=folder):
            Path(folder, "project.json").write_text('{"target":"xbox_x86","ghidra_name":"timeout"}')
            bounded = runpy.run_module("core.paths")["run_bounded"]
            script = ("import os, subprocess, sys, time\n"
                      "child = subprocess.Popen([sys.executable, '-c', 'import time; time.sleep(30)'])\n"
                      "print(os.getpid(), child.pid, flush=True)\n"
                      "time.sleep(30)")
            sibling = subprocess.Popen([sys.executable, "-c", "import time; time.sleep(30)"])
            self.addCleanup(sibling.wait, timeout=5)
            self.addCleanup(sibling.kill)
            family = []

            def remember(line):
                family.extend(psutil.Process(int(pid)) for pid in line.split())

            popen = subprocess.Popen
            def guarded(cmd, *args, **kwargs):
                self.assertNotEqual(Path(cmd[0]).stem.lower(), "taskkill")
                return popen(cmd, *args, **kwargs)

            try:
                with patch.object(subprocess, "Popen", guarded):
                    rc, output, reason = bounded([sys.executable, "-c", script], 2, on_line=remember)
                self.assertEqual((rc, reason), (None, "timeout"))
                self.assertEqual(len(family), 2, output)
                self.assertFalse(any(p.is_running() for p in family))
                self.assertIsNone(sibling.poll())
            finally:
                for p in family:
                    if p.is_running():
                        p.kill()
                psutil.wait_procs(family, timeout=5)
