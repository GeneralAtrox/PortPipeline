"""Construct the PE resource directory and sparse archive used by the first-boot guest.
Nearest existing: test_w32_port.py builds the basic image without RT_VERSION or RT_DIALOG.
"""
import struct


def version_block(name, payload=b"", children=()):
    text = isinstance(payload, str)
    if text:
        payload = (payload+"\0").encode("utf-16le")
    data = bytearray(6)+(name+"\0").encode("utf-16le")
    for part in (payload, *children):
        data += bytes(-len(data) % 4)+part
    struct.pack_into("<3H", data, 0, len(data), len(payload)//(2 if text else 1), text or bool(children) and not payload)
    return data


def startup_resources(data):
    fields = [version_block(key, s) for key, s in [
        ("FileVersion", "7.2.3.4"), ("ProductVersion", "8.1"), ("FileDescription", "Test PE"),
        ("ProductName", "Caf\u00e9")]]
    table = version_block("040C04E4", children=fields)
    lang = version_block("Translation", struct.pack("<HH", 0x40c, 1252))
    fixed = struct.pack("<6I28x", 0xfeef04bd, 0x10000, 0x70002, 0x30004, 0x80001, 0)
    info = version_block("VS_VERSION_INFO", fixed, [version_block("StringFileInfo", children=[table]),
                                                   version_block("VarFileInfo", children=[lang])])
    dialog = bytearray(struct.pack("<IIH12x", 0, 0, 1))+"Startup\0".encode("utf-16le")
    dialog += bytes(-len(dialog) % 4)+struct.pack("<16xHHH", 10, 0xffff, 0x82)
    dialog += "Continue?\0\0".encode("utf-16le")
    struct.pack_into("<I", data, 152+92, 16)
    struct.pack_into("<II", data, 152+112, 0x4000, 4096)
    struct.pack_into("<H", data, 0x400e, 2)
    for i, (kind, payload) in enumerate([(5, dialog), (16, info)]):
        node, rva = 32+64*i, 0x4100+512*i
        struct.pack_into("<II", data, 0x4010+8*i, kind, 0x80000000+node)
        struct.pack_into("<HII", data, 0x400e+node, 1, 1, 0x80000000+node+24)
        struct.pack_into("<HII", data, 0x4026+node, 1, 1033, node+48)
        struct.pack_into("<II", data, 0x4030+node, rva, len(payload))
        data[rva:rva+len(payload)] = payload
    for offset, text in [(0x2600, "sample.exe"), (0x2640, r"\VarFileInfo\Translation"),
                         (0x2680, r"\StringFileInfo\040c04e4\FileVersion"),
                         (0x26c0, "Missing codec"), (0x26e0, "Intro"), (0x2700, "offline.invalid")]:
        data[offset:offset+len(text)] = text.encode("ascii")


def sparse_archive(path):
    import ctypes
    import msvcrt
    with path.open("wb") as f:
        # Mark sparse before the first seek. Never materialize the holes.
        done = ctypes.c_ulong()
        handle = ctypes.c_void_p(msvcrt.get_osfhandle(f.fileno()))
        assert ctypes.windll.kernel32.DeviceIoControl(handle, 0x900c4, None, 0, None, 0, ctypes.byref(done), None)
        for i in range(161):
            f.seek(0xffb00000+(i << 16))
            f.write(struct.pack("<I", 0x12340000+i))
    assert path.stat().st_size == 0x100500004
