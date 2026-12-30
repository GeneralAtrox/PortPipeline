"""Bound generated Win32 shards independently of clang's translation units.
Nearest existing: w32_compile.bundles groups files after the manifest is sealed.
"""
from collections import Counter
import hashlib


def compact(lines):
    """Group complete generated statements. Leave directives, comments with
    line scope and continuations alone. Never split a long existing line."""
    if any("//" in s or s.endswith("\\") for s in lines):
        return lines
    out, group, size = [], [], 0
    for line in lines:
        directive = line.lstrip().startswith("#")
        if group and (directive or len(group) == 4 or size+len(line) > 2048):
            out.append(" ".join(group))
            group, size = [], 0
        if directive:
            out.append(line)
        elif line.strip():
            group.append(line if not group else line.lstrip())
            size += len(line)+1
    if group:
        out.append(" ".join(group))
    return out


class Shards:
    def __init__(self, directory):
        self.root = directory
        self.root.mkdir(exist_ok=True)
        self.hashes = {}
        self.numbers = Counter()
        self.pending, self.fast, self.adapters = [], [], []

    def write(self, name, lines):
        data = ("\n".join(lines) + "\n").encode("utf-8")
        if len(data.splitlines()) > 400:
            raise ValueError("oversized unit " + name)
        (self.root / name).write_bytes(data)
        self.hashes[name] = hashlib.sha256(data).hexdigest()

    def finish(self, kind, queue):
        if queue:
            self.write(f"{kind}_{self.numbers[kind]:05d}.c", queue)
            self.numbers[kind] += 1
            queue.clear()

    def append(self, kind, queue, lines):
        if kind in ("fast", "slow"):
            lines = compact(lines)
        self.enqueue(kind, queue, lines)

    def enqueue(self, kind, queue, lines):
        limit = 400 if kind in ("guest", "slow") else 395
        if len(lines) > limit:
            raise ValueError("oversized " + kind + " fragment")
        if len(queue)+len(lines) > limit:
            self.finish(kind, queue)
        queue.extend(lines)

    def flush_fast(self):
        self.finish("fast", self.fast)

    def flush(self):
        self.finish("slow" if self.program else "guest", self.pending)
        self.finish("adapters", self.adapters)
