"""Validate save grammars and apply typed, coupled changes to authentic saves.

Nearest existing: tools/mutation_check.py - tests the judge by mutating C, with no save schema.
"""
import copy
import hashlib
import json
import math
import re
import struct
import sys
from pathlib import Path

import save_layers
from save_sweep_seal import mirror, seal

ROOT = Path(__file__).resolve().parents[1]
ID = re.compile(r"[A-Za-z0-9][A-Za-z0-9_-]{0,63}")
NUMERIC = {"u8": "B", "s8": "b", "u16": "H", "s16": "h", "u32": "I", "s32": "i", "f32": "f"}


def require(ok, reason):
    if not ok:
        raise ValueError(reason)


def offset(value):
    if type(value) is int:
        require(value >= 0, "negative offset")
        return value
    require(re.fullmatch(r"(?:0x[0-9a-fA-F]+|[0-9]+)(?:\s*\+\s*(?:0x[0-9a-fA-F]+|[0-9]+))*",
                         value), f"invalid offset {value!r}")
    return sum(int(part, 16 if part.startswith("0x") else 10) for part in value.replace(" ", "").split("+"))


def digest(data):
    return hashlib.sha256(data).hexdigest()


def relative_path(value):
    path = Path(value)
    require(not path.anchor and ".." not in path.parts and path.parts, f"unsafe relative path {value!r}")
    return path


def region(data, off, length):
    require(0 <= length and off + length <= len(data), f"field span 0x{off:x}+0x{length:x} exceeds save")
    return data[off:off + length]


def numeric_layout(kind):
    match = re.fullmatch(r"(u8|s8|u16|s16|u32|s32|f32)(?:x([234]))?(?:_(be|le))?", kind)
    require(match, f"unsupported field type {kind!r}")
    key, count, endian = match.groups()
    require(endian or key.endswith("8"), f"missing byte order for {kind}")
    return (">" if endian == "be" else "<") + NUMERIC[key] * int(count or 1), key == "f32"


def format_ascii(rule, value):
    if rule["type"] != "ascii_template" or not isinstance(value, dict):
        return value
    values = dict(value)
    for key, (threshold, limit) in rule.get("truncate", {}).items():
        if len(values[key]) >= threshold:
            values[key] = values[key][:limit]
    return rule["template"].format_map(values)


def binary_field(data, rule, value=None):
    off, kind = offset(rule["offset"]), rule["type"]
    if kind not in {"ascii_fixed", "ascii_char", "ascii_template"}:
        layout, is_float = numeric_layout(kind)
        size = struct.calcsize(layout)
        old = struct.unpack(layout, region(data, off, size))
        if value is not None:
            xs = value if isinstance(value, (tuple, list)) else [value]
            require(all(type(x) is int or (is_float and type(x) is float and math.isfinite(x)) for x in xs),
                    "expected a finite number of the declared type")
            data[off:off + size] = struct.pack(layout, *xs)
        require(not is_float or all(math.isfinite(x) for x in old), "non-finite saved coordinates")
        return old[0] if len(old) == 1 else list(old)
    size = 1 if kind == "ascii_char" else rule["size"]
    old = region(data, off, size)
    if value is not None:
        raw = value.encode("ascii")
        require(b"\0" not in raw and (len(raw) == 1 if size == 1 else len(raw) < size),
                f"{kind} does not fit in {size} bytes")
        data[off:off + size] = raw.ljust(size, b"\0")
    return old.split(b"\0", 1)[0].decode("ascii")


def json_field(data, rule):
    path = rule["path"]
    require(path.startswith("/") and not re.search(r"~(?![01])", path), f"invalid JSON pointer {path}")
    for part in path[1:].split("/")[:-1]:
        key = part.replace("~1", "/").replace("~0", "~")
        data = data[json_key(data, key)]
    key = path.rsplit("/", 1)[1].replace("~1", "/").replace("~0", "~")
    return data, json_key(data, key)


def json_key(data, key):
    if isinstance(data, list):
        require(re.fullmatch(r"0|[1-9][0-9]*", key), f"invalid JSON array index {key}")
        return int(key)
    require(isinstance(data, dict), "JSON pointer traverses a scalar")
    return key


