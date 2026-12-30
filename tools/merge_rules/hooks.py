"""Reject added hook registrations, replacement tables and code patches.

The merge base's actual entries form the per-path allow-list. Exact entries
can disappear, but a different target or callback cannot use the vacant slot.
A collision with a compiled replacement is never allowed, even on the base.

Nearest existing: tools/merge_check.py - count-only allowances cannot
distinguish a moved registration from an existing one at the same path.
"""
import ast
from collections import Counter, defaultdict
import json
from pathlib import PurePosixPath
import re
import subprocess

import native_c_manifest as manifest

CODE = {".c", ".h", ".cpp", ".hpp", ".cc", ".cxx", ".inl", ".inc"}
TABLES = {"wrap", "native", "tx_edits", "move_tables", "code_patches", "patches"}
CALL = re.compile(r"\b(\w+_hook_add|port_hook_call|(?:\w+_)?(?:patch\w*|"
                  r"code_(?:write|patch)\w*|write_(?:code|insn)\w*|poke_code\w*|"
                  r"write_instruction\w*|(?:w|write|poke)_?u?(?:8|16|32|64)))\s*\(", re.I)
COMMENT = re.compile(r"""//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\])*"|'(?:\\.|[^'\\])*'""", re.S)
NUMBER = re.compile(r"\b(?:0[xX][0-9a-fA-F]+|[0-9]+)[uUlL]*\b")
DEFINE = re.compile(r"(?m)^[ \t]*#[ \t]*define\s+(\w+)\s+\(*\s*(0[xX][\da-fA-F]+|\d+)[uUlL]*\b")
WRITE = re.compile(r"(?:^|_)(?:w|write|poke)_?u?(?:8|16|32|64)$", re.I)
CONSTANT = re.compile(r"\bconst\s+(?:u32|uint32_t|unsigned)\s+(\w+)\s*(?:\[\d*\])?\s*=\s*"
                      r"(\{[^{}]*\}|(?:0[xX][\da-fA-F]+|\d+)[uUlL]*)\s*;")
PUNCT = re.compile(r"[(),]")


def relevant(path):
    p = PurePosixPath(path)
    return "third_party" not in p.parts and (p.suffix.lower() in CODE or p.suffix.lower() == ".json"
                                             or p.name == "build.py")


def scope(path):
    """A game owns its port/ subtree, including add-ons and overlay tables."""
    p = PurePosixPath(path)
    if "port" in p.parts:
        return PurePosixPath(*p.parts[:p.parts.index("port")])
    return p.parent.parent if p.parent.name == "native_c" else p.parent


def arguments(text, start):
    args, depth = [], 0
    for m in PUNCT.finditer(text, start):
        if m[0] == "(":
            depth += 1
        elif m[0] == ")" and depth:
            depth -= 1
        elif not depth:
            args.append(text[start:m.start()].strip())
            if m[0] == ")":
                return args
            start = m.end()
    return []


def literal(s):
    return int(s.rstrip("uUlL"), 16 if s.lower().startswith("0x") else 10)


def clean_code(text):
    # Keep string arguments distinct while hiding any code-like text inside.
    def hide(m):
        if m[0].startswith("/"):
            return " "
        return "quoted_" + m[0].encode().hex()
    return COMMENT.sub(hide, text)


def registrations(clean, constants):
    for match in CALL.finditer(clean):
        name = match[1]
        args = arguments(clean, match.end())
        if not args:
            continue
        # Skip API declarations and definitions, but keep macro bodies.
        prefix = clean[clean.rfind("\n", 0, match.start()) + 1:match.start()]
        if re.fullmatch(r"\s*(?:(?:static|extern|inline|__forceinline)\s+)*(?:void|int|bool|u32)\s+", prefix):
            continue
        target = args[1] if name.endswith("_hook_add") and len(args) > 1 else args[0]
        # Distinguish ordinary data writes from literal or named code sites.
        if WRITE.search(name) and not (NUMBER.fullmatch(target) or target in constants or
                                       re.search("site|code|patch|insn", target, re.I)):
            continue
        pcs = {literal(n) for n in NUMBER.findall(target)}
        for word in re.findall(r"\b[A-Za-z_]\w*\b", target):
            pcs.update(constants.get(word, ()))
        signature = re.sub(r"\s+", "", ",".join(args))
        for pc in sorted(pcs) or [None]:
            yield f"{name}({signature})", (pc,) if pc is not None else ()


def tables(node, context=""):
    if isinstance(node, dict):
        for key, value in node.items():
            if key not in TABLES:
                yield from tables(value, f"{context}/{key}")
            elif isinstance(value, dict):
                for pc, entry in value.items():
                    yield f"{context}/{key}", pc, entry
            elif value:
                for entry in value if isinstance(value, list) else [value]:
                    pc = entry.get("address", entry.get("addr", entry.get("func"))) if isinstance(entry, dict) else None
                    yield f"{context}/{key}", pc, entry
    elif isinstance(node, list):
        for child in node:
            tag = child.get("id", "") if isinstance(child, dict) else ""
            yield from tables(child, f"{context}@{tag}")


