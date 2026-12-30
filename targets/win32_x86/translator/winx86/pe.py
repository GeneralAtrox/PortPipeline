"""Win32 PE32 (i386) reader: headers, sections, imports, delay-load imports, exports, TLS, relocations and the loaded
image. Written from the public PE/COFF layout. A PE is only parsed here, never run.

A packed or protected executable is refused (packed()): its code on disk is not the code that runs, and nothing here
tries to unpack one. The signs are measured, not guessed from a name: the entry point lies outside the main code
section, or the main code section's bytes are close to random (entropy above ENCRYPTED). An executable section beside
sound main code that is close to random (a protector's leftover) is reported and never read as code.

Nearest existing: targets/xbox_x86/translator/xbx86/xbe.py - the same facts from an XBE; the formats share nothing.
"""
import collections
import math
import struct

EXEC, WRITE, CODE = 0x20000000, 0x80000000, 0x20
ENCRYPTED = 7.2   # bits per byte; x86 code measures 6.3 to 6.7, encrypted or compressed bytes 7.5 to 8.0


class PeError(Exception):
    pass


def _cstr(b, o):
    e = b.find(b"\0", o)
    return b[o:e if e >= 0 else o].decode("latin1")


def entropy(b):
    n = len(b)
    return -sum(c / n * math.log2(c / n) for c in collections.Counter(b).values()) if n else 0.0


def parse(d):
    """The facts of a PE32 file's bytes."""
    if d[:2] != b"MZ" or len(d) < 0x40:
        raise PeError("not a PE: no MZ magic")
    pe = struct.unpack_from("<I", d, 0x3C)[0]
    if d[pe:pe + 4] != b"PE\0\0":
        raise PeError("not a PE: no PE signature")
    machine, nsec, ts, _, _, optsz, chars = struct.unpack_from("<HHIIIHH", d, pe + 4)
    o = pe + 24
    if machine != 0x14C or struct.unpack_from("<H", d, o)[0] != 0x10B:
        raise PeError("not a 32-bit x86 PE (machine %04x)" % machine)
    entry, = struct.unpack_from("<I", d, o + 16)
    base, salign = struct.unpack_from("<II", d, o + 28)
    image_size, hdr_size = struct.unpack_from("<II", d, o + 56)
    ndir = min(16, struct.unpack_from("<I", d, o + 92)[0])
    dirs = [struct.unpack_from("<II", d, o + 96 + 8 * i) for i in range(ndir)] + [(0, 0)] * (16 - ndir)
    x = dict(declared_size=image_size, base=base, entry=base + entry if entry else 0, image_size=image_size, hdr_size=hdr_size, link_ts=ts,
             linker="%d.%d" % (d[o + 2], d[o + 3]), dll=bool(chars & 0x2000), relocs_stripped=bool(chars & 1),
             dirs=dirs, sections=[])
    for i in range(nsec):
        s = o + optsz + 40 * i
        name = d[s:s + 8].split(b"\0")[0].decode("latin1")
        vs, va, rs, ra = struct.unpack_from("<4I", d, s + 8)
        fl, = struct.unpack_from("<I", d, s + 36)
        rs = max(0, min(rs, len(d) - ra)) if ra else 0
        x["sections"].append(dict(name=name, va=base + va, vsize=vs or rs, raw=ra, rawsize=min(rs, vs or rs), flags=fl))
    x["image_size"] = max([image_size] + [s["va"] - base + s["vsize"] for s in x["sections"]])
    if not x["sections"]:
        raise PeError("a PE without sections")
    code = [s for s in x["sections"] if s["flags"] & (EXEC | CODE) and s["rawsize"]]
    for s in code:
        s["entropy"] = round(entropy(d[s["raw"]:s["raw"] + s["rawsize"]]), 2)
    main = max(code, key=lambda s: s["rawsize"], default=None)
    x["main"] = main["name"] if main else None
    x["main_index"] = next((i for i, s in enumerate(x["sections"]) if s is main), None)
    x["notes"] = []
    for s in x["sections"]:
        # Code: executable, and its bytes read as code. A protector's leftover section is named, never decoded.
        s["code"] = s in code and s["entropy"] <= ENCRYPTED
        if s in code and not s["code"]:
            x["notes"].append("executable section %s is close to random (%.2f bits per byte): not read as code"
                              % (s["name"], s["entropy"]))
        if s["code"] and s["flags"] & WRITE:
            x["notes"].append("code section %s is writable: self-modifying code is possible" % s["name"])
    return x


