"""Check the tracked codebase guide, symbol lookup and submission refusals in a disposable Git repository.

Nearest existing: tools/tests/test_causal_probe.py - exercises replay comparisons, not the submission gate.
"""
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
GEN = ROOT / "tools/gen_codebase_map.py"
MERGE = ROOT / "tools/merge_check.py"


def run(*args, cwd=ROOT, status=0):
    env = dict(os.environ, PYTHONPATH=str(ROOT), PYTHONDONTWRITEBYTECODE="1", PYTHONUTF8="1")
    result = subprocess.run(args, cwd=cwd, capture_output=True, text=True, encoding="utf-8", env=env)
    if result.returncode != status:
        raise AssertionError(f"{args} returned {result.returncode}\n{result.stdout}{result.stderr}")
    return result.stdout + result.stderr


class LiveDefinitions(unittest.TestCase):
    def test_known_definitions(self):
        for symbol, path, result in [
            ("port_addon_register", "port/base/port_addon.c", "int"),
            ("audio_out_steer", "port/base/audio_out.c", "float"),
            ("gx_efb_copy", "targets/gamecube_ppc/port/runtime/gc_gx_efb.c", "void"),
        ]:
            with self.subTest(symbol=symbol):
                lines = (ROOT / path).read_text(encoding="utf-8").splitlines()
                line = next(n for n, s in enumerate(lines, 1) if s.startswith(f"{result} {symbol}("))
                self.assertEqual(run(sys.executable, GEN, "--find", symbol).strip(), f"{path}:{line} {symbol}")


class MapFixture(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.doc = self.root / "docs/CODEBASE_MAP.md"
        run("git", "init", "-q", cwd=self.root)
        # The hooks rule diffs against HEAD even when testing a stale map.
        run("git", "-c", "user.name=Fixture", "-c", "user.email=fixture@example.invalid",
            "commit", "--allow-empty", "--no-gpg-sign", "-qm", "baseline", cwd=self.root)
        self.write("config.json", "{}")
        self.write("docs/TOOLS.md", "<!-- tools-index:begin (generated from each tool's docstring by "
                   "tools/merge_check.py --write-index; do not edit by hand) -->\n<!-- tools-index:end -->\n")
        # Keep unrelated onboarding checks local to the fixture.
        self.write("tools/AutoOnboard/autoonboard.py",
                   '"""Fixture onboarding."""\nprint(\'SELFCHECK {"consoles": {}}\')\n')
        shutil.copyfile(GEN, self.root / "tools" / GEN.name)
        self.write("port/base/widget.cpp", """/* Draw widgets. More detail. */
struct Widget { int width; };
int widget_draw(int);
static void helper() { widget_draw(1); }
// int widget_draw() { }
int
widget_draw(int size)
{ return size; }
""")
        self.write("targets/example/translate.py", '''"""Translate this example.
def widget_fake(): pass
"""
class WidgetFactory:
    async def widget_build(self): pass

def widget(): pass
''')
        self.write("port/base/other.h", "typedef struct { int width; } WidgetInfo;\n")
        self.gate("--write-index")
        run("git", "add", ".", cwd=self.root)
        self.write("port/base/local.c", "int widget_local() { return 1; }\n")

    def write(self, path, text):
        file = self.root / path
        file.parent.mkdir(parents=True, exist_ok=True)
        file.write_text(text, encoding="utf-8", newline="\n")

    def generate(self, *args, status=0):
        return run(sys.executable, self.root / "tools" / GEN.name, *args, cwd=self.root, status=status)

    def gate(self, *args, status=0):
        return run(sys.executable, MERGE, "--root", self.root, *args, cwd=self.root, status=status)

    def test_deterministic_tracked_inventory(self):
        self.generate()
        first = self.doc.read_bytes()
        self.write("port/base/local.c", "int ignored() {}\n")
        self.generate()
        self.assertEqual(first, self.doc.read_bytes())
        self.assertIn(b"targets/example/translate.py", first)
        self.assertIn(b"Translate this example.", first)
        self.assertNotIn(b"local.c", first)
        listing = self.generate("--list", "port/base")
        self.assertIn("widget.cpp` (8) Draw widgets.", listing)
        self.assertIn("WidgetInfo", listing)
        self.assertNotIn("helper", listing)
        self.assertNotIn("local.c", listing)

    def test_new_file_enters_on_git_add(self):
        self.generate()
        run("git", "add", "port/base/local.c", cwd=self.root)
        self.assertIn("stale", self.generate("--check", status=1))
        self.assertEqual(self.generate("--find", "widget_local").strip(), "port/base/local.c:1 widget_local")
        self.generate()
        self.generate("--check")

    def test_substring_matches_definitions_only(self):
        self.assertEqual(self.generate("--find", "widget").splitlines(), [
            "port/base/widget.cpp:2 Widget",
            "targets/example/translate.py:7 widget",
            "port/base/other.h:1 WidgetInfo",
            "port/base/widget.cpp:7 widget_draw",
            "targets/example/translate.py:4 WidgetFactory",
            "targets/example/translate.py:5 widget_build",
        ])
        self.assertIn("No definition", self.generate("--find", "widget_local", status=1))

    def test_stale_map_refuses_both_gates(self):
        self.assertIn("missing", self.generate("--check", status=1))
        self.generate()
        self.generate("--check")
        self.gate("--fast")
        # Same number of lines, changed definition, unchanged operator tool index.
        self.write("port/base/other.h", "typedef struct { int height; } WidgetHeight;\n")
        self.assertIn("stale", self.generate("--check", status=1))
        for flags in ([], ["--fast"]):
            refusal = self.gate(*flags, status=1)
            self.assertIn("REFUSED map: docs/CODEBASE_MAP.md", refusal)
            self.assertIn("1 finding(s)", refusal)
        self.generate()
        self.gate()


if __name__ == "__main__":
    unittest.main()
