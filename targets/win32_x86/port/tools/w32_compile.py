"""Compile generated C in like-optimized groups. Use compiler-reported
dependencies, including nested .inc files, for reproducible object reuse.
Nearest existing: w64_compile.py groups clang-cl inputs with a global header stamp.
"""
from concurrent.futures import ThreadPoolExecutor
from functools import cache
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess


# Entries and adapters contain only tables and ABI glue. Keep the larger
# control-flow shards separate, in particular /O1 slow vs /O2 fast.
WIDTH = {"fast": 16, "slow": 16, "guest": 16, "adapters": 32, "entries": 32}
SHARD = re.compile(r"(?:(fast|slow|guest|adapters)_\d{5}|(entries)_\d+)\.c")


def bundles(paths, folder):
    """Leave runtime, fixture and unnumbered table units independent."""
    queues = {}
    for path in paths:
        match = SHARD.fullmatch(path.name)
        if match:
            queues.setdefault(match[1] or match[2], []).append(path)
        else:
            yield path
    for kind, units in queues.items():
        folder.mkdir(exist_ok=True)
        width = WIDTH[kind]
        for i in range(0, len(units), width):
            group = units[i:i+width]
            if len(group) == 1:
                yield group[0]
                continue
            path = folder/f"{kind}_bundle_{i//width:05}.c"
            data = "".join(f'#include "{u.resolve().as_posix()}"\n' for u in group).encode()
            if not path.is_file() or path.read_bytes() != data:
                path.write_bytes(data)
            yield path


def compile_all(sources, obj, cc, env, flags, clang, *, thin_lto=False):
    if thin_lto:
        if not clang:
            raise ValueError("ThinLTO requires clang-cl")
        flags = [*flags, "-flto=thin"]
    if len({p.stem.lower() for p in sources}) != len(sources):
        raise ValueError("duplicate object name")
    paths = list(bundles(sources, obj/"bundles")) if clang else sources
    if len({p.stem.lower() for p in paths}) != len(paths):
        raise ValueError("duplicate bundle name")
    env = dict(env, VSLANG="1033")
    options = [env.get(k) for k in ("INCLUDE", "CL", "_CL_")]
    base = repr((str(cc), cc.stat().st_mtime_ns, flags, options)).encode()

    @cache
    def digest(path):
        return hashlib.sha256(path.read_bytes()).digest()

    def one(path):
        path = path.resolve()
        target = obj/(path.stem+".obj")
        key = target.with_suffix(".key")
        args = ["/std:c11"] if path.suffix == ".c" else ["/std:c++20", "/EHsc", "/permissive-"]
        cold = path.name.startswith("slow_")
        args += [f for f in flags if f != "/O2" or not cold]
        if cold:
            args.append("/O1")

        def stamp(deps):
            h = hashlib.sha256(base + repr((path, args, deps)).encode())
            h.update(digest(path))
            for filename in deps:
                h.update(digest(Path(filename)))
            return h.hexdigest()

        if target.is_file() and key.is_file():
            try:
                value, deps = json.loads(key.read_bytes())
                if value == stamp(deps):
                    return target
            except (OSError, ValueError, TypeError):
                pass
        key.unlink(missing_ok=True)
        result = subprocess.run([cc, *args, "/showIncludes", path, f"/Fo{target}"], cwd=obj, env=env,
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=1200)
        deps, log = set(), []
        for line in result.stdout.decode(errors="replace").splitlines():
            if line.startswith("Note: including file:"):
                deps.add(line.split(":", 2)[2].strip())
            else:
                log.append(line)
        if result.returncode or any("warning " in line for line in log):
            raise RuntimeError("\n".join(log))
        ordered = sorted(deps)
        key.write_text(json.dumps([stamp(ordered), ordered]), encoding="utf-8")
        return target

    with ThreadPoolExecutor(max_workers=int(os.getenv("W32_JOBS", "2"))) as pool:
        return list(pool.map(one, paths))
