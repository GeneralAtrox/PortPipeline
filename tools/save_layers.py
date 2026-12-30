"""Schema v2 file selection and packing. VMS, GCI and UDATA offsets include file headers.
SBUP/MPK/package offsets are local to the selected member. All spans are half-open.

Nearest existing: tools/save_containers.py - codecs without schema-driven member selection.
"""
from contextlib import contextmanager
import hashlib
import re
import sys
import tempfile
from pathlib import Path

import save_containers as c

KINDS = {"raw": "raw", "binary_file": "raw", "dc_vmu": "vmu", "vmu": "vmu", "vms": "vms",
         "dc_vms": "vms", "gc_gci": "gci", "gci": "gci", "xbox_udata": "udata", "udata": "udata",
         "saturn_sbup": "sbup", "sbup": "sbup", "n64_mpk": "mpk", "mpk": "mpk",
         "xbox360_xcontent": "xcontent", "_xcontent": "xcontent", "xcontent": "xcontent",
         "xbox360_con": "con", "con": "con", "stfs": "con"}


def validate(grammar):
    from save_sweep_schema import offset, relative_path, require
    schema = grammar.schema
    grammar.layers = {}
    if schema["schema_version"] == 1:
        return
    require(schema["schema_version"] == 2, "unsupported schema version")
    container = schema.get("container")
    require(isinstance(container, dict) and container.get("kind") in KINDS, "invalid container kind")
    require(isinstance(schema.get("bootstrap", {}), dict), "bootstrap must be an object")
    bootstrap = schema.get("bootstrap", {})
    for key in ("method", "route"):
        if key in bootstrap:
            require(isinstance(bootstrap[key], str), f"invalid bootstrap {key}")
    if "trace_sha256" in bootstrap:
        require(re.fullmatch("[0-9a-fA-F]{64}", bootstrap["trace_sha256"]), "invalid trace SHA256")
    for key in ("serializer_fn", "deserializer_fn", "checksum_fn"):
        if key in bootstrap:
            offset(bootstrap[key])
    for key in ("payload_offset", "slot", "channel"):
        if key in container:
            offset(container[key])
    if KINDS[container["kind"]] in {"xcontent", "con"}:
        relative_path(container["member"])
    require(isinstance(container.get("companions", []), list), "expected a companions array")
    for item in container.get("companions", []):
        relative_path(item["source"])
        relative_path(item["relative_path"])
    require(isinstance(grammar.checksums, list), "checksums must be an array")
    checks = []
    for original in grammar.checksums:
        check = dict(original)
        layer = check.get("layer", "payload")
        require(layer in ("payload", "container"), "unknown checksum layer")
        require(isinstance(check.get("algorithm"), str), "missing checksum algorithm")
        if m := re.fullmatch(r"(crc32|sum8|sum16|sum32)_(le|be)", check["algorithm"]):
            check["algorithm"], check["byte_order"] = m.groups()
        if check["algorithm"] == "xbox_xcalcsig" and KINDS[container["kind"]] == "udata":
            check.setdefault("key", bytes(16).hex())
            require(check["key"] == bytes(16).hex() and "title_id" not in check, "expected virtual Xbox layout")
        if check.get("complement") == "dual_inv":
            check["complement"] = "none"
            require(check["algorithm"] in {"sum8", "sum16", "sum32"}, "dual_inv requires additive checksum")
            check.setdefault("dual_inv_offset", offset(check["target"]) + int(check["algorithm"][3:]) // 8)
        if check["algorithm"] != "none":
            offset(check["target"])
        checks.append(check)
    grammar.checksums = sorted(checks, key=lambda r: r.get("layer") == "container")
    grammar.format = dict(grammar.format)
    grammar.format["mirror_ranges"] = [*schema.get("mirror_ranges", []), *grammar.format.get("mirror_ranges", [])]
    for row in grammar.format["mirror_ranges"]:
        start, end, target = map(offset, row)
        require(start < end, "empty mirror range")
    if "relative_path" in grammar.format:
        relative_path(grammar.format["relative_path"])
    if KINDS[container["kind"]] == "xcontent":
        grammar.format.setdefault("relative_path", "save")
        grammar.format.setdefault("mount_root", grammar.format["relative_path"])
        schema["save_format"].update(relative_path=grammar.format["relative_path"],
                                     mount_root=grammar.format["mount_root"])


@contextmanager
def package(path):
    sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "targets/xbox360_ppc/tools"))
    try:
        from stfs import Package, PackageError
    finally:
        sys.path.pop(0)
    try:
        pkg = Package(path)
        with pkg.fh:
            yield pkg
    except PackageError as exc:
        raise ValueError(f"STFS: {exc}") from exc


def stage_package(save, root):
    """The Xbox 360 port mounts the extracted XCONTENT directory, not the interchange file."""
    with tempfile.TemporaryDirectory(dir=save.parent) as work:
        source = save.rename(Path(work) / save.name)
        with package(source) as pkg:
            return pkg.stage(pkg.title_id, root)


def member_index(names, want):
    if want is None and len(names) == 1:
        return 0
    if names.count(want) != 1:
        raise ValueError("select one existing save by filename")
    return names.index(want)


