"""Shared guest compiler options and LLVM profile validation.
Nearest existing: targets/xbox360_ppc/port/tools/xb_build_flags.py, which also handles MSVC PGO.
"""
import hashlib
import os
import re
import shutil
import subprocess
from dataclasses import dataclass
from pathlib import Path


def hot_list(game, *, xbox=True):
    """Guest PCs in the existing hot.txt or the optional hot_functions.txt."""
    hot = set()
    if xbox and os.environ.get("XB_GEN_HOT") == "0":
        return hot
    for name in ("hot.txt", "hot_functions.txt"):
        path = game / name
        if not path.is_file():
            continue
        for line in path.read_text(encoding="utf-8-sig").splitlines():
            for pc in line.partition("#")[0].lower().split():
                addr = pc.removeprefix("fn_").removeprefix("0x")
                if not re.fullmatch("[0-9a-f]{1,8}", addr):
                    raise SystemExit(f"{path}: expected a guest address, got {pc!r}")
                hot.add(f"fn_{int(addr, 16):08x}")
    return hot


def build_options(ap, msvc=True):
    ap.add_argument("--pgo", choices=("off", "gen", "use"), default="off",
                    help="profile translated functions (MSVC by default, LLVM with explicit clang-cl)" if msvc else
                         "profile translated functions with clang-cl")
    ap.add_argument("--pgo-profile", type=Path,
                    help=("MSVC .pgd file, or " if msvc else "") + "clang-cl .profraw (gen) / merged .profdata (use)")
    ap.add_argument("--thin-lto", choices=("off", "on"), default="off",
                    help="ThinLTO across translated clang-cl functions with lld-link")


@dataclass(frozen=True)
class LLVM:
    linker: str = ""
    flags: tuple = ()
    runtime: str = ""
    digest: str = ""
    msvc_link: tuple = ()
    pgort: str = ""


def llvm_build(clang, env, pgo="off", profile=None, thin="off"):
    """Check prerequisites before generating tables or touching existing objects."""
    if pgo == "off" and profile:
        raise SystemExit("--pgo-profile requires --pgo gen or use")
    if pgo == "off" and thin == "off":
        return LLVM()
    if not clang:
        raise SystemExit("PGO and ThinLTO require --guest-compiler clang-cl and an installed clang-cl")
    sibling = Path(clang).with_name("lld-link.exe")
    path = next((v for k, v in env.items() if k.upper() == "PATH"), "")
    linker = str(sibling) if sibling.is_file() else shutil.which("lld-link.exe", path=path)
    if not linker:
        raise SystemExit("PGO and ThinLTO require lld-link.exe alongside clang-cl or on the VS PATH")
    flags = ["/clang:-flto=thin"] if thin == "on" else []
    runtime = digest = ""
    if pgo == "gen":
        if profile and (profile.is_dir() or profile.suffix.lower() != ".profraw"):
            raise SystemExit("--pgo gen expects a .profraw output pattern")
        raw = profile.resolve() if profile else "default_%p.profraw"
        flags.append(f"/clang:-fprofile-instr-generate={raw}")
        resource = subprocess.run([clang, "/clang:-print-resource-dir"], env=env, capture_output=True, text=True)
        lib = Path(resource.stdout.strip()) / "lib/windows/clang_rt.profile-x86_64.lib"
        if resource.returncode or not lib.is_file():
            raise SystemExit(f"--pgo gen requires the x64 clang profile runtime ({lib})")
        runtime = str(lib)
    if pgo == "use":
        if not profile or not profile.is_file():
            raise SystemExit("--pgo use requires --pgo-profile pointing to merged llvm-profdata output")
        with profile.open("rb") as f:
            if f.read(8) != b"\xfflprofi\x81":
                raise SystemExit("--pgo-profile must be an indexed profile. Run llvm-profdata merge first")
            f.seek(0)
            digest = hashlib.file_digest(f, "sha256").hexdigest()
        flags.append(f"/clang:-fprofile-instr-use={profile.resolve()}")
    print(f"LLVM guest flags: {flags}, linker: {linker}", flush=True)
    return LLVM(linker, tuple(flags), runtime, digest)
