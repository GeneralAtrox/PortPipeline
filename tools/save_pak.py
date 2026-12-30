"""Single-bank N64 notes, in a standalone pak or one of the four runtime banks.

Nearest existing: targets/n64_mips/port/runtime/n64_save.c - formats blank paks only.
"""
import struct

PAGE = 256
BANK = 128 * PAGE
IDS = (32, 96, 128, 192)


def _checks(data):
    total = sum(n for n, in struct.iter_unpack(">H", data[:28]))
    return struct.pack(">HH", total & 65535, (14 * 65535 - total) & 65535)


def _write_inode(bank, inode):
    inode[1] = sum(inode[10:]) & 255
    bank[256:768] = inode * 2


def format_mpk(banks=4):
    if banks not in (1, 4):
        raise ValueError("expected one or four paks")
    result = bytearray()
    for index in range(banks):
        bank = bytearray(BANK)
        ident = struct.pack(">8xI12xHBB", 0x4e363400 + index, 1, 1, 0)
        for pos in IDS:
            bank[pos:pos + 32] = ident + _checks(ident)
        _write_inode(bank, bytearray(10) + b"\0\3" * 123)
        result.extend(bank)
    return bytes(result)


def _read(image, channel):
    if len(image) not in (BANK, 4 * BANK) or not 0 <= channel < len(image) // BANK:
        raise ValueError("invalid Controller Pak size or channel")
    bank = bytearray(image[channel * BANK:(channel + 1) * BANK])
    ident = bank[32:64]
    if (ident[26] != 1 or ident[28:] != _checks(ident)
            or any(bank[p:p + 32] != ident for p in IDS)):
        raise ValueError("bad Controller Pak ID")
    inode = bank[256:512]
    if inode != bank[512:768] or inode[1] != sum(inode[10:]) & 255:
        raise ValueError("bad mirrored inode checksum")
    links = struct.unpack(">128H", inode)
    notes, used = {}, set()
    # libultra maintains the occupied flag, not a separate directory CRC.
    for slot in range(16):
        pos = 768 + 32 * slot
        entry = bytes(bank[pos:pos + 32])
        if not any(entry[:6]):
            continue
        if not any(entry[:4]) or not any(entry[4:6]) or not entry[8] & 2:
            raise ValueError("invalid or incomplete note")
        page = int.from_bytes(entry[6:8], "big")
        pages = []
        while page != 1:
            if page in used or not 5 <= page < 128:
                raise ValueError("invalid or overlapping page chain")
            used.add(page)
            pages.append(page)
            page = links[page]
        if not pages:
            raise ValueError("empty note chain")
        notes[slot] = (entry, pages)
    if any(links[i] != 3 for i in range(5, 128) if i not in used):
        raise ValueError("orphan Controller Pak pages")
    return bank, inode, notes


def unpack_mpk(image, channel=0):
    bank, _, notes = _read(image, channel)
    return {slot: (entry, b"".join(bank[p * PAGE:(p + 1) * PAGE] for p in pages))
            for slot, (entry, pages) in notes.items()}


def inject_note(image, entry, data, *, slot=None, channel=0):
    """Supply a raw directory entry with encoded name/extension. An explicit slot replaces it."""
    bank, inode, notes = _read(image, channel)
    if slot is None:
        slot = next((i for i in range(16) if i not in notes), -1)
    if not 0 <= slot < 16 or len(entry) != 32 or not data or len(data) % PAGE:
        raise ValueError("expected free slot, 32-byte note and whole pages")
    for p in notes.get(slot, (None, []))[1]:
        struct.pack_into(">H", inode, p * 2, 3)
    pages = [i for i, v in enumerate(struct.unpack(">128H", inode)) if i >= 5 and v == 3]
    if len(pages) * PAGE < len(data):
        raise ValueError("Controller Pak full")
    pages = pages[:len(data) // PAGE]
    for i, p in enumerate(pages):
        struct.pack_into(">H", inode, p * 2, pages[i + 1] if i + 1 < len(pages) else 1)
        bank[p * PAGE:(p + 1) * PAGE] = data[i * PAGE:(i + 1) * PAGE]
    pos = 768 + slot * 32
    bank[pos:pos + 32] = entry
    struct.pack_into(">H", bank, pos + 6, pages[0])
    bank[pos + 8] |= 2
    _write_inode(bank, inode)
    _read(bank, 0)
    return image[:channel * BANK] + bytes(bank) + image[(channel + 1) * BANK:]


def replace_note(image, slot, data, channel=0):
    """Update a note on its existing page chain without moving any other bytes."""
    bank, _, notes = _read(image, channel)
    pages = notes[slot][1]
    if len(data) != len(pages) * PAGE:
        raise ValueError("replacement must retain Controller Pak note length")
    for i, page in enumerate(pages):
        bank[page * PAGE:(page + 1) * PAGE] = data[i * PAGE:(i + 1) * PAGE]
    return image[:channel * BANK] + bytes(bank) + image[(channel + 1) * BANK:]