class Layer:
    def __init__(self, grammar, source):
        from save_sweep_schema import digest, offset, require
        self.grammar = grammar
        self.source = source
        self.spec = spec = grammar.schema["container"]
        self.kind = kind = KINDS[spec["kind"]]
        self.cart = spec.get("cart", False)
        self.channel = offset(spec.get("channel", 0))
        self.slot = offset(spec.get("slot", 0))
        self.member = spec.get("member")
        if kind == "xcontent":
            self.record, self.files = c.unpack_xcontent(source)
            self.raw = self.files[self.member]
            h = hashlib.sha256(self.record)
            for name, data in sorted(self.files.items()):
                h.update(name.encode() + b"\0" + hashlib.sha256(data).digest())
            self.hash = h.hexdigest()
            return
        self.card = False
        self.original = self.raw = source.read_bytes()
        self.hash = digest(self.original)
        if kind in ("vmu", "vms"):
            self.files = []
            if source.suffix.lower() == ".dci":
                self.files = [c.VMUFile.from_dci(self.raw)]
            elif self.raw[-512:-496] == b"\x55" * 16 and len(self.raw) == 131072:
                self.card = True
                self.files = c.unpack_vmu(self.raw)
            if self.files:
                self.slot = member_index([f.name.decode("latin1") for f in self.files], spec.get("vms_filename"))
                self.raw = self.files[self.slot].data
            info = c.inspect_vms(self.raw)
            require(info["verified"] is not False and not info["truncated"], "invalid VMS")
            if "payload_offset" in spec:
                require(offset(spec["payload_offset"]) == info["payload_offset"], "VMS payload offset differs")
            self.zero = info["mode"] == "zero"
            if spec.get("vms_crc_mode") == "standard_header_savesize":
                require(not self.zero, "expected a signed VMS")
        elif kind == "gci":
            c.unpack_gci(self.raw)
        elif kind == "sbup":
            self.files = ([c.unpack_bup(self.raw)] if self.raw.startswith(b"Vmem")
                          else c.unpack_sbup(self.raw, cart=self.cart))
            names = [e[:12].rstrip(b"\0").decode("latin1") for e, _ in self.files]
            self.slot = member_index(names, spec.get("filename"))
            self.raw = self.files[self.slot][1]
        elif kind == "mpk":
            self.entry, self.raw = c.unpack_mpk(self.raw, self.channel)[self.slot]
        elif kind == "udata":
            self.layout = spec.get("layout", "raw")
            require(c.xbox_verify(self.raw, self.layout) is not False, "expected a virtual Xbox save")
        elif kind == "con":
            with package(source) as pkg:
                pkg.verify_tree()
                entry = pkg.find(self.member)
                self.member = entry["path"]
                self.raw = pkg.read(entry)

    def outer(self, data):
        if self.kind in {"vmu", "vms"}:
            return c.seal_vms(data, zero=self.zero)
        if self.kind == "udata":
            return c.xbox_resign(data, self.layout)
        return data

    def write(self, dest, data):
        from save_sweep_schema import digest, require
        data = self.outer(data)
        output = data
        if self.kind == "vmu":
            files = list(self.files)
            if files:
                files[self.slot] = c.VMUFile(files[self.slot].entry, data)
            else:
                files.append(c.VMUFile.from_vms(data, self.spec["vms_filename"]))
            if self.card:
                output = c.replace_vmu(self.original, self.slot, data)
            else:
                output = c.pack_vmu(files)
            require(c.unpack_vmu(output)[self.slot].data.startswith(data), "VMU packing failed")
        elif self.kind == "gci":
            output = c.pack_gci(*c.unpack_gci(data))
        elif self.kind == "sbup":
            files = list(self.files)
            files[self.slot] = files[self.slot][0], data
            output = c.pack_sbup(files, cart=self.cart)
            require(c.unpack_sbup(output, cart=self.cart) == files, "SBUP packing failed")
        elif self.kind == "mpk":
            output = c.replace_note(self.original, self.slot, data, channel=self.channel)
            require(c.unpack_mpk(output, self.channel)[self.slot][1] == data, "MPK packing failed")
        elif self.kind == "xcontent":
            files = {**self.files, self.member: data}
            folder = c.pack_xcontent(dest, self.record, files)
            require(c.unpack_xcontent(folder) == (self.record, files), "XCONTENT packing failed")
            return folder
        elif self.kind == "con":
            require(digest(self.source.read_bytes()) == self.hash, "CON baseline changed")
            with package(self.source) as pkg:
                output = pkg.repack({self.member: data})
        dest.parent.mkdir(parents=True, exist_ok=True)
        with dest.open("xb") as stream:
            stream.write(output)
        if self.kind == "con":
            require(Layer(self.grammar, dest).raw == data, "CON packing failed")
        return dest


def load(grammar, name, source):
    from save_sweep_schema import digest
    if grammar.schema["schema_version"] == 1:
        raw = source.read_bytes()
        return raw, digest(raw)
    layer = grammar.layers[name] = Layer(grammar, source)
    return layer.raw, layer.hash


def write(grammar, name, dest, data):
    from save_sweep_schema import relative_path
    layer = grammar.layers[name]
    output = layer.write(dest, data)
    for item in layer.spec.get("companions", []):
        path = dest.parent / relative_path(item["relative_path"])
        path.parent.mkdir(parents=True, exist_ok=True)
        with path.open("xb") as stream:
            stream.write((grammar.game_dir / relative_path(item["source"])).read_bytes())
    return output
