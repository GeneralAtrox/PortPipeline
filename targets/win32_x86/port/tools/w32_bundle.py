"""Plan and rebase before discovery. Package verified guest bytes, never host DLLs.
Nearest existing: catalog_inputs.py emits one judge image with local IAT indices.
"""
import hashlib
import json
import struct

import w32_discover  # install the Win32 translator path
from winx86 import pe

LIMIT = 0x20000000
RECORD = struct.Struct("<9I260s65s65s2x")
EXPORT = struct.Struct("<II120s")
LONG_EXPORT = struct.Struct("<II248s")


def digest(b):
    return hashlib.sha256(b).hexdigest()


def plan(paths, stride=0x1000000, dll_bases=()):
    if stride < 65536 or stride % 65536 or stride >= LIMIT:
        raise ValueError("invalid DLL stride")
    if dll_bases and len(dll_bases) != len(paths)-1:
        raise ValueError("supply one base per DLL")
    images, used = [], []
    for p in paths:
        x = pe.parse(p.read_bytes())
        if x["image_size"] >= LIMIT:
            raise ValueError("invalid size")
        images.append(x)
    if len(images) > 32 or len({p.name.lower() for p in paths}) != len(paths):
        raise ValueError("too many or duplicate modules")

    def fixed(i):
        x = images[i]
        return not i or x["relocs_stripped"] or not x["dirs"][5][0]

    for i in sorted(range(len(paths)), key=lambda i: not fixed(i)):
        x = images[i]
        n = x["image_size"]

        def fits(b):
            return (b >= 65536 and not b % 65536 and b+n <= LIMIT and
                    all(b+n <= lo or b >= hi for lo, hi in used))

        b = x["base"]
        if i and dll_bases:
            b = dll_bases[i-1]
            if not fits(b) or (fixed(i) and b != x["base"]):
                raise ValueError("invalid explicit DLL base")
        if not fits(b):
            if fixed(i):
                raise ValueError("fixed image conflict")
            choices = [*range(0x10000000, LIMIT, stride), *range(65536, LIMIT, 65536)]
            b = next((v for v in choices if fits(v)), None)
            if not b:
                raise ValueError("no image slot")
        x["assigned"] = b
        used.append((b, b+n))
    return images


def prepare(paths, root, stride=0x1000000, dll_bases=(), *, jobs=1, cache=None):
    from w32_parallel import discover_all
    entries = [(p, root/f"module{i}", x["assigned"])
               for i, (p, x) in enumerate(zip(paths, plan(paths, stride, dll_bases)))]
    work = discover_all(entries, jobs, cache)
    modules, imports = [], []
    for i, (p, ws) in enumerate(zip(paths, work)):
        info = ws.info
        exports = [dict(name=name, ordinal=e["ordinal"], rva=e["rva"], **({"data": True} if e.get("data") else {}))
                   for e in info["exports"] for name in e["names"] or [""]]
        if len(exports) > 65536 or any(len(e["name"].encode("ascii")) >= 248 for e in exports):
            raise ValueError("invalid export table")
        data = bytearray(ws.buf)
        first = len(imports)
        for row in ws.info["imports"]:
            struct.pack_into("<I", data, row["slot"]-ws.base, 0x80000000 | len(imports))
            imports.append(row)
        ws.buf = bytes(data)
        # Keep the media path distinct from the basename used by PE imports.
        media = paths[0].resolve().parent
        relative = p.resolve().relative_to(media).as_posix() if p.resolve().is_relative_to(media) else p.name
        modules.append(dict(id=i, path=p.name, media=relative, sha256=info["exe_sha256"], mapped=digest(data),
                            preferred=info["preferred_base"], base=ws.base, size=len(data), entry=ws.info["entry"],
                            first=first, count=len(imports)-first, exports=exports,
                            tls=info["tls"], sections=info["sections"], highlow=info["relocation_rvas"]))
    bind_data(work, modules)
    return work, modules, imports


def bind_data(work, modules):
    # The loader reserves the first 16 heap bytes for the system CRT.
    variables = ("_osver", "_winmajor", "_winminor", "_adjust_fdiv")
    addresses = {("msvcrt.dll", name): 0x20000000+4*i for i, name in enumerate(variables)
                 if not any(m["path"].lower() == "msvcrt.dll" for m in modules)}
    for m in modules:
        for e in m["exports"]:
            if e.get("data"):
                for key in (e["name"], e["ordinal"]):
                    if key:
                        addresses[m["path"].lower(), key] = m["base"]+e["rva"]
    for ws, m in zip(work, modules, strict=True):
        data = bytearray(ws.buf)
        for row in ws.info["imports"]:
            addr = addresses.get((row["dll"].lower(), row["name"] or row["ordinal"]))
            if addr:
                if row["delay"]:
                    raise ValueError("delayed data import")
                row["data_va"] = addr
                struct.pack_into("<I", data, row["slot"]-ws.base, addr)
                name = ws.imports[row["slot"]][0]
                ws.imports[row["slot"]] = (name, "data", None)
        ws.buf = bytes(data)
        m["mapped"] = digest(data)


def package(modules, imports, blobs):
    names = {m["path"].lower(): i for i, m in enumerate(modules)}
    if len(imports) >= 1 << 28 or len(set(r["slot"] for r in imports)) != len(imports):
        raise ValueError("invalid IAT")
    for m in modules:
        slots = imports[m["first"]:m["first"]+m["count"]]
        deps = {names[r["dll"].lower()] for r in slots if not r.get("delay") and r["dll"].lower() in names}
        m["dependencies"] = sorted(deps-{0, m["id"]})
    meta = json.dumps(dict(modules=modules, imports=imports), sort_keys=True).encode()
    long_names = any(len(e["name"]) >= 120 for m in modules for e in m["exports"])
    record = LONG_EXPORT if long_names else EXPORT
    size = 16+len(meta)+sum(RECORD.size+len(m["exports"])*record.size for m in modules)
    offset = (size+4095) & ~4095
    directory = bytearray(struct.pack("<4sIII", b"W32B", 2 if long_names else 1, len(modules), offset))
    payload = bytearray()
    for m, blob in zip(modules, blobs, strict=True):
        name = m.get("media", m["path"]).encode("ascii")
        if (len(name) >= 256 or any(c in name for c in b"\\:\0")
                or any(not s or s.endswith((b".", b" ")) for s in name.split(b"/"))
                or name.split(b"/")[-1] != m["path"].encode("ascii")):
            raise ValueError("bad module name")
        directory += RECORD.pack(m["base"], m["preferred"], m["size"], m["entry"],
                                 m["first"], m["count"], offset+len(payload), len(m["exports"]),
                                 sum(1 << i for i in m["dependencies"]), name,
                                 m["sha256"].encode(), m["mapped"].encode())
        for e in m["exports"]:
            directory += record.pack(e["ordinal"], e["rva"], e["name"].encode("ascii"))
        payload += blob
        payload += bytes(-len(payload) % 4096)
    directory += meta + bytes(offset-size)
    return directory+payload, digest(directory)
