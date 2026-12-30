"""Saturn compile-time SH-2 replacements. Nearest existing: native_c_manifest.py
validates the common envelope. Saturn needs image residency and task safety too.

Every function has {"symbol":"...", "tier":"master:awake"}. Use "both"
instead of "master" for slave-safe code, and "resumable" instead of "awake"
for code implementing the SatTaskLocal continuation ABI. These are author
attestations. Indirect calls and task switches cannot be inferred from a PC.
sha256 is the boot image hash, or image_digest() for packages that also
replace guarded or tagged code. All fields stay in the shared T0-8 schema.
"""
from dataclasses import dataclass
import hashlib
import json
from pathlib import Path
import re
import sys

import native_c_manifest as manifest
from gen_saturn_tx import guard_words

META = "sat_native_c.json"
ROOT = Path(__file__).resolve().parents[2]
LABELS = {f"{cpu}:{task}" for cpu in ("master", "both") for task in ("awake", "resumable")}
LEGACY = ("movie", "menus", "wide_cull", "auto_load", "twin_stick", "team_fight", "level_edit", "heads")


def options(ap):
    ap.add_argument("--native-c", choices=("on", "off"), help="default: use native C when present")
    ap.add_argument("--native-c-manifest", type=Path, help="default: native_c/manifest.json beside game.json")


def refuse_legacy(cfg):
    # Legacy feature tables implement arbitrary PC predicates, so disjointness
    # cannot be proved by inspecting just their first declared address.
    conflicts = [k for k in LEGACY if cfg.get(k)]
    if conflicts:
        raise ValueError(f"native_c collision with legacy Saturn call hooks: {', '.join(conflicts)}")


def zero_hook(game):
    """gen_saturn.py --zero-hook: the header lines of a game that replaces nothing. A manifest needs a function, so such a game has none, and
    without these its exe keeps the call hooks and --version gives no counts. build_inputs checks its C the same way."""
    refuse_legacy(game["saturn"])
    check_hooks({"functions": {}}, [], {k: v for k, v in game.items() if k != "native"})
    return ["#define SAT_HOOK_COUNT 0", "#define SAT_PATCH_COUNT 0"]


def sha(data):
    return hashlib.sha256(data).hexdigest()


def image_digest(boot_hash, images):
    """Bind the boot image plus each claimed resident file by tag, load address and SHA.
    The empty tag denotes flat --guard files. Input order and host paths do not matter.
    """
    if not images:
        return boot_hash
    rows = sorted((tag, base, sha(data)) for tag, (base, data) in images)
    return sha(json.dumps([boot_hash, rows], separators=(",", ":")).encode("ascii"))


@dataclass
class Package:
    path: Path
    spec: dict
    boot_hash: str
    boot: tuple
    entries: dict

    def header(self, out, cfg):
        digest = manifest.digest(self.spec)
        meta = dict(manifest=str(self.path), digest=digest.hex())
        (out / META).write_text(json.dumps(meta, indent=2) + "\n", encoding="utf-8")
        lines = [f"#define SAT_NATIVE_COUNT {len(self.entries)}",
                 "#define SAT_HOOK_COUNT 0", "#define SAT_PATCH_COUNT 0",
                 '#define SAT_NATIVE_DIGEST "' + digest.hex() + '"',
                 "#define SAT_NATIVE_BYTES {" + ", ".join(f"0x{v:02x}" for v in digest) + "}"]
        if rate := self.spec.get("tick_rate"):
            rates = manifest.simulation_rates(rate, int(cfg.get("frame_hz", 50)), (50, 60, 100, 120, 144))
            if rates[0] not in (50, 60):
                raise ValueError("Saturn tick_rate requires 50 or 60 native Hz")
            lines += [f"#define SAT_NATIVE_HZ {rates[0]}u", f"#define SAT_SIM_RATES {', '.join(map(str, rates))}, 0"]
        if not cfg.get("image_sha256"):
            lines.append(f'#define SAT_IMAGE_SHA256 "{self.boot_hash}"')
        for key in ("on_init", "on_reset"):
            if key in self.spec:
                name = self.spec[key]
                lines += [f"void {name}(void);", f"#define SAT_NATIVE_{key.upper()} {name}"]
        return lines