def packed(x):
    """Why x is refused as packed or protected, or None."""
    main = x["sections"][x["main_index"]] if x["main_index"] is not None else None
    if main is None:
        return "no executable section with bytes on disk"
    if main["entropy"] > ENCRYPTED:
        return ("the code section %s is encrypted or compressed on disk (%.2f bits per byte): give an unprotected "
                "executable; nothing here unpacks one" % (main["name"], main["entropy"]))
    s = section_of(x, x["entry"]) if x["entry"] else main
    if s is None or not s["code"]:
        return "the entry point %08x lies outside readable code (section %s): a packer's loader starts it" \
            % (x["entry"], s and s["name"])
    return None


def section_of(x, va):
    return next((s for s in x["sections"] if s["va"] <= va < s["va"] + s["vsize"]), None)


def image(d, x):
    """The loaded image at its preferred base: header, each section's raw bytes at its address, zero elsewhere. Import
    slots keep the file's words (name references); the loader's own addresses never enter the image."""
    img = bytearray(x["image_size"])
    n = min(x["hdr_size"], len(d), len(img))
    img[:n] = d[:n]
    for s in x["sections"]:
        o = s["va"] - x["base"]
        img[o:o + s["rawsize"]] = d[s["raw"]:s["raw"] + s["rawsize"]]
    assert len(img) == x["image_size"], "a section grew the image"
    return img


def _thunks(img, rva_names, rva_slots, base, off=0, name_cells=None):
    """[(slot address, name, ordinal)] of one import table. off: what its name words are relative to, below an RVA."""
    out, k = [], 0
    while rva_names + 4 * k + 4 <= len(img):
        v = struct.unpack_from("<I", img, rva_names + 4 * k)[0]
        if v == 0:
            break
        if v >> 31:
            out.append((base + rva_slots + 4 * k, None, v & 0xFFFF))
        elif 0 <= v - off + 2 < len(img):
            name = _cstr(img, v - off + 2)
            if name_cells is not None:
                # A pointer-sized read can straddle padding and the next hint.
                hint = base + v - off
                name_cells.update(range(hint & ~3, hint + 3 + len(name), 4))
            out.append((base + rva_slots + 4 * k, name, None))
        else:
            raise PeError("import name outside the image at rva %x" % v)
        k += 1
    return out


def imports(img, x, *, name_cells=None):
    """[{slot, dll, name, ordinal, delay}] in address order. The slot is what code calls through."""
    out, base = [], x["base"]
    rva, size = x["dirs"][1]
    while rva:
        names, _, _, dll, slots = struct.unpack_from("<5I", img, rva)
        if not dll:
            break
        for slot, nm, o in _thunks(img, names or slots, slots, base, name_cells=name_cells):
            out.append(dict(slot=slot, dll=_cstr(img, dll).lower(), name=nm, ordinal=o, delay=False))
        rva += 20
    rva = x["dirs"][13][0]
    while rva:
        attr, dll, _, slots, names = struct.unpack_from("<5I", img, rva)
        if not dll:
            break
        off = 0 if attr & 1 else base  # before Visual C++ 7 the delay-load descriptor held addresses, not RVAs
        for slot, nm, o in _thunks(img, names - off, slots - off, base, off, name_cells):
            out.append(dict(slot=slot, dll=_cstr(img, dll - off).lower(), name=nm, ordinal=o, delay=True))
        rva += 32
    out.sort(key=lambda i: i["slot"])
    assert len({i["slot"] for i in out}) == len(out), "two imports share a slot"
    return out


