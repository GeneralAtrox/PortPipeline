"""Keeps the console folders that use the shared x86 core in step with it.

usage: python targets/x86_core/forward.py          write them (after any edit under targets/x86_core)
       python targets/x86_core/forward.py --check   exit 1 when one is out of date
Two things of a console folder follow the core:
  - runtime/NAME: one line that includes the core's runtime file of the same name. The port kits compile and include the
    console's own runtime folder by path, and rebuild when a file there changes;
  - translator/PACKAGE/core_rev.py: a hash of the core translator. The port kits keep translated C while the files of that
    folder are unchanged.
Each names the hash of what it stands for, so an edit to the core changes them and stale objects or C are made again.
check() runs when a console's translator package is imported: a forgotten update stops the build instead of using old
code. Nearest existing: none; the other consoles share no translator.
"""
import hashlib
import pathlib
import sys

CORE = pathlib.Path(__file__).resolve().parent
TARGETS = CORE.parent
CONSOLES = {"xbox_x86": "xbx86", "win32_x86": "winx86"}
OWN = {"win32_x86": ("xb_x87_trans.c",)}  # a console's own file of that name
RUNTIME = ("xb_rt.h", "xb_sse.h", "xb_mmx.h", "xb_x87.h", "xb_x87_inline.h", "xb_x87_ieee.h", "xb_x87.c", "xb_x87_conv.c", "xb_x87_num.c", "xb_x87_trans.c",
           "xb_runner.c", "xb_seg.c")


def _hash(paths):
    h = hashlib.sha256()
    for p in paths:
        h.update(p.name.encode() + b"\0" + p.read_bytes().replace(b"\r\n", b"\n") + b"\0")
    return h.hexdigest()[:16]


def wanted():
    """{path: text} of every file the core decides."""
    rev = _hash(sorted((CORE / "translator" / "x86core").glob("*.py")))
    out = {}
    for console, package in CONSOLES.items():
        for name in RUNTIME:
            if name in OWN.get(console, ()):
                continue
            out[TARGETS / console / "runtime" / name] = (
                "/* written by targets/x86_core/forward.py: the shared x86 core's file, hash %s */\n"
                "#include \"../../x86_core/runtime/%s\"\n" % (_hash([CORE / "runtime" / name]), name))
        out[TARGETS / console / "translator" / package / "core_rev.py"] = (
            "\"\"\"Written by targets/x86_core/forward.py: the hash of the shared translator (x86_core/translator/x86core).\"\"\"\n"
            "CORE = \"%s\"\n" % rev)
    return out


def stale():
    return [p for p, text in wanted().items()
            if not p.is_file() or p.read_bytes().replace(b"\r\n", b"\n") != text.encode()]


def attach(package_path):
    """For a console's translator package: check, make x86core importable, and let the package find its modules."""
    check()
    core = CORE / "translator"
    if str(core) not in sys.path:
        sys.path.insert(0, str(core))
    package_path.append(str(core / "x86core"))


def check():
    bad = stale()
    if bad:
        raise RuntimeError("the shared x86 core changed: run python targets/x86_core/forward.py (out of date: %s%s)"
                           % (bad[0].relative_to(TARGETS), " and %d more" % (len(bad) - 1) if len(bad) > 1 else ""))


def main():
    bad = stale()
    if "--check" in sys.argv[1:]:
        for p in bad:
            print("out of date:", p.relative_to(TARGETS))
        return 1 if bad else 0
    text = wanted()
    for p in bad:
        p.write_text(text[p], encoding="utf-8", newline="\n")
    print("forward: %d of %d files written" % (len(bad), len(text)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