def scan(files):
    """Return per-file registration counts and unconditional refusals."""
    counts, bad = Counter(), []
    native, constants = defaultdict(set), defaultdict(lambda: defaultdict(set))
    code = {}
    for path, text in files.items():
        game = scope(path)
        if PurePosixPath(path).parts[-2:] == ("native_c", "manifest.json"):
            try:
                spec = manifest.loads(text)
                native[game].update(manifest.address(k)[0] for k in spec["functions"])
            except ValueError as exc:
                bad.append(f"hooks: {path}: {exc}")
        elif PurePosixPath(path).suffix.lower() in CODE:
            clean = code[path] = clean_code(text)
            for name, value in DEFINE.findall(clean):
                constants[game][name].add(literal(value))
            for name, value in CONSTANT.findall(clean):
                constants[game][name].update(literal(n) for n in NUMBER.findall(value))

    def record(path, signature, pcs):
        game = scope(path)
        targets = tuple(sorted(pcs))
        counts[path, signature, targets] += 1
        for pc in native[game].intersection(targets):
            bad.append(f"hooks: {path}: native_c collision at 0x{pc:08x} ({signature[:100]})")

    for path, text in files.items():
        p = PurePosixPath(path)
        if path in code:
            for signature, pcs in registrations(code[path], constants[scope(path)]):
                record(path, signature, pcs)
        elif p.name == "build.py" and "HOOK_PCS" in text:
            # Some add-ons generate their C address arrays from Python.
            # Read literal declarations only, never run the build script.
            try:
                for node in ast.parse(text).body:
                    if isinstance(node, ast.Assign) and any(isinstance(t, ast.Name) and t.id == "HOOK_PCS"
                                                            for t in node.targets):
                        for pc in ast.literal_eval(node.value):
                            if type(pc) is not int:
                                raise ValueError("expected integer hook PC")
                            record(path, "HOOK_PCS", [pc])
            except (ValueError, SyntaxError, TypeError) as exc:
                bad.append(f"hooks: {path}: {exc}")
        elif p.name in ("game.json", "overlays.json"):
            try:
                data = json.loads(text, object_pairs_hook=manifest.unique)
                for kind, key, entry in tables(data):
                    pcs = []
                    if isinstance(key, str) and manifest.ADDRESS.fullmatch(key):
                        pcs = [manifest.address(key)[0]]
                    elif type(key) is int:
                        pcs = [key]
                    if kind.endswith("/tx_edits") and key is None and isinstance(entry, str):
                        target = (p.parent / entry).as_posix()
                        if target not in files:
                            raise ValueError(f"missing tracked edit file {entry}")
                        edits = json.loads(files[target], object_pairs_hook=manifest.unique)
                        # A new edit in an existing file is a new patch too.
                        for section, rows in edits.items():
                            for row in rows if isinstance(rows, list) else [rows]:
                                fn = row.get("func") if isinstance(row, dict) else None
                                sites = [manifest.address(fn)[0]] if isinstance(fn, str) and manifest.ADDRESS.fullmatch(fn) else []
                                record(target, section + " " + json.dumps(row, sort_keys=True), sites)
                    record(path, f"{kind} {key} " + json.dumps(entry, sort_keys=True), pcs)
            except (ValueError, AttributeError) as exc:
                bad.append(f"hooks: {path}: {exc}")
    return counts, bad


def compare(current, baseline):
    counts, bad = scan(current)
    allowed, _ = scan(baseline)
    for (path, signature, pcs), n in sorted((counts - allowed).items()):
        targets = ", ".join(f"0x{x:08x}" for x in pcs)
        bad.append(f"hooks: {path}: {n} new {signature[:160]} {targets}".rstrip())
    return bad


def check(root, paths, ref):
    """Read only changed base blobs. Unchanged files share the current snapshot."""
    def git(*args):
        return subprocess.check_output(["git", *args], cwd=root, timeout=60).decode("utf-8-sig", "replace")

    try:
        current = {name: p.read_text(encoding="utf-8-sig", errors="replace")
                   for p in paths if relevant(name := p.relative_to(root).as_posix())}
        base = git("merge-base", ref, "HEAD").strip() if ref else "HEAD"
        old = current.copy()
        changed = git("diff", "--no-renames", "--name-status", "-z", base, "--").split("\0")
        for status, name in zip(changed[::2], changed[1::2]):
            if not relevant(name):
                continue
            if status == "A":
                old.pop(name, None)
            else:
                old[name] = git("show", f"{base}:{name}")
        return compare(current, old)
    except (OSError, ValueError, subprocess.SubprocessError) as exc:
        return [f"hooks: cannot audit {ref or 'HEAD'}: {exc}"]