def value_allowed(value, rule, tables):
    if "table" in rule:
        table = tables[rule["table"]]
        require(str(value) in table if isinstance(table, dict) else value in table, f"{value!r} is outside {rule['table']}")
    if "min" in rule:
        require(value >= rule["min"], f"{value!r} is below {rule['min']}")
    if "max" in rule:
        require(value <= rule["max"], f"{value!r} exceeds {rule['max']}")
    if "pattern" in rule:
        require(re.fullmatch(rule["pattern"], value), f"unexpected spelling {value!r}")


def verify_disc_files(schema, directory, iso):
    tables = schema.get("tables", {})
    assets = {}
    for table_name in {rule["require_pair_in"] for rule in schema["save_format"].get("coupled_rules", [])
                       if "require_pair_in" in rule}:
        for row in tables[table_name]:
            for path in row.get("disc_files", []):
                assets.setdefault(path, None)
            for path, expected in row.get("disc_sha256", {}).items():
                require(assets.get(path) in (None, expected), f"conflicting evidence for {path}")
                assets[path] = expected
    if not assets:
        return
    if not iso or schema.get("console") != "gamecube":
        for path, expected in assets.items():
            source = directory / relative_path(path.lstrip("/"))
            require(source.is_file(), f"{path} is absent from {directory}")
            if expected:
                with source.open("rb") as stream:
                    require(hashlib.file_digest(stream, "sha256").hexdigest() == expected,
                            f"{path} differs from checked disc evidence")
        return
    sys.path.insert(0, str(ROOT / "targets/gamecube_ppc/tools"))
    from gcdisc import Disc

    disc = Disc(iso)
    try:
        require(disc.header()["game_id"] == schema["game_id"], "disc game ID does not match schema")
        fst = {name.casefold(): (off, size) for name, off, size in disc.walk()}
        for path, expected in assets.items():
            key = "/" + path.lstrip("/").casefold()
            require(key in fst, f"{path} is absent from the disc FST")
            if expected:
                require(digest(disc.read(*fst[key])) == expected, f"{path} differs from checked disc evidence")
    finally:
        disc.close()


