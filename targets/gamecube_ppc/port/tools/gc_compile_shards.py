"""Compile large REL ports in groups of C files to avoid a compiler invocation for each tiny function.

Nearest existing: gen_gc.py batches command lines, where MSVC still starts a compilation for each input file.
"""
import re

GROUP_SIZE = 80
GROUP_BYTES = 512 * 1024
# The recursive state type ends its line anywhere: emit.compact() joins the struct's lines up to 160 characters.
LOCAL = re.compile(r"^static \w+ (px_\w+)\(|\} ?(PxState);|^GC_DIRECT_CALL\((gc_directf?_[0-9a-f]{8}),", re.M)


def write_group(folder, sources):
    """Prefix the emitter's file-local helpers, including the recursive state type, for the shared translation unit."""
    path = folder / f"shard_{sources[0].stem[3:]}.c"
    newest = max(p.stat().st_mtime for p in sources)
    lines = []
    for source in sources:
        names = [next(name for name in match.groups() if name) for match in LOCAL.finditer(source.read_text(encoding="utf-8"))]
        lines.extend(f"#define {name} {source.stem}_{name}" for name in names)
        lines.append(f'#include "../{source.name}"')
        lines.extend(f"#undef {name}" for name in names)
    text = "\n".join(lines) + "\n"
    if not path.exists() or path.read_text(encoding="utf-8") != text:
        path.write_text(text, encoding="utf-8")
    return path, newest


def group_sources(gen_dir, generated):
    """Compiled sources and their include modification times. Individually large functions form their own group."""
    functions = [p for p in generated if p.name.startswith("fn_")]
    if len(functions) < 256:
        return generated, {}
    folder = gen_dir / "shards"
    folder.mkdir(exist_ok=True)
    deps, group, size = {}, [], 0
    for path in functions:
        n = path.stat().st_size
        if group and (len(group) == GROUP_SIZE or size + n > GROUP_BYTES):
            shard, newest = write_group(folder, group)
            deps[shard] = newest
            group, size = [], 0
        group.append(path)
        size += n
    if group:
        shard, newest = write_group(folder, group)
        deps[shard] = newest
    return [p for p in generated if not p.name.startswith("fn_")] + list(deps), deps
