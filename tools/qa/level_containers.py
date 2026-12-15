"""level_containers.py: the container unpackers of level_census.py (its Stage A): a file's members, by format magic.

ZIP, RARC, AFS, Yaz0, MIO0/Yay0, AKLZ, zlib, gzip, block-zlib MGF, PRS (by name: it has no magic), and a GameCube
REL module's data sections. An unrecognised or broken container is its own leaf; an empty archive has no leaves.

Nearest existing: tools/region_diff_assets.py - opens a few containers to compare two discs; it does not recurse into
members or return their names.
"""
import io
import struct
import sys
import zipfile
import zlib
from pathlib import Path

KIT = Path(__file__).resolve().parents[2]
CAP = 64 << 20                                   # expansion limit; larger members are reported, not scanned


def reader(sub, name):
    """Import one of the kit's media readers from its console folder."""
    folder = str(KIT / sub)
    if folder not in sys.path:
        sys.path.insert(0, folder)
    return __import__(name)


def lz_n64(data):
    """MIO0 and Yay0: a layout bit stream, a back-reference table and a literal stream."""
    size, links, chunks = struct.unpack_from(">III", data, 4)
    if not 0 < size <= CAP or links >= len(data) or chunks > len(data):
        raise ValueError("bad MIO0/Yay0 header")
    mio, out, bit, mask, at = data[:4] == b"MIO0", bytearray(), 0, 16, 0
    while len(out) < size:
        if not bit % 8:
            at, mask = 16 + bit // 8, data[16 + bit // 8]
        if mask & (128 >> (bit % 8)):
            out.append(data[chunks])
            chunks += 1
        else:
            word = struct.unpack_from(">H", data, links)[0]
            links += 2
            count, back = word >> 12, (word & 0xFFF) + 1
            if mio:
                count += 3
            elif count:
                count += 2
            else:
                count, chunks = data[chunks] + 18, chunks + 1
            for _ in range(count):
                out.append(out[-back])
        bit += 1
    return bytes(out)


def zip_leaves(data, depth):
    """Members one by one: a single unreadable one (names that differ between the two headers) loses only itself."""
    out = []
    with zipfile.ZipFile(io.BytesIO(data)) as z:
        for info in z.infolist():
            if info.is_dir() or info.file_size > CAP:
                continue
            try:
                out += peel(info.filename, z.read(info), depth + 1)
            except (zipfile.BadZipFile, zlib.error, RuntimeError, NotImplementedError):
                out.append((info.filename, b""))
    return out


def mgf_vertices(data):
    """Block-zlib MGF: (vertex buffer leaves, string-table names). Directory entries can alias one MGIc buffer."""
    count, size, _, block, table = struct.unpack_from("<5I", data, 8)
    if not (0 < size <= CAP and block and count == (size + block - 1) // block
            and table == 12 * count and 32 + table <= len(data)):
        raise ValueError("invalid MGF header or expansion limit")
    stream = bytearray()
    end = 32 + table
    for at, length, _ in struct.iter_unpack("<III", data[32:end]):
        if at < end or at + length > len(data):
            raise ValueError("invalid MGF block range")
        end = at + length
        expected = min(block, size - len(stream))
        decoder = zlib.decompressobj()
        chunk = decoder.decompress(data[at:end], expected + 1)
        if len(chunk) != expected or not decoder.eof or decoder.unused_data:
            raise ValueError("invalid MGF block")
        stream.extend(chunk)
    entries, length, start = struct.unpack_from("<III", stream, 12)
    if stream[:4] != b"mgf " or length != entries * 28 or not 64 <= start <= len(stream) - length:
        raise ValueError("invalid MGF directory")
    buffers, remaining = {}, size
    for n, at in struct.iter_unpack("<20xII", memoryview(stream)[start:start + length]):
        if at < start + length or at + n > size:
            raise ValueError("invalid MGF resource")
        if at not in buffers and n >= 100 and stream[at + 4:at + 8] == b"MGIc" and stream[at + 32:at + 36] == b"VERS":
            remaining -= n
            if remaining < 0:
                raise ValueError("overlapping MGF resources")
            buffers[at] = (f"{at:08x}.geomVert", bytes(stream[at:at + n]))
    # The inner header's string table (length at +36, offset at +40): the members' source paths.
    n, at = struct.unpack_from("<II", stream, 36)
    if at + n > len(stream):
        raise ValueError("invalid MGF string table")
    names = [s.decode("latin-1") for s in bytes(stream[at:at + n]).split(b"\0") if s]
    return list(buffers.values()), names


def rel_data(data):
    """The data sections of a GameCube REL module (its code is left out); anything else unchanged."""
    info = reader("targets/gamecube_ppc/tools", "gcdisc").rel_info(data)
    if not info:
        return data
    return b"".join(data[int(s["file_offset"], 16):int(s["file_offset"], 16) + s["size"]] + bytes(16)
                    for s in info["sections"] if not s["exec"] and not s["bss"])


def peel(name, data, depth=0):
    """[(member, bytes)] leaves of a file; an unrecognised or broken container is its own leaf."""
    try:
        if depth < 2 and name.lower().endswith(".prs"):     # Dreamcast and GameCube: no magic, only the name
            plain = reader("targets/dreamcast_sh4/tools", "prs").try_decompress(data, CAP)
            if plain:
                return peel(name, plain, depth + 1)
        if depth < 2 and data[4:8] == b"\x0f\x5a\x73\xc5":
            return mgf_vertices(data)[0] or [(name, data)]
        if depth < 2 and data[:4] == b"PK\x03\x04":
            return zip_leaves(data, depth) or [(name, data)]
        if depth < 2 and data[:4] == b"RARC":
            members = reader("targets/gamecube_ppc/tools", "gcdisc").rarc(data)
            return [leaf for n, b in members for leaf in peel(n, b, depth + 1)]
        if depth < 2 and data[:4] == b"AFS\0":
            table = struct.unpack_from(f"<{2 * struct.unpack_from('<I', data, 4)[0]}I", data, 8)
            return [leaf for i, (at, n) in enumerate(zip(table[::2], table[1::2])) if 0 < n <= CAP
                    for leaf in peel(f"{i:05d}", data[at:at + n], depth + 1)]
        plain = None
        if data[:4] == b"Yaz0":
            plain = reader("targets/gamecube_ppc/tools", "gcdisc").yaz0(data, CAP)
        elif data[:4] in (b"MIO0", b"Yay0"):
            plain = lz_n64(data)
        elif data[:10] == b"AKLZ~?Qd=\xcc":
            plain = reader("tools", "region_diff_assets").decoded(data)
        elif data[:2] in (b"\x78\x01", b"\x78\x9c", b"\x78\xda") or data[:3] == b"\x1f\x8b\x08":
            plain = zlib.decompressobj(47).decompress(data, CAP)
        if plain and depth < 2:
            return peel(name, plain, depth + 1)
    except (ValueError, IndexError, StopIteration, struct.error, zlib.error, zipfile.BadZipFile):
        pass
    return [(name, data)]


def member_names(data, leaves):
    """Every member path a file names, lower case: its leaves', and an MGF's string table."""
    names = {member.lower().replace("\\", "/") for member, _ in leaves}
    if data[4:8] == b"\x0f\x5a\x73\xc5":
        try:
            names.update(n.lower().replace("\\", "/") for n in mgf_vertices(data)[1])
        except (ValueError, IndexError, struct.error, zlib.error):
            pass
    return names