class Grammar:
    def __init__(self, schema, directory):
        self.schema = schema
        self.format = schema["save_format"]
        self.tables = schema.get("tables", {})
        self.fields = self.format.get("fields", {})
        self.checksums = schema.get("checksums", [schema.get("checksum", {"algorithm": "none"})])
        save_layers.validate(self)
        self.directory = directory
        self.game_dir = directory
        self.is_json = self.format["container"] == "json_file"

    @staticmethod
    def unique_keys(pairs):
        value = dict(pairs)
        require(len(value) == len(pairs), "duplicate JSON object key")
        return value

    def parse(self, data):
        if "byte_size" in self.format:
            require(len(data) == self.format["byte_size"], f"unexpected save length {len(data)}")
        if self.is_json:
            def invalid_constant(value):
                raise ValueError(f"non-finite JSON number {value}")
            return json.loads(data.decode("utf-8"), parse_constant=invalid_constant, object_pairs_hook=self.unique_keys)
        for check in self.format.get("magic_checks", []):
            if "ascii" in check:
                raw = check["ascii"].encode("ascii")
                require(region(data, offset(check["offset"]), len(raw)) == raw, f"magic mismatch at {check['offset']}")
            else:
                require(binary_field(data, check) == check["equals"], f"magic mismatch at {check['offset']}")
        for start, end in self.format.get("zero_ranges", []):
            require(not any(region(data, offset(start), offset(end) - offset(start))),
                    f"reserved bytes are nonzero at {start}..{end}")
        return bytearray(data)

    def field(self, data, name, value=None):
        rule = self.fields[name]
        if self.is_json:
            parent, key = json_field(data, rule)
            old = parent[key]
            check = old if value is None else value
            kinds = {"bool": bool, "int": int, "float": float, "str": str, "list": list, "object": dict}
            require(type(check) is kinds[rule["type"]], f"{name} has the wrong JSON type")
            if value is not None:
                parent[key] = value
        else:
            value = format_ascii(rule, value)
            old = binary_field(data, rule, value)
        if self.schema["schema_version"] == 2 and "values" in rule:
            require((old if value is None else value) in rule["values"], f"{name} outside declared values")
        value_allowed(old if value is None else value, rule, self.tables)
        return old

    def validate_base(self, raw):
        data = self.parse(raw)
        for name in self.fields:
            self.field(data, name)
        for name, rule in self.format.get("validators", {}).items():
            value_allowed(self.field(data, name), rule, self.tables)
        if not self.is_json:
            require(self.encode(data) == raw, "stored checksum differs from the no-op seal")
        return data

    def encode(self, data):
        if self.is_json:
            return (json.dumps(data, ensure_ascii=False, allow_nan=False, indent=2) + "\n").encode("utf-8")
        self.parse(data)
        data = bytearray(data)
        mirror(data, self.format.get("mirror_ranges", []), offset)
        for check in self.checksums:
            mirror(data, check.get("mirror_ranges", []), offset)
            seal(data, check, offset, self.directory)
        return bytes(data)

    def normalize(self, data):
        slot = self.format.get("normalize_gci_slot")
        if slot is None:
            return
        filename = self.format["slot_filename_template"].format(slot=slot)
        if self.field(data, "gci_filename") != filename:
            self.field(data, "gci_filename", filename)
        comment = self.field(data, "comment2")
        require(re.match(r"^#[1-9] ", comment), "bad GCI slot comment")
        if comment[1] != str(slot + 1):
            self.field(data, "comment2", f"#{slot + 1}{comment[2:]}")

    def primary_options(self, table, dimensions):
        """Expose each closed-world tuple once, with any declared companion defaults."""
        rule = next((r for r in self.format.get("coupled_rules", []) if r.get("require_pair_in") == table), None)
        require(rule, f"primary table {table} needs a coupled rule")
        for row in self.tables[table]:
            fields = {key: row[key] for key in rule["when_mutated"]}
            updates = dict(row.get("set", {}))
            require(not updates.keys() & fields.keys(), f"conflicting primary fields in {table}")
            if "location_ids" in row and "location_id" not in updates and "location_id" not in dimensions:
                require(row["location_ids"], f"{fields} has no compatible location")
                updates["location_id"] = row["location_ids"][0]
            option = {"label": fields, "set": {**fields, **updates}}
            if "base" in row:
                option["base"] = row["base"]
            yield option

    def expand(self, data, case):
        changes = dict(case.get("set", {}))
        for rule in self.format.get("coupled_rules", []):
            if "require_pair_in" not in rule:
                continue
            names = rule["when_mutated"]
            touched = set(names).intersection(changes)
            if not touched:
                require(not set(rule.get("auto_set", {})).intersection(changes), "coupled companions require their tuple")
                continue
            require(touched == set(names), f"update {names} together")
            rows = [row for row in self.tables[rule["require_pair_in"]]
                    if all(row[n] == changes[n] for n in names)]
            require(len(rows) == 1, "tuple is outside the closed-world save field table")
            row = dict(rows[0])
            if "location_ids" in row:
                locations = row["location_ids"]
                loc = changes.get("location_id", locations[0] if len(locations) == 1 else None)
                require(loc in locations, "location ID is incompatible with the target field")
                row["location_id"] = loc
            for name, value in rule.get("auto_set", {}).items():
                resolved = self.resolve(value, row)
                require(name not in changes or changes[name] == resolved, f"{name} disagrees with its coupled field")
                changes[name] = resolved
        for rule in self.format.get("coupled_rules", []):
            if "when_equals" not in rule:
                continue
            def current(name):
                return changes[name] if name in changes else self.field(data, name)
            if any(current(name) != value for name, value in rule["when_equals"].items()):
                continue
            require("require_bases" not in rule or case["base"] in rule["require_bases"],
                    "conditional rule requires a compatible donor")
            for name in rule.get("require_non_negative", []):
                require(current(name) >= 0, f"{name} must be non-negative")
            for name, triggers in rule.get("require_changed_if_differs", {}).items():
                if any(current(t) != self.field(data, t) for t in triggers):
                    require(current(name) != self.field(data, name), f"{name} must change with {', '.join(triggers)}")
            for name, value in rule.get("auto_set", {}).items():
                resolved = self.resolve(value, {}, current)
                require(name not in changes or changes[name] == resolved, f"{name} disagrees with its coupled field")
                changes[name] = resolved
        return changes

    def resolve(self, value, row, current=None):
        if isinstance(value, dict):
            if value.keys() == {"codepoint_offset"}:
                ch, origin = value["codepoint_offset"]
                return ord(self.resolve(ch, row, current)) - ord(origin)
            return {k: self.resolve(v, row, current) for k, v in value.items()}
        if current is not None and isinstance(value, str) and value.startswith("$field."):
            return current(value[7:])
        if isinstance(value, str) and value.startswith("$pair."):
            return row[value[6:]]
        if isinstance(value, str) and (match := re.fullmatch(r"\$(\w+)\[\$pair\.(\w+)\]", value)):
            table = self.tables[match[1]]
            key = row[match[2]]
            return table[str(key) if isinstance(table, dict) else key]
        return value

    def changed(self, data, case):
        edited = copy.deepcopy(data)
        self.normalize(edited)
        for name, value in self.expand(edited, case).items():
            require(value is not None, f"{name} cannot be set to null")
            self.field(edited, name, value)
        return edited

    def baseline(self, data, raw):
        if self.format.get("normalize_gci_slot") is None:
            return raw
        normalized = copy.deepcopy(data)
        self.normalize(normalized)
        return self.encode(normalized)


