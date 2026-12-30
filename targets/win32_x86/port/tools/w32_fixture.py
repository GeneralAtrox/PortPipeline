"""Minimal synthetic image shared by the import verifier and native test fixtures."""
import hashlib
import struct
from types import SimpleNamespace


def image(root, extra=()):
    data = bytearray(0x7000)
    base = 0x100000
    data[:2] = b"MZ"
    struct.pack_into("<I", data, 60, 128)
    struct.pack_into("<IHH12xH", data, 128, 0x4550, 0x14c, 4, 224)
    struct.pack_into("<H14xI8xI24xII", data, 152, 267, 4096, base, len(data), 1024)
    for i, (va, size, flags) in enumerate([(4096, 512, 0x60000020), (8192, 0, 0xc0000080),
                                          (20480, 512, 0xc0000040), (24576, 512, 0x60000020)]):
        struct.pack_into("<8xII20xI", data, 376 + i*40, size, va, flags)
    data[4096] = 195
    data[24576:24582] = bytes.fromhex("b8 07 00 00 00 c3")
    imports = []
    for i, (dll, name) in enumerate([("KERNEL32.dll", "GetCurrentProcessId"), *extra]):
        struct.pack_into("<I", data, 20480+4*i, 0x80000000 | i)
        imports.append(dict(slot=base+20480+4*i, dll=dll, name=name))
    (root/"image.bin").write_bytes(data)
    return SimpleNamespace(info=dict(entry=base+4096, imports=imports, exe_sha256=hashlib.sha256(data).hexdigest()),
                           base=base, buf=data)