def export_rows(img, x, *, strict=False):
    """Keep ordinals, aliases and RVA identity for a multi-image loader."""
    rva, size = x["dirs"][0]
    if not rva:
        return []
    ordb, nf, nn, af, an, ao = struct.unpack_from("<6I", img, rva + 16)
    names = {}
    for i in range(nn):
        k, = struct.unpack_from("<H", img, ao + 2 * i)
        if strict and k >= nf:
            raise PeError("invalid export name ordinal")
        names.setdefault(k, []).append(_cstr(img, struct.unpack_from("<I", img, an + 4 * i)[0]))
    out = []
    for i in range(nf):
        f, = struct.unpack_from("<I", img, af + 4 * i)
        s = section_of(x, x["base"] + f) if f else None
        if rva <= f < rva + size:
            if strict:
                raise PeError("forwarded export not supported")
        elif s and s["code"]:
            out.append(dict(va=x["base"] + f, rva=f, ordinal=ordb+i, names=names.get(i, [])))
        elif f and strict and (not s or s["flags"] & (EXEC | CODE)):
            raise PeError("unmapped or unreadable export")
        # A mapped data export is legal but never a callable root.
    return out


def exports(img, x):
    """{address: name} of exported addresses inside code."""
    return {r["va"]: r["names"][-1] if r["names"] else "ordinal %d" % r["ordinal"]
            for r in export_rows(img, x)}


def tls(img, x):
    """{start, end, index, zero, callbacks} of the TLS directory, or None."""
    rva, _ = x["dirs"][9]
    if not rva:
        return None
    lo, hi, idx, cb, zero, _ = struct.unpack_from("<6I", img, rva)
    calls, o = [], cb - x["base"]
    while cb and 0 <= o <= len(img) - 4:
        v, = struct.unpack_from("<I", img, o)
        if not v:
            break
        calls.append(v)
        o += 4
    return dict(start=lo, end=hi, index=idx, zero=zero, callbacks=calls)