def validate_entries(spec):
    result = {}
    for key, entry in spec["functions"].items():
        if not isinstance(entry, dict) or entry.get("tier") not in LABELS:
            raise ValueError(f"{key}: require CPU and sleeping-task tier from {sorted(LABELS)}")
        if set(entry) - {"symbol", "tier"}:
            raise ValueError(f"{key}: Saturn supports only symbol and tier")
        pc, tag = manifest.address(key)
        if not (0x06000000 <= pc < 0x06100000 or 0x00200000 <= pc < 0x00300000):
            raise ValueError(f"{key}: outside Saturn work RAM")
        result[pc, tag] = entry
    return result


def load(args, game, guards, overlays, flat):
    if args.native_c == "off":
        return None
    folder = Path(args.game).resolve().parent
    path = args.native_c_manifest or folder / "native_c" / "manifest.json"
    if not path.exists() and args.native_c is None and args.native_c_manifest is None:
        return None
    cfg = game["saturn"]
    spec = manifest.load(path, alignment=2, game_id=game.get("id", folder.parent.name))
    entries = validate_entries(spec)
    if "expected_xex_sha256" in spec:
        raise ValueError("unsupported Saturn manifest field (expected_xex_sha256)")
    boot_file = folder / cfg["image"]
    data = boot_file.read_bytes() if boot_file.is_file() else None
    boot = int(cfg["image_base"], 0), data or b""
    boot_hash = str(cfg.get("image_sha256", "")).lower()
    if data is not None:
        if not data:
            raise ValueError("empty boot image")
        actual = sha(data)
        if boot_hash and boot_hash != actual:
            raise ValueError("boot file mismatches game.json image_sha256")
        boot_hash = actual
    if not re.fullmatch("[0-9a-f]{64}", boot_hash):
        raise ValueError("need boot image or verified game.json image_sha256")
    tagged = {tag: img for tag, _, img in overlays}
    if len(tagged) != len(overlays):
        raise ValueError("duplicate overlay tag")
    images = set()
    for pc, tag in entries:
        if tag:
            if tag not in tagged or not guard_words(pc, [tagged[tag]]):
                raise ValueError(f"{pc:08x}@{tag}: missing overlay image or outside guard")
            images.add((tag, tagged[tag]))
        else:
            if pc not in flat:
                raise ValueError(f"{pc:08x}: no flat translation")
            img = next((g for g in guards if guard_words(pc, [g])), None)
            if img:
                if img != boot:
                    images.add(("", img))
            elif boot[1] and not boot[0] <= pc <= boot[0] + len(boot[1]) - 2:
                raise ValueError(f"{pc:08x}: outside boot image")
    expected = image_digest(boot_hash, images)
    if "sha256" not in spec:
        raise ValueError("missing required sha256")
    manifest.validate(spec, alignment=2, binary_sha256=expected)
    refuse_legacy(cfg)
    # Game-level legacy tables live outside the Saturn subobject. The optional
    # native list here is a translator pass list, not a replacement table.
    check_hooks(spec, [], {k: v for k, v in game.items() if k != "native"})
    return Package(path.resolve(), spec, boot_hash, boot, entries)


@dataclass
class Row:
    """The same binding is used by binary search, direct calls and saved frames."""
    addr: int
    symbol: str
    frame: int
    computed: bool
    guard: tuple | None
    sig: str | None
    overlay: bool
    entry: dict | None

    def declaration(self):
        return f"u32 {self.symbol}(u32 a0, u32 a1, u32 a2, u32 a3);"

    def initializer(self, guard_index):
        fields = [f"0x{self.addr:08x}u", self.symbol, f"{self.frame}u"]
        if self.guard or self.entry:
            fields.append(f"sat_guard_words[{guard_index}]" if self.guard else "0")
        if self.sig or self.overlay or self.entry:
            fields.append(self.sig or "0")
        if self.overlay or self.entry:
            fields.append(str(int(self.overlay)))
        if self.entry:
            flags = ["SAT_FN_NATIVE"]
            if self.entry["tier"].startswith("master:"):
                flags.append("SAT_FN_MASTER_ONLY")
            if self.entry["tier"].endswith(":resumable"):
                flags.append("SAT_FN_RESUMABLE")
            fields.append(" | ".join(flags))
        return "    {" + ", ".join(fields) + "},"


