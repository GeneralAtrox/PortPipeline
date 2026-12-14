"""Unpack the pinned upstream Lua release for a static build in the port output directory.

Nearest existing: port/tools/build_saturn.py - supplies SDL via vcpkg, without a restricted Lua library.
"""
from hashlib import sha256
from pathlib import Path
import tarfile

ROOT = Path(__file__).resolve().parent
ARCHIVE = ROOT / "third_party/lua-5.4.8.tar.gz"
DIGEST = "4f18ddae154e793e46eeab727c59ef1c0c0c2b744e7b94219710d76f530629ae"
OMIT = {"lua.c", "luac.c", "linit.c", "loadlib.c", "liolib.c", "loslib.c", "ldblib.c", "lcorolib.c", "lutf8lib.c"}


def sources(out):
    if sha256(ARCHIVE.read_bytes()).hexdigest() != DIGEST:
        raise ValueError("Lua source archive does not match the pinned release")
    folder = out / "lua-5.4.8"
    folder.mkdir(exist_ok=True)
    files = []
    with tarfile.open(ARCHIVE, "r:gz") as bundle:
        for item in bundle:
            name = Path(item.name)
            if not item.isfile() or name.parent.as_posix() != "lua-5.4.8/src" or name.name in OMIT:
                continue
            if name.suffix not in (".c", ".h"):
                continue
            dest = folder / name.name
            data = bundle.extractfile(item).read()
            if not dest.is_file() or dest.read_bytes() != data:
                dest.write_bytes(data)
            if name.suffix == ".c":
                files.append(dest)
    return folder, files