def relocations(img, x, *, strict=False):
    """Loaded VAs of relocation sites. Legacy inventory can stop at a
    damaged directory. A requested load address requires complete validation."""
    rva, size = x["dirs"][5]
    start, end = rva, rva + size
    out = []
    if strict and (bool(rva) != bool(size) or end > len(img)):
        raise PeError("invalid relocation directory")
    while rva and rva < end:
        if rva + 8 > min(end, len(img)):
            if strict:
                raise PeError("truncated relocation block")
            break
        page, n = struct.unpack_from("<II", img, rva)
        if n < 8 or n & 1 or rva + n > min(end, len(img)) or (strict and page & 0xfff):
            if strict:
                raise PeError("invalid relocation block")
            break
        for w in struct.unpack_from("<%dH" % ((n - 8) // 2), img, rva + 8):
            kind, off = w >> 12, page + (w & 0xfff)
            if not kind:  # ABSOLUTE padding
                continue
            if kind != 3:
                if strict:
                    raise PeError("unsupported PE32 relocation type %d" % kind)
                continue
            if strict:
                s = section_of(x, x["base"] + off)
                if (off < x["hdr_size"] or off+4 > len(img) or not s or
                        x["base"]+off+4 > s["va"]+s["vsize"] or off < end and start < off+4):
                    raise PeError("invalid HIGHLOW site at RVA %x" % off)
            if off+4 <= len(img):
                out.append(x["base"] + off)
        rva += n
    if strict:
        out.sort()
        if any(a+4 > b for a, b in zip(out, out[1:])):
            raise PeError("duplicate or overlapping HIGHLOW sites")
    return out


def _directories(img, x):
    """Validate TLS VAs after relocation and both delay descriptor formats.
    The directories are metadata. Neither callbacks nor imports execute here.
    """
    base = x["base"]

    def span(va, size, *, raw=True, writable=False):
        s = section_of(x, va)
        if (not s or size < 0 or va+size > s["va"]+s["rawsize" if raw else "vsize"]
                or writable and not s["flags"] & WRITE):
            raise PeError("invalid PE directory span at %x" % va)
        return s

    def string(va):
        s = span(va, 1)
        start = va-base
        if img.find(b"\0", start, s["va"]-base+s["rawsize"]) <= start:
            raise PeError("invalid delay import string")

    rva, size = x["dirs"][9]
    if rva or size:
        if not rva or size < 24:
            raise PeError("invalid TLS directory")
        span(base+rva, size)
        lo, hi, idx, cb, zero, _ = struct.unpack_from("<6I", img, rva)
        if lo or hi:
            span(lo, hi-lo)
        if hi-lo+zero > 0xffffffff:
            raise PeError("invalid TLS template size")
        span(idx, 4, raw=False, writable=True)
        while cb:
            span(cb, 4)
            target, = struct.unpack_from("<I", img, cb-base)
            if not target:
                break
            if not span(target, 1)["code"]:
                raise PeError("TLS callback outside code")
            cb += 4

    rva, size = x["dirs"][13]
    if not rva and not size:
        return
    if not rva or size < 32:
        raise PeError("invalid delay directory")
    span(base+rva, size)
    for p in range(rva, rva+size-31, 32):
        row = struct.unpack_from("<8I", img, p)
        if not any(row):
            return
        attr, dll, handle, slots, names, bound, unload, _ = row
        if attr not in (0, 1) or not all((dll, handle, slots, names)):
            raise PeError("invalid delay import descriptor")
        add = base if attr else 0
        string(add+dll)
        span(add+handle, 4, raw=False, writable=True)
        k = 0
        while True:
            span(add+names+k, 4)
            v, = struct.unpack_from("<I", img, add+names+k-base)
            k += 4
            if not v:
                break
            if not v >> 31:
                span(add+v, 3)
                string(add+v+2)
            elif v & 0x7fff0000:
                raise PeError("invalid delay import ordinal")
        span(add+slots, k, raw=False, writable=True)
        for table in (bound, unload):
            if table:
                span(add+table, k)
    raise PeError("unterminated delay import descriptors")


def load(d, load_base=None):
    """Materialize once from the original file. An explicit guest base
    selects strict multi-module checks, including for an unmoved module.
    Only the analysis VAs move. Header bytes and directory RVAs stay original.
    """
    x = parse(d)
    why = packed(x)
    if why:
        raise PeError("refused: " + why)
    preferred = x["base"]
    base = preferred if load_base is None else load_base
    strict = load_base is not None
    if strict:
        if not 0 < base <= 0x100000000 - x["image_size"] or base & 0xffff:
            raise PeError("invalid PE32 load base")
        if x["declared_size"] != x["image_size"] or x["hdr_size"] > min(len(d), x["image_size"]):
            raise PeError("invalid PE32 image bounds")
    img = image(d, x)
    sites = relocations(img, x, strict=strict)
    delta = base - preferred
    if delta:
        if x["relocs_stripped"] or not sites:
            raise PeError("image has no usable HIGHLOW relocations")
        for site in sites:
            off = site - preferred
            word, = struct.unpack_from("<I", img, off)
            struct.pack_into("<I", img, off, (word + delta) & 0xffffffff)
        if x["entry"]:
            x["entry"] += delta
        for s in x["sections"]:
            s["va"] += delta
    x.update(preferred_base=preferred, base=base, relocation_rvas=[a-preferred for a in sites])
    if strict:
        export_rows(img, x, strict=True)
        _directories(img, x)
    return x, img
