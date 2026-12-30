"""Count compiled game registrations, including optional diagnostics.

Nearest existing: tools/merge_rules/hooks.py recognizes shared add-on APIs.
Xenon also has startup XbFn table assignments and native.json wrappers.
"""
from collections import defaultdict
import json
from pathlib import Path
import re

from merge_rules import hooks
import native_c_manifest as manifest

TOKEN = r"(?:0[xX][\da-fA-F]+[uUlL]*|\w+)"
ASSIGN = re.compile(r"(?:xb_fn_table\s*\[[^]]+\]\s*\.|->)\s*fn\s*=(?!=)")
MATCH = re.compile(r"xb_fn_table\s*\[[^]]+\]\s*\.addr\s*==\s*(" + TOKEN + ")")
ARRAY = re.compile(r"\b(hooks|observers)\s*\[\s*\]\s*=\s*\{(.*?)\}\s*;", re.S)


def code_files(game, sources):
    # Follow local includes only. Inactive build directories, tools and unrelated
    # game profiles beside this one do not contribute any compiled registrations.
    pending = [*game.glob("*.c"), *sources]
    if (game / "xb_game.h").is_file():
        pending.append(game / "xb_game.h")
    roots = {game.resolve(), *(s.parent.resolve() for s in sources)}
    seen = set()
    while pending:
        path = pending.pop().resolve()
        if path in seen:
            continue
        seen.add(path)
        text = path.read_text(encoding="utf-8-sig")
        yield path, hooks.clean_code(text)
        for name in re.findall(r'(?m)^\s*#\s*include\s*"([^"]+)"', text):
            child = (path.parent / name).resolve()
            if child.suffix.lower() in hooks.CODE and child.is_file() and roots.intersection(child.parents):
                pending.append(child)


def guest_overrides(profile):
    """The dispatch override precedes the table, even for compiled entries."""
    switch = Path(__file__).resolve().parents[1] / "runtime/xb_guest_switch.h"
    defines = dict(hooks.DEFINE.findall(profile))
    text = hooks.clean_code(switch.read_text(encoding="utf-8"))
    active = False
    for line in text.splitlines():
        if line.startswith(("#if", "#elif")):
            condition = re.fullmatch(r"#(?:if|elif) defined\((\w+)\)(?: && \1 == (\w+))?", line)
            if not condition:
                raise ValueError(f"unrecognized dispatch guard {line}")
            name, value = condition.groups()
            active = name in defines and (not value or hooks.literal(defines[name]) == hooks.literal(value))
        elif line.startswith("#endif"):
            active = False
        elif active:
            for pc in re.findall(r"\btarget\s*==\s*(0x[\da-fA-F]+)", line):
                yield int(pc, 16)


def registrations(game, sources, entries, occupied=None):
    found = [0, 0, 0]

    def record(kind, pc, path):
        if pc is None:
            raise SystemExit(f"{path}: unresolved guest registration")
        if pc in entries:
            raise SystemExit(f"{path}: native_c collision at 0x{pc:08x}")
        if occupied is not None:
            occupied.add(pc)
        found[kind] += 1

    def read(path):
        return json.loads(path.read_text(encoding="utf-8-sig"), object_pairs_hook=manifest.unique)

    def address(key):
        return key if type(key) is int else manifest.address(key)[0]

    try:
        legacy = game / "native.json"
        if legacy.exists():
            for key in read(legacy):
                record(0, address(key), legacy)
        for name in ("game.json", "overlays.json"):
            path = game / name
            if not path.exists():
                continue
            for tag, key, entry in hooks.tables(read(path)):
                table = tag.split("/")[-1]
                if table == "native" and key is None:  # e.g. the wait_loops pass
                    continue
                if table == "tx_edits" and key is None and isinstance(entry, str):
                    for rows in read(path.parent / entry).values():
                        for row in rows if isinstance(rows, list) else [rows]:
                            record(1, address(row.get("func")), path)
                else:
                    record(int(table not in ("wrap", "native")), address(key), path)
        code = dict(code_files(game, sources))
        for pc in guest_overrides(code.get((game / "xb_game.h").resolve(), "")):
            record(0, pc, "xb_guest_switch.h")
        constants = defaultdict(set)
        for text in code.values():
            for name, value in hooks.DEFINE.findall(text) + hooks.CONSTANT.findall(text):
                constants[name].update(hooks.literal(n) for n in hooks.NUMBER.findall(value))

        def resolve(token):
            if hooks.NUMBER.fullmatch(token):
                return hooks.literal(token)
            values = constants.get(token, ())
            return next(iter(values)) if len(values) == 1 else None

        for path, text in code.items():
            for signature, pcs in hooks.registrations(text, constants):
                name = signature.partition("(")[0]
                kind = int(not (name.endswith("_hook_add") or name == "port_hook_call"))
                for pc in pcs or [None]:
                    record(kind, pc, path)
            if "xb_fn_table" not in text:
                continue
            start = 0
            for assign in ASSIGN.finditer(text):
                block = text[start:assign.start()]
                start = assign.end()
                arrays = ARRAY.findall(block)
                if arrays:
                    name, body = arrays[-1]
                    rows = re.findall(r"\{\s*(" + TOKEN + r")\s*,", body)
                    if not rows or len(rows) != body.count("{"):
                        raise ValueError(f"{path}: unresolved dispatch table")
                    # Observers replacing dispatch entries still count toward the hook gate.
                    if name == "observers":
                        found[2] += len(rows)
                    for token in rows:
                        record(0, resolve(token), path)
                else:
                    matches = MATCH.findall(block)
                    record(0, resolve(matches[-1]) if matches else None, path)
    except (OSError, ValueError, AttributeError) as exc:
        raise SystemExit(f"{game}: cannot verify guest registrations: {exc}") from exc
    return tuple(found)