def check_residency(rows, sigs):
    """Reject two indistinguishable bindings at a claimed PC."""
    seen = {}
    for row in rows:
        key = row.addr, row.guard, sigs.get(row.sig)
        if key in seen and (row.entry or seen[key].entry):
            raise ValueError(f"{row.addr:08x}: indistinguishable native overlay guards")
        seen[key] = row


def check_hooks(spec, paths, game=None):
    """Use T0-7 on the actual build inputs, including untracked sources."""
    if str(ROOT / "tools") not in sys.path:
        sys.path.insert(0, str(ROOT / "tools"))
    from merge_rules import hooks
    files = {"port/native_c/manifest.json": json.dumps(spec)} if spec["functions"] else {}
    if game is not None:
        files["port/game.json"] = json.dumps(game)
    for i, path in enumerate(sorted(set(paths))):
        files[f"port/input{i}/{path.name}"] = path.read_text(encoding="utf-8-sig", errors="replace")
    counts, bad = hooks.scan(files)
    if bad:
        raise ValueError("\n".join(bad))
    if counts:
        _, call, _ = next(iter(counts))
        raise ValueError(f"runtime hook or patch in zero-hook build: {call}")
    for path, text in files.items():
        if not path.endswith((".c", ".h", ".inc")):
            continue
        clean = hooks.clean_code(text)
        for body in re.findall(r"\bSatGameHooks\s+sat_game_table\s*=\s*\{([^}]*)\}", clean):
            for i, field in enumerate(body.split(",")):
                field = field.strip()
                if not field or field in ("0", "NULL"):
                    continue
                if not field.startswith(".") or re.match(r"\.(team|heads|ladder)_(enter|leave)\b", field):
                    raise ValueError(f"native_c collision: unverified Saturn hook field {i}: {field}")
            for target in re.findall(r"\.slave_worker\s*=\s*(0x[\da-fA-F]+)", body):
                for key, entry in spec["functions"].items():
                    if manifest.address(key)[0] == int(target, 16) and entry["tier"].startswith("master:"):
                        raise ValueError(f"{key}: slave worker requires both CPUs")


def build_inputs(gen, mode, override, game_sources):
    """Never link a stale table against a different manifest or silently mix modes."""
    header = (gen / "sat_game.h").read_text(encoding="utf-8")
    enabled = "#define SAT_NATIVE_COUNT " in header
    if mode == "off" and enabled:
        raise ValueError("regenerate with --native-c off to restore the translated bodies")
    if not enabled:
        if mode == "on" or (override and mode != "off"):
            raise ValueError("regenerate with --native-c on before building")
        if "#define SAT_HOOK_COUNT 0" in header:   # gen_saturn.py --zero-hook
            check_hooks({"functions": {}}, [Path(p) for p in game_sources])
        return [], []
    meta = json.loads((gen / META).read_text(encoding="utf-8"))
    path = Path(override or meta["manifest"]).resolve()
    spec = manifest.load(path, alignment=2)
    digest = manifest.digest(spec).hex()
    if digest != meta["digest"] or f'#define SAT_NATIVE_DIGEST "{digest}"' not in header:
        raise ValueError("native_c manifest changed since generation")
    sources = manifest.sources(path.parent, spec)
    inputs = set(sources + [Path(p) for p in game_sources])
    for folder in {p.parent for p in inputs}:
        inputs.update(folder.glob("*.h"))
        inputs.update(folder.glob("*.inc"))
    check_hooks(spec, inputs)
    flags = ["/I" + str(path.parent)]
    for key, value in spec.get("defines", {}).items():
        if key.startswith("SAT_NATIVE_") or key in {"SAT_CALL_HOOKS", "SAT_HOOK_COUNT", "SAT_PATCH_COUNT", "PORT_LUA_MODS"}:
            raise ValueError(f"reserved kit define: {key}")
        flags.append(f"/D{key}={value}")
    return list(map(str, sources)), flags