def validate_draft(schema, directory):
    """Check unbound discovery fields without passing the live donor gate."""
    grammar = Grammar(schema, directory)
    require(schema.get("draft") is True and not schema.get("base_saves"), "expected an unbound draft")
    require(not grammar.is_json and not schema.get("mutations") and not grammar.checksums,
            "draft must be binary with no active checksums or mutations")
    relative_path(grammar.format["relative_path"])
    for name, rule in grammar.fields.items():
        require(ID.fullmatch(name), "invalid draft field")
        layout, _ = numeric_layout(rule["type"])
        end = offset(rule["offset"]) + struct.calcsize(layout)
        require(end <= grammar.format.get("byte_size", end), "draft field exceeds save")
    return grammar


def read_inputs(path, game_dir, iso, overrides, *, diverse=False, seed=None, max_cases=None):
    raw = path.read_bytes()
    schema = json.loads(raw)
    directory = (game_dir or path.parent / schema.get("game_dir", ".")).resolve()
    grammar = Grammar(schema, path.parent)
    grammar.game_dir = directory
    sources = {key: directory / value for key, value in schema.get("base_saves", {}).items()}
    for item in overrides:
        key, sep, value = item.partition("=")
        require(sep and key and value, "--base-save expects NAME=PATH")
        sources[key] = Path(value).resolve()
    require(sources, "schema or --base-save must name at least one base save")
    ids = {("baseline_" + key).casefold() for key in sources}
    require(len(ids) == len(sources), "donor IDs must be unique ignoring case")
    bases, hashes = {}, {}
    for name, location in sources.items():
        require(ID.fullmatch(name), f"unsafe donor ID {name!r}")
        try:
            saved, hashes[name] = save_layers.load(grammar, name, location)
            bases[name] = (grammar.validate_base(saved), saved)
        except (ValueError, OSError, struct.error) as exc:
            raise ValueError(f"{name}: {exc}") from exc
    verify_disc_files(schema, directory, iso)
    extra = {}
    require(isinstance(schema.get("diverse_plan", {}), dict), "diverse_plan must be an object")
    if diverse or ("diverse_plan" in schema and schema["diverse_plan"].get("enabled", True)):
        from save_sweep_diverse import scene_plan
        schema["mutations"], extra["diverse_plan"] = scene_plan(grammar, bases, seed, max_cases)
    else:
        require(seed is None and max_cases is None, "--seed and --max-cases require diverse generation")
    for case in schema.get("mutations", []):
        name = case["id"]
        require(ID.fullmatch(name) and name.casefold() not in ids, f"unsafe or duplicate case ID {name!r}")
        require(case["base"] in bases, f"{name}: unknown base {case['base']}")
        ids.add(name.casefold())
        try:
            donor, donor_raw = bases[case["base"]]
            edited = grammar.changed(donor, case)
            normalized = grammar.encode(donor) if grammar.is_json else grammar.baseline(donor, donor_raw)
            require(case.get("allow_identical_save") is True or grammar.encode(edited) != normalized,
                    "mutation produces byte-identical save to normalized donor")
        except (ValueError, KeyError, TypeError, struct.error) as exc:
            raise ValueError(f"{name}: {exc}") from exc
    canonical = json.dumps(schema, sort_keys=True, separators=(",", ":")).encode("utf-8")
    return grammar, bases, {"schema_sha256": digest(raw), "schema_semantic_sha256": digest(canonical),
                            "donor_sha256": hashes, **extra}
