"""Prepare an ordinary native_c manifest for a verified B2 delivery.

Use --builtin [--hires] to stage the bundled GEAE8P thunk. Alternatively
run on a staged port directory after putting the verified GcThunk source
under native_c/sdk/. Supply its SHA-256 from the verification record.
Review stdout and install as native_c/manifest.json only on success.
The old audio add-on must stay disabled. Only --builtin creates a source in the staged port.
"""
import argparse
import hashlib
import json
from pathlib import Path
import re

from gc_native_c import NativeC, manifest
from gc_sdk import body, dol_sections, signature

# One supported revision. A masked match on another disc only suggests a
# name. Its ABI and implementation still need independent verification.
B2 = {
    "game_id": "GEAE8P",
    "sha256": "87c240acb746c5a09e95dd84021f78643eaa6721d8edc96ed87d3b6b3bcbae54",
    "pc": 0x8027383c, "size": 296,
    "signature": "17dbb927ff9f6231e8d7c8b8581b924b0f596acfda83702c99b2a39017a23faf",
}


def identify(binary, slot=B2):
    dol = binary.read_bytes()
    if hashlib.sha256(dol).hexdigest() != slot["sha256"]:
        raise ValueError("wrong MusyX DOL")
    code = body(dol, dol_sections(dol), slot["pc"], slot["size"])
    if signature(code) != slot["signature"]:
        raise ValueError("wrong MusyX signature")
    return slot["pc"]


def prepare(game, binary, source, verified_sha256, symbol, *, slot=B2):
    pc = identify(binary, slot)
    cfg = json.loads((game / "game.json").read_text(encoding="utf-8-sig"))
    if cfg["id"] != slot["game_id"] or cfg.get("musyx") != "run":
        raise ValueError("expected matching game and translated MusyX")
    root = (game / "native_c").resolve()
    source = source.resolve()
    if root / "sdk" not in source.parents or source.suffix != ".c":
        raise ValueError("expected native_c/sdk/*.c")
    if hashlib.sha256(source.read_bytes()).hexdigest() != verified_sha256:
        raise ValueError("B2 source digest mismatch")
    manifest.symbol(symbol)
    text = source.read_text(encoding="utf-8-sig")
    if not re.search(r"\bvoid\s+" + re.escape(symbol) +
                     r"\s*\(\s*const\s+TcArgs\s*\*\s*\w+\s*,\s*GcRet\s*\*\s*\w+\s*\)\s*\{", text):
        raise ValueError("missing B2 GcThunk definition")

    existing = NativeC(game, None, cfg["id"], binary)
    if pc in existing.functions or symbol in existing.functions.values():
        raise ValueError("MusyX native_c collision")
    spec = dict(existing.spec, game_id=cfg["id"], sha256=slot["sha256"])
    spec["functions"] = dict(spec.get("functions", {}), **{f"{pc:08x}": symbol})
    spec["sources"] = sorted(set(spec.get("sources", ["*.c"] if existing.functions else []))
                             | {source.relative_to(root).as_posix()})
    spec = manifest.validate(spec, alignment=4)
    existing.functions[pc] = symbol
    existing.audit(manifest.sources(root, spec) + list(root.rglob("*.h")) + list(root.rglob("*.inl")))
    existing.declared_hooks(cfg.get("hooks", ()))
    if existing.hook_count or existing.patch_count:
        raise ValueError("MusyX requires zero hooks and patches")
    return spec


def stage(game, binary, hires=False):
    """Create only the requested unit. Never overwrite the staged manifest or source."""
    identify(binary)
    sdk = Path(__file__).resolve().parents[1] / "sdk"
    data = (sdk / "data_get_sample.c").read_bytes()
    symbol = "gc_b2_data_get_sample"
    if hires:
        data = b"#define GC_B2_PCM 1\n" + data
        symbol = "gc_b2_pcm_data_get_sample"
    root = (game / "native_c").resolve()
    path = root / "sdk" / "data_get_sample.c"
    if path.resolve().parent.parent != root:
        raise ValueError("expected native_c/sdk inside the package")
    path.parent.mkdir(parents=True, exist_ok=True)
    created = not path.exists()
    if created:
        with path.open("xb") as f:
            f.write(data)
    try:
        return prepare(game, binary, path, hashlib.sha256(data).hexdigest(), symbol)
    except Exception:
        if created:
            path.unlink()
        raise


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--game", type=Path, required=True)
    parser.add_argument("--dol", type=Path, required=True)
    choice = parser.add_mutually_exclusive_group(required=True)
    choice.add_argument("--source", type=Path)
    choice.add_argument("--builtin", action="store_true")
    parser.add_argument("--hires", action="store_true", help="use matching SOALHRA1 samples.bin instruments")
    parser.add_argument("--verified-sha256")
    parser.add_argument("--symbol")
    a = parser.parse_args()
    if a.builtin:
        if a.verified_sha256 or a.symbol:
            parser.error("--builtin supplies its own source and symbol")
        spec = stage(a.game, a.dol, a.hires)
    else:
        if a.hires or not a.verified_sha256 or not a.symbol:
            parser.error("--source requires --verified-sha256 and --symbol, --hires requires --builtin")
        spec = prepare(a.game, a.dol, a.source, a.verified_sha256, a.symbol)
    print(json.dumps(spec, indent=2))
