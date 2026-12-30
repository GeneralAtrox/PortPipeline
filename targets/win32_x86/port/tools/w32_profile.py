"""Emit immutable identities for an explicitly reviewed PC installation.

--pc-profile points to a private JSON object with game, edition, recipeRevision,
runnerVersion, installKey, guestArgs and files (relative to the main EXE).
Modules are implicit. Optional iso and disc.iso have file and prefix fields.
Optional disc has root, label and files. External inputs are recipe-relative.
Only fixed ASCII paths round-trip through the current narrow guest filesystem.
Nearest existing: w32_bundle.py prepares the private reference, including bytes.
"""
import hashlib
import json
from pathlib import Path, PureWindowsPath
import re
import stat
import struct


def check(manifest):
    if (any(type(manifest.get(k)) is not int or manifest[k] != 0 for k in ("hook_count", "refused"))
            or manifest.get("refusals") != {} or not 1 <= len(manifest["modules"]) <= 32):
        raise ValueError("PC profile requires a complete zero-hook bundle with no refusals")


def relative(name):
    if (not isinstance(name, str) or not 0 < len(name) < 256 or not name.isascii()
            or re.search(r'[\x00-\x1f\x7f<>:"\\|?*]', name) or len(name.split("/")) > 46
            or any(not s or s.endswith((".", " ")) or PureWindowsPath(s).is_reserved()
                   for s in name.split("/"))):
        raise ValueError("unsafe relative PC path")
    return name


def identity(path):
    path = path.absolute()
    if (not path.is_file() or path.stat().st_nlink != 1 or
            any(p.lstat().st_file_attributes & stat.FILE_ATTRIBUTE_REPARSE_POINT for p in [path, *path.parents])):
        raise ValueError("expected a plain, local immutable file")
    with path.open("rb") as f:
        return path.stat().st_size, hashlib.file_digest(f, "sha256").hexdigest()


def identifier(text):
    if not isinstance(text, str) or not text.strip() or not re.fullmatch(r"[a-zA-Z0-9 ._()+&-]{1,120}", text):
        raise ValueError("invalid PC identity")
    return text


def option(text):
    if (not isinstance(text, str) or not re.fullmatch(r"[ -~]{0,1024}", text)
            or ":" in text or text.startswith(("/", "\\", "--"))):
        raise ValueError("invalid guest default")
    return text


def emit(out, exe, recipe, manifest):
    check(manifest)
    data = json.loads(recipe.read_text(encoding="utf-8"))
    fields = [identifier(data[k]) for k in ("game", "edition", "recipeRevision")]
    fields += [option(data[k]) for k in ("installKey", "guestArgs")]
    version = identifier(data["runnerVersion"])
    disc = data.get("disc")
    if disc is not None and (not disc.get("files") or not re.fullmatch(r"[A-Za-z0-9_. -]{1,32}", disc["label"])):
        raise ValueError("invalid disc profile")
    modules = manifest["modules"]
    if modules[0]["media"] != exe.name or manifest["sha256"] != modules[0]["sha256"]:
        raise ValueError("wrong PC anchor")
    inventory, seen = {}, {}
    def add(root, folder, name):
        key = folder + "/" + relative(name)
        for i in range(1, len(key.split("/"))+1):
            part = "/".join(key.split("/")[:i])
            if seen.setdefault(part.lower(), part) != part:
                raise ValueError("aliased inventory path")
        if key in inventory:
            raise ValueError("duplicate inventory path")
        path = root/name
        if path.resolve().relative_to(root.resolve()).as_posix() != name:
            raise ValueError("inventory path spelling differs")
        inventory[key] = identity(path)
        return inventory[key]

    for i, m in enumerate(modules):
        size, sha = add(exe.parent, "media", m["media"])
        if (m["id"] != i or m["sha256"] != sha or not 0 < size <= 0x30000000 or
                m["path"] != m["media"].split("/")[-1] or not 0 < m["size"] <= 0x20000000):
            raise ValueError("module disagrees with bundle")
    for name in data["files"]:
        add(exe.parent, "media", name)
    if disc:
        for name in disc["files"]:
            add(recipe.parent/disc["root"], "disc", name)
    if len(inventory) > 100000:
        raise ValueError("too many immutable files")
    digest = hashlib.sha256(b"pc-files-v1\n")
    keys = sorted(inventory)
    rows = []
    quote = json.dumps
    for name in keys:
        length, sha = inventory[name]
        if length > 1 << 40:
            raise ValueError("oversize immutable file")
        digest.update(struct.pack("<I", len(name)) + name.encode() + struct.pack("<Q", length) + bytes.fromhex(sha))
        rows.append(f'    {{{quote(name)}, {length}ull, "{sha}"}},')

    def iso(spec):
        if spec is None:
            return "{NULL, 0, NULL}"
        prefix = relative(spec["prefix"]) if spec.get("prefix") else ""
        path = recipe.parent/spec["file"]
        length, sha = identity(path)
        if path.suffix.lower() != ".iso" or length % 2048 or not 34816 <= length <= 1 << 40:
            raise ValueError("invalid ISO")
        return f'{{{quote(prefix)}, {length}ull, "{sha}"}}'

    length = (out/"workspace/image.bin").stat().st_size
    if length > 0x30000000 or manifest["version"] not in (1, 2):
        raise ValueError("unsupported bundle")
    lines = ['#include "setup/w32_setup.h"', f'const char pc_version[] = {quote(version)};',
             'static const PcPlan plan[] = {']
    for m in modules:
        index = keys.index("media/"+m["media"])
        lines.append(f'    {{{index}, {m["base"]}u, {m["size"]}u, "{m["mapped"]}"}},')
    lines += ["};", "static const PcFile files[] = {"]
    includes = {}
    for i in range(0, len(rows), 384):
        name = f"pc_files_{i//384}.inc"
        body = ("\n".join(rows[i:i+384])+"\n").encode()
        (out/"src"/name).write_bytes(body)
        includes[name] = hashlib.sha256(body).hexdigest()
        lines.append(f'#include "{name}"')
    label = quote(disc["label"]) if disc else "NULL"
    lines += ["};", "const PcProfile pc_profile = {", "    "+", ".join(map(quote, fields))+", "+label+",",
              f'    {iso(data.get("iso"))}, {iso((disc or {}).get("iso"))},',
              f'    "{digest.hexdigest()}", "{manifest["directory_sha256"]}", "{manifest["image_sha256"]}",',
              f'    {manifest["version"]}, {length}u, {len(modules)}, {len(keys)}, plan, files', "};"]
    source = ("\n".join(lines)+"\n").encode()
    (out/"src/pc_profile.c").write_bytes(source)
    manifest["sources"]["pc_profile.c"] = hashlib.sha256(source).hexdigest()
    manifest["pc_profile"] = includes
