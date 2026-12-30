"""A workspace's inputs for the translator: the loaded image and the function catalogue the console's catalog_inputs.py wrote
(image.bin, image.json, catalog_inputs.json). The image is data: it is read and decoded, never run.

What differs per console is the Workspace subclass in its own package: how an import slot is named and called, whether
guest threads run at the same time, and what else stops a function."""
import bisect
import importlib
import json
import pathlib
import sys

PACKAGES = {"xbox_x86": "xbx86", "win32_x86": "winx86"}


def open_ws(root):
    """The console's Workspace of the folder root: image.json "platform" (absent: an original Xbox workspace)."""
    info = json.loads((pathlib.Path(root) / "image.json").read_text(encoding="utf-8"))
    target = info.get("platform", "xbox_x86")
    path = str(pathlib.Path(__file__).resolve().parents[3] / target / "translator")
    if path not in sys.path:
        sys.path.insert(0, path)
    return importlib.import_module(PACKAGES[target] + ".workspace").Workspace(root)


class Workspace:
    IMPORT = "import"  # what a call through an import slot is called in a blocker's name
    inline_helpers = False  # frame helpers (__chkstk, __EH_prolog) are translated into their callers (inline.py)
    wide = False  # the judge takes int3, the x87 function instructions and every table proof (wide.py)
    threads = False    # guest threads can run at the same time: a lock prefix then means something

    def __init__(self, root):
        root = pathlib.Path(root)
        self.root = root
        self.info = json.loads((root / "image.json").read_text(encoding="utf-8"))
        self.buf = (root / "image.bin").read_bytes()
        self.base = self.info["base"]
        assert len(self.buf) == self.info["image_size"], "image.bin is not the size image.json records"
        cat = json.loads((root / "catalog_inputs.json").read_text(encoding="utf-8"))
        self.functions = {int(f["addr"], 16): f for f in cat["functions"]}
        self.starts = sorted(self.functions)
        self.sections = self.info["sections"]

    def section(self, va):
        for s in self.sections:
            if s["va"] <= va < s["va"] + s["vsize"]:
                return s
        return None

    def limit(self, addr):
        """The first address a body starting at addr may not reach: the next function start, or its section's end."""
        s = self.section(addr)
        if s is None:
            return addr
        end = s["va"] + min(s["vsize"], s["rawsize"])
        i = bisect.bisect_right(self.starts, addr)
        return min(end, self.starts[i]) if i < len(self.starts) else end

    def is_import_slot(self, va):
        return False

    def import_at(self, va):
        """(name, "code" or "data", argument bytes the call removes or None) of the import slot at va, or None."""
        return None

    def import_call(self, e, slot, site):
        """The C statement that calls the import e through its slot from the instruction at site."""
        raise NotImplementedError

    def blockers(self, addr, w):
        """{blocker: count} the console knows of the function at addr, walked as w, that its instructions do not show."""
        return {}
