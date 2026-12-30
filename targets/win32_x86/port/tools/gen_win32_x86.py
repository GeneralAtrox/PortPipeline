"""Translate a PE32 workspace for the Win32 port, optionally build and run.
Nearest existing: gen_xbox_x86.py - binds XBE and XDK imports.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess

os.environ["XBX86_PORT"] = "1"
from w32_discover import TARGET
from w32_tables import Writer
from w32_build import select_packs
from w32_parallel import analyse, discover_all, emit, revisions


def generate(exe, out, packs=(), dlls=(), dll_stride=0x1000000, dll_bases=(), pc_profile=None,
             *, jobs=1, cache=None):
    if jobs < 1:
        raise ValueError("jobs must be positive")
    discovery, core = revisions()
    catalogs = cache/discovery if cache else None
    from w32_bundle import digest, package, prepare
    root = out / "workspace"
    bundle = {}
    if dlls or pc_profile:
        work, modules, imports = prepare([exe, *dlls], root, dll_stride, dll_bases, jobs=jobs, cache=catalogs)
        image, directory = package(modules, imports, (w.buf for w in work))
        (root/"image.bin").write_bytes(image)
        bundle = dict(version=image[4], main=0, modules=modules, directory_sha256=directory,
                      image_sha256=digest(image))
    else:
        work = discover_all([(exe, root, None)], jobs, catalogs)
        imports = work[0].info["imports"]
    required = select_packs(imports, packs)
    # Both CRTs execute their own register saves and restores. Only the
    # caller's continuation needs a host landing pad across C fragments.
    watcom = bytes.fromhex("8918 894804 895008 89700c 897810 896814 8f4018 89601c ff7018")
    msvc = bytes.fromhex("8b542404 892a 895a04 897a08 89720c 896210 8b0424 894214 c7422030324356")
    saves = {a: kind for w in work for a in w.starts for kind, sig in (("watcom", watcom), ("msvc", msvc))
             if w.buf.startswith(sig, a-w.base)}
    protected = any("seh3" in fn for ws in work for fn in ws.functions.values())
    writer = Writer(out / "src", saves, protected=protected)
    roots = {f"{addr:08x}": ws.functions[addr]["source"] for ws in work for addr in ws.starts}
    bodies, refused = analyse(work, writer, jobs, cache/(core+".sqlite") if cache else None)
    emitted = list(bodies)
    emit(work, writer, bodies, jobs)
    ws = work[0]
    writer.tables(ws, sorted(emitted), exe, imports, bundle.get("image_sha256"))
    dependencies = [*TARGET.glob("port/tools/*.py"), *TARGET.glob("tools/*.py"),
                    *TARGET.glob("translator/winx86/*.py"), *TARGET.parent.glob("x86_core/translator/x86core/*.py")]
    manifest = dict(nonlocal_saves=sorted(saves), entry=ws.info["entry"], sha256=ws.info["exe_sha256"], hook_count=0,
                    roots=roots, tls=ws.info.get("tls"), **bundle,
                    emitted=len(emitted), refused=len(refused), refusals=refused,
                    imports=imports, packs=required, sources=writer.hashes,
                    generator={p.relative_to(TARGET.parent).as_posix(): hashlib.sha256(p.read_bytes()).hexdigest()
                               for p in sorted(dependencies)})
    if pc_profile:
        import w32_profile
        w32_profile.emit(out, exe, pc_profile, manifest)
    (out / "port.json").write_text(json.dumps(manifest, indent=2), encoding="utf-8")
    print(f"{len(emitted)} emitted, {len(refused)} refused, {len(writer.hashes)} C units")


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("exe", type=Path)
    ap.add_argument("--out", type=Path)
    ap.add_argument("--jobs", type=int, default=os.getenv("W32_GEN_JOBS", "1"))
    ap.add_argument("--no-cache", action="store_true", help="disable discovery and lift cache reads and writes")
    ap.add_argument("--cache", type=Path, default=os.getenv("W32_GEN_CACHE"),
                    help="private cache directory (default OUT/.w32-cache or W32_GEN_CACHE)")
    ap.add_argument("--packs", action="extend", nargs="+", default=[], metavar="PACK",
                    help="add LoadLibrary dependencies by pack or DLL name, e.g. ddraw,dsound,opengl32")
    ap.add_argument("--dll", action="append", type=Path, default=[], help="translated companion (repeatable)")
    ap.add_argument("--dll-base", action="append", type=lambda s: int(s, 0), default=[],
                    help="explicit guest base for each --dll, in the same order")
    ap.add_argument("--dll-stride", type=lambda s: int(s, 0), default=0x1000000,
                    help="spacing of candidate bases for relocated DLLs")
    ap.add_argument("--plan-only", action="store_true",
                    help="list runtime packs for static imports and explicit dynamic dependencies without translating")
    ap.add_argument("--pc-profile", type=Path, help="reviewed private setup recipe (see w32_profile.py)")
    ap.add_argument("--guest-args", default="")
    ap.add_argument("--build", action="store_true")
    ap.add_argument("--headless", action="store_true", help="also run the translated port")
    ap.add_argument("--save", type=Path)
    a = ap.parse_args()
    exe = a.exe.resolve()
    if a.plan_only:
        from winx86 import pe
        imports = []
        for path in [exe, *a.dll]:
            raw = path.read_bytes()
            info = pe.parse(raw)
            imports.extend(pe.imports(pe.image(raw, info), info))
        print(json.dumps(dict(packs=select_packs(imports, a.packs))))
        return
    if not a.out:
        ap.error("--out is required unless using --plan-only")
    out = a.out.resolve()
    if a.pc_profile and a.headless:
        ap.error("a PC profile requires setup and --assets before play")
    generate(exe, out, a.packs, a.dll, a.dll_stride, a.dll_base, a.pc_profile,
             jobs=a.jobs, cache=None if a.no_cache else a.cache or out/".w32-cache")
    if a.build or a.headless:
        from w32_build import build
        binary = build(out)
        if a.headless:
            subprocess.run([binary, "--headless", "--first-frame", "--addons", "off", "--image", out/"workspace/image.bin",
                            "--guest-args", a.guest_args, "--media", exe.parent, "--save", a.save or out/"save"], timeout=120, check=True)


if __name__ == "__main__":
    main()
