"""XDK signatures with relative external branch displacements removed."""
from collections import defaultdict
from itertools import chain
import hashlib
import re
import struct


def digest(data):
    return hashlib.sha256(data).hexdigest()[:32]


# Exact opcode, destination and base registers stay in the hash. Only the
# reviewed lis/addi or lis/lfd immediate fields can move. A distinct generated
# digest still binds each set of coefficient addresses.
DATA_RELOCS = {"atan2": (0, 12), "floor": (4, 12, 16, 20)}


def mask(code, length, relocations=()):
    """Retain AA, LK and every intra-function branch, including switch edges."""
    buf = bytearray(code)
    for offset, (word,) in enumerate(struct.iter_unpack(">I", code)):
        if word & 0xfc000002 == 0x48000000:
            displacement = ((word & 0x03fffffc) ^ 0x02000000) - 0x02000000
            if not 0 <= offset * 4 + displacement < length:
                struct.pack_into(">I", buf, offset * 4, word & 0xfc000003)
    for offset in relocations:
        struct.pack_into(">H", buf, offset+2, 0)
    return buf


def body_digest(body):
    # Retain all data references, arguments and indirect call expressions.
    # A relocated direct call still dispatches to the translated target.
    text = re.sub(r"fn_[0-9a-f]{8}", "@", body)
    text = re.sub(r"\b(tc_callf?\()0x[0-9a-f]{8}u,", r"\1@,", text)
    return digest(text.encode())


class Catalogue:
    def __init__(self, rows):
        self.index = defaultdict(lambda: defaultdict(dict))
        owners = {}
        for kind, prefix, length, machine, generated in rows:
            # Relocation rules change the lookup bucket, never the owner of a digest pair.
            if owners.setdefault((machine, generated), kind) != kind:
                raise ValueError("ambiguous XDK signature")
            key = bytes.fromhex(prefix)
            fields = DATA_RELOCS.get(kind, ())
            head = key[:2] if 0 in fields else key[:4]
            table = self.index[head][length, key[8:12], fields]
            table.setdefault(machine, {})[generated] = kind

    def lookup(self, image, at):
        # All candidates retain word 2 and at least the opcode/registers of word 0.
        head = bytes(image[at:at+4])
        result = {}
        choices = chain(self.index.get(head, {}).items(), self.index.get(head[:2], {}).items())
        for (length, anchor, fields), table in choices:
            if image[at+8:at+12] != anchor or at + length > len(image):
                continue
            match = table.get(digest(mask(image[at:at+length], length, fields)))
            if match:
                for generated, kind in match.items():
                    if result.setdefault(generated, kind) != kind:
                        return {}  # Conflicting masked matches must keep the translation.
        return result
