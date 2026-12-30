"""Validate compile-time native C packages and compute their canonical SHA-256.

functions maps a hex PC or PC@TAG to a C name or a typed entry. Tags are
case-sensitive. All addresses are 32-bit. Pass alignment=2 for SH-4, 4 for
PPC or leave 1 for x86. digest() returns 32 bytes for PortConsole.native_c_digest.
The digest identifies the manifest. Source content belongs to the build identity.
An explicit empty map or list with tick_rate describes rates only, without C code.

Nearest existing: dc_native_c.py - its generator accepts one console's schema only.
"""
import argparse
import hashlib
import json
from pathlib import Path, PureWindowsPath
import re

FIELDS = {"functions", "sources", "defines", "on_init", "on_reset", "game_id",
          "sha256", "expected_xex_sha256", "tick_rate"}
ENTRY = {"symbol", "tier", "keep_tx_fallback", "vmx_in", "vmx_out"}
ADDRESS = re.compile(r"(?:0[xX])?([a-fA-F0-9]{1,8})(?:@([A-Za-z0-9_.-]+))?")
RATES = (30, 50, 60, 120, 144)


def unique(pairs):
    result = {}
    for key, value in pairs:
        if key in result:
            raise ValueError(f"duplicate JSON key {key!r}")
        result[key] = value
    return result


def address(key):
    match = ADDRESS.fullmatch(key) if isinstance(key, str) else None
    if not match:
        raise ValueError(f"invalid PC or PC@TAG {key!r}")
    return int(match[1], 16), match[2]


def symbol(value):
    if not isinstance(value, str) or not re.fullmatch(r"[A-Za-z_]\w*", value, re.ASCII):
        raise ValueError(f"invalid C name {value!r}")


def entry(value):
    if isinstance(value, str):
        symbol(value)
        return
    if not isinstance(value, dict) or set(value) - ENTRY:
        raise ValueError(f"invalid function entry {value!r}")
    symbol(value.get("symbol"))
    if type(value.get("keep_tx_fallback", False)) is not bool:
        raise ValueError("expected boolean keep_tx_fallback")
    if "tier" in value and type(value["tier"]) not in (str, int):
        raise ValueError("expected a tier number or name")
    for field in ("vmx_in", "vmx_out"):
        regs = value.get(field, [])
        if not isinstance(regs, list) or any(type(v) is not int or not 0 <= v < 128 for v in regs):
            raise ValueError(f"invalid {field}")


def validate(spec, *, alignment=1, game_id=None, binary_sha256=None):
    """Return a normalized copy. Reject collisions before normalizing keys."""
    if not isinstance(spec, dict) or set(spec) - FIELDS:
        raise ValueError("expected manifest object with known fields")
    entries = spec.get("functions")
    if entries in ({}, []):
        if "tick_rate" not in spec:
            raise ValueError("empty functions require tick_rate")
        if {"on_init", "on_reset", "sources"} & spec.keys():
            raise ValueError("rate-only packages cannot declare callbacks or sources")
        entries = {}
    elif not isinstance(entries, dict):
        raise ValueError("expected functions map")
    if alignment not in (1, 2, 4):
        raise ValueError("expected alignment of 1, 2 or 4")
    functions = {}
    for key, value in entries.items():
        pc, tag = address(key)
        name = f"{pc:08x}" + (f"@{tag}" if tag else "")
        if pc % alignment or name in functions:
            raise ValueError(f"misaligned or duplicate PC {key}")
        entry(value)
        functions[name] = value
    result = dict(spec, functions=functions)
    for key in ("on_init", "on_reset"):
        if key in spec:
            symbol(spec[key])
    if "game_id" in spec:
        title = spec["game_id"]
        if not isinstance(title, str) or not title or (game_id is not None and title != game_id):
            raise ValueError("invalid or mismatched game_id")
    expected = binary_sha256.lower() if binary_sha256 is not None else None
    for key in ("sha256", "expected_xex_sha256"):
        if key in spec:
            sha = spec[key]
            if not isinstance(sha, str) or not re.fullmatch(r"[a-fA-F0-9]{64}", sha):
                raise ValueError(f"invalid {key}")
            if expected is not None and expected != sha.lower():
                raise ValueError(f"mismatched {key}")
            result[key] = expected = sha.lower()
    defines = spec.get("defines", {})
    if not isinstance(defines, dict):
        raise ValueError("expected defines map")
    for key, value in defines.items():
        symbol(key)
        if type(value) is not int:
            symbol(value)
    patterns = spec.get("sources", ["*.c"])
    if not isinstance(patterns, list) or not patterns:
        raise ValueError("expected nonempty source list")
    for pattern in patterns:
        if (not isinstance(pattern, str) or not pattern or PureWindowsPath(pattern).anchor
                or ".." in PureWindowsPath(pattern).parts or "\0" in pattern):
            raise ValueError(f"invalid source pattern {pattern!r}")
    if "tick_rate" in spec:
        rate = spec["tick_rate"]
        if not isinstance(rate, dict) or set(rate) - {"hz", "choices", "native_hz"}:
            raise ValueError("invalid tick_rate")
        hz = rate.get("hz")
        native = rate.get("native_hz", hz)
        if "native_hz" in rate and (type(native) is not int or native not in (30, 50, 60)):
            raise ValueError("tick_rate.native_hz must be 30, 50 or 60")
        choices = rate.get("choices", [hz])
        allowed = (*RATES, 100)
        if (type(hz) is not int or not isinstance(choices, list) or not choices
                or any(type(v) is not int or v not in allowed for v in choices)
                or hz not in choices or min(choices) < native or len(set(choices)) != len(choices)):
            raise ValueError("expected distinct simulation rates starting at native hz")
    return result


def simulation_rates(rate, fallback, supported=None):
    """Return the parity rate first, even when the package defaults to a faster clock."""
    hz = rate["hz"]
    native = rate.get("native_hz", hz if hz <= 60 else fallback)
    rates = list(dict.fromkeys([native, *rate.get("choices", [hz])]))
    if supported and any(r not in supported or r < native for r in rates):
        raise ValueError(f"unsupported tick_rate for this kit: {rates}")
    return rates


def loads(text, **checks):
    return validate(json.loads(text, object_pairs_hook=unique), **checks)


def sources(root, spec):
    if not spec["functions"]:
        return []
    root = Path(root).resolve()
    found = set()
    for pattern in spec.get("sources", ["*.c"]):
        files = [p.resolve() for p in root.glob(pattern) if p.is_file()]
        if not files or any(p.suffix != ".c" or root not in p.parents for p in files):
            raise ValueError(f"expected C files inside package for {pattern!r}")
        found.update(files)
    return sorted(found)


def load(path, *, check_sources=True, **checks):
    path = Path(path)
    spec = loads(path.read_text(encoding="utf-8-sig"), **checks)
    if check_sources:
        sources(path.parent, spec)
    return spec


def digest(spec):
    data = json.dumps(validate(spec), sort_keys=True, separators=(",", ":"), ensure_ascii=False)
    return hashlib.sha256(data.encode("utf-8")).digest()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("paths", nargs="+", type=Path)
    parser.add_argument("--alignment", type=int, default=1)
    for path in (args := parser.parse_args()).paths:
        try:
            spec = load(path, alignment=args.alignment)
        except (OSError, ValueError) as exc:
            parser.error(f"{path}: {exc}")
        print(digest(spec).hex(), len(spec["functions"]), path)
