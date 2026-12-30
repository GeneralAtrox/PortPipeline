"""Dreamcast data saves. All operations are in memory and keep block padding.

Nearest existing: port/sdk/vmu_flash.c - runtime filesystem, no VMI/DCI interchange.
"""
import struct
from dataclasses import dataclass

from save_sweep_seal import crc16_ccitt

BLOCK = 512
END, FREE = 0xfffa, 0xfffc
DATE = bytes.fromhex("2000010100000006")


def inspect_vms(data):
    if len(data) < 128:
        raise ValueError("short VMS header")
    icons, _, eye, stored, size = struct.unpack_from("<4HI", data, 64)
    if eye > 3 or icons > 3:
        raise ValueError("invalid VMS icon or eyecatch")
    header = 128 + icons * BLOCK + (0, 8064, 4544, 2048)[eye]
    end = header + size
    # Some manual saves use the entire available tail despite a bogus size.
    if header > len(data) or (stored and end > len(data)):
        raise ValueError("short VMS file")
    actual = crc16_ccitt(data[:70] + bytes(2) + data[72:end])
    mode = "standard" if size else "header"
    if not stored and (actual or end > len(data)):
        mode = "zero"
    start = header if size else min(len(data), (header + 511) & ~511)
    return dict(mode=mode, crc=stored, computed=actual, crc_end=end,
                verified=None if mode == "zero" else stored == actual,
                declared_size=size, truncated=end > len(data), payload_offset=start,
                payload_size=(min(end, len(data)) if size else len(data)) - start)


def seal_vms(data, *, zero=None):
    info = inspect_vms(data)
    if zero is None:
        zero = info["mode"] == "zero"
    if not zero and info["truncated"]:
        raise ValueError("cannot seal truncated payload")
    return data[:70] + struct.pack("<H", 0 if zero else info["computed"]) + data[72:]


def _swap(data):
    return b"".join(data[i:i + 4][::-1] for i in range(0, len(data), 4))


@dataclass(frozen=True)
class VMUFile:
    entry: bytes
    data: bytes

    def __post_init__(self):
        if (len(self.entry) != 32 or self.entry[0] != 0x33 or not self.name or
                len(self.data) != struct.unpack_from("<H", self.entry, 24)[0] * BLOCK):
            raise ValueError("invalid VMU data entry or block count")
        if inspect_vms(self.data)["verified"] is False:
            raise ValueError("bad VMS CRC")

    @property
    def name(self):
        return self.entry[4:16].rstrip(b" \0")

    @classmethod
    def from_dci(cls, data):
        if len(data) < 32 or (len(data) - 32) % BLOCK:
            raise ValueError("invalid DCI size")
        return cls(data[:32], _swap(data[32:]))

    def dci(self):
        return self.entry + _swap(self.data)

    @classmethod
    def from_vms(cls, data, name=None, vmi=None):
        protection = 0
        if vmi is not None:
            if len(vmi) != 108 or struct.unpack_from("<I", vmi, 104)[0] != len(data):
                raise ValueError("invalid VMI length or VMS size")
            name = vmi[88:100]
            protection = 255 if vmi[100] & 1 else 0
        if isinstance(name, str):
            name = name.encode("ascii")
        if not name or len(name) > 12:
            raise ValueError("expected VMU filename of 1..12 bytes")
        blocks = (len(data) + 511) // BLOCK
        entry = struct.pack("<BBH12s8sH6x", 0x33, protection, 199, name, DATE, blocks)
        return cls(entry, data.ljust(blocks * BLOCK, b"\0"))

    def vmi(self, resource="SAVEDATA", template=None):
        """Retain original sidecar descriptions when one was supplied."""
        if template is None:
            stem = resource.encode("ascii")
            if not 1 <= len(stem) <= 8:
                raise ValueError("invalid VMI resource name")
            meta = bytearray(108)
            meta[:4] = bytes(x & y for x, y in zip(stem.ljust(4, b"\0"), b"SEGA"))
            meta[4:36] = self.data[16:48]
            meta[68:80] = struct.pack("<H6BHH", 2000, 1, 1, 0, 0, 0, 6, 0, 1)
            meta[80:80 + len(stem)] = stem
        elif len(template) == 108:
            meta = bytearray(template)
        else:
            raise ValueError("invalid VMI template")
        meta[88:100] = self.entry[4:16]
        meta[100] = (meta[100] & 0xfe) | bool(self.entry[1])
        struct.pack_into("<I", meta, 104, len(self.data))
        return bytes(meta)


def _directory():
    for block in range(253, 240, -1):
        yield from range(block * BLOCK, (block + 1) * BLOCK, 32)


def pack_vmu(files):
    card = bytearray(BLOCK * 256)
    root = 255 * BLOCK
    card[root:root + 16] = b"\x55" * 16
    card[root + 48:root + 56] = DATE
    struct.pack_into("<12H", card, root + 64, 255, 0, 255, 254, 1, 253, 13, 0, 200, 31, 0, 128)
    fat = [FREE] * 241 + [END] + list(range(241, 253)) + [END, END]
    free = set(range(200))
    names = set()
    for pos, item in zip(_directory(), files):
        count = len(item.data) // BLOCK
        if count > len(free) or item.name in names:
            raise ValueError("VMU full or duplicate name")
        names.add(item.name)
        preferred = struct.unpack_from("<H", item.entry, 2)[0]
        first = preferred if preferred in free else max(free)
        free.remove(first)
        chain = [first] + sorted(free, reverse=True)[:count - 1]
        free.difference_update(chain)
        card[pos:pos + 32] = item.entry
        struct.pack_into("<H", card, pos + 2, first)
        for index, (b, nxt) in enumerate(zip(chain, chain[1:] + [END])):
            fat[b] = nxt
            card[b * BLOCK:(b + 1) * BLOCK] = item.data[index * BLOCK:(index + 1) * BLOCK]
    struct.pack_into("<256H", card, 254 * BLOCK, *fat)
    return bytes(card)


def unpack_vmu(card):
    if (len(card) != 256 * BLOCK or card[-512:-496] != b"\x55" * 16 or
            struct.unpack_from("<4H", card, len(card) - 512 + 70) != (254, 1, 253, 13)):
        raise ValueError("invalid VMU root")
    fat = struct.unpack_from("<256H", card, 254 * BLOCK)
    files, used = [], set()
    for pos in _directory():
        entry = card[pos:pos + 32]
        if not entry[0]:
            continue
        b = struct.unpack_from("<H", entry, 2)[0]
        data = bytearray()
        for _ in range(struct.unpack_from("<H", entry, 24)[0]):
            if b >= 200 or b in used:
                raise ValueError("invalid VMU FAT chain")
            used.add(b)
            data.extend(card[b * BLOCK:(b + 1) * BLOCK])
            b = fat[b]
        if b != END:
            raise ValueError("unterminated VMU chain")
        files.append(VMUFile(entry, bytes(data)))
    return files


def replace_vmu(card, slot, data):
    """Preserve the VMU's FAT, directory, system blocks, other saves and free space."""
    item = unpack_vmu(card)[slot]
    if len(data) != len(item.data):
        raise ValueError("replacement must retain VMU file length")
    VMUFile(item.entry, data)
    result = bytearray(card)
    block = struct.unpack_from("<H", item.entry, 2)[0]
    for i in range(0, len(data), BLOCK):
        result[block * BLOCK:(block + 1) * BLOCK] = data[i:i + BLOCK]
        block = struct.unpack_from("<H", card, 254 * BLOCK + 2 * block)[0]
    return bytes(result)
