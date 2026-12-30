"""Read-only D3D9 token census for local test media. Keep private bytes in pytest scratch."""
from collections import Counter
import mmap
from pathlib import Path
import re
import struct


WORD = struct.Struct("<I")
VERSION = re.compile(rb"[\x00-\x04][\x01-\x03][\xfe\xff]\xff")
FX = b"\x01\x09\xff\xfe"
SM1 = {op: n for n, ops in (
    (0, [0, 0xfffd]),
    (1, [64, 65, 66, 87]),
    (2, [1, 6, 7, 14, 15, 16, 19, 31, *range(67, 75), 77, 78, 79, 82, 83, 84, 85, 86]),
    (3, [2, 3, 5, *range(8, 14), 17, *range(20, 25), 76, 89]),
    (4, [4, 18, 80, 88, 90]),
    (5, [81]),
) for op in ops}


def shader_end(data, start):
    """Walk instruction boundaries. Skip comments and DEF literals even when they resemble END."""
    version, = WORD.unpack_from(data, start)
    profile = version & 0xffff
    vertex = version >> 16 == 0xfffe
    if version >> 16 not in (0xfffe, 0xffff) or profile not in (0x101, 0x102, 0x103, 0x104, 512, 768):
        return
    if vertex and 0x101 < profile < 512:
        return
    pos, limit = start+4, min(len(data), start+65536)
    output = False
    while pos+4 <= limit:
        token, = WORD.unpack_from(data, pos)
        pos += 4
        op = token & 65535
        if token == 65535:
            return pos if output else None
        if token >> 31:
            return
        if op == 65534:
            pos += (token >> 16)*4
            continue
        if profile < 512:
            if token & 0x3fff0000 or op not in SM1:
                return
            n = 2 if profile == 260 and op in (64, 66) else SM1[op]
        else:
            n = (token >> 24) & 15
            if op > 96:
                return
        if pos+4*n > limit:
            return
        if n:
            dst, = WORD.unpack_from(data, pos)
            if not dst >> 31:
                return
            kind = (dst >> 28 & 7) | (dst >> 8 & 24)
            if op not in (31, 47, 48, 81) and dst & 0xf0000:
                if vertex:
                    output |= kind == 6 if profile == 768 else kind == 4 and not dst & 2047
                else:
                    output |= kind in (8, 9) if profile >= 512 else kind == 0 and not dst & 2047
            if op not in (47, 48, 81) and any(data[pos+4*i+3] < 128 for i in range(1, n)):
                return
        pos += n*4


def streams(data):
    for match in VERSION.finditer(data):
        start = match.start()
        end = shader_end(data, start)
        if end:
            yield start, data[start:end]


def sdv(data):
    """The directory describes source and compiled FX separately. Neither needs DWORD alignment."""
    if len(data) < 372:
        raise ValueError("truncated SDV header")
    size, text_size, offset, text = struct.unpack_from("<II4xI4xI", data, 344)
    if (data[:4] != b"test" or not text_size or text < 372 or text+text_size != offset
            or offset+size != len(data) or data[offset-1] or data[offset:offset+4] != FX):
        raise ValueError("invalid SDV directory")
    return data[text:offset-1], data[offset:]


def scan(root):
    """Byte-granular scan, including non-aligned map and PE payloads."""
    paths = sorted(root.rglob("*")) if root.is_dir() else [root]
    for path in paths:
        if not path.is_file() or not path.stat().st_size:
            continue
        with path.open("rb") as f, mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ) as data:
            for offset, code in streams(data):
                yield path, offset, code


def bw2_inventory(root, target):
    """Read only the base installation. Include every occurrence, even duplicate programs."""
    counts = Counter()
    effects = sorted((root/"Data/effects").glob("*.sdv"))
    assert len(effects) == 59
    with target.open("wb") as out:
        def add(code, fx=False):
            out.write(struct.pack("<II", fx, len(code)))
            out.write(code)
            counts[WORD.unpack_from(code)[0]] += 1

        for _, _, code in scan(root/"white.exe"):
            add(code)
        assert counts == {0xfffe0101: 41, 0xffff0101: 7}
        for path in effects:
            _, fx = sdv(path.read_bytes())
            found = dict(streams(fx))
            # Cross-check against the independent byte lengths in the effect.
            for match in VERSION.finditer(fx):
                i = match.start()
                if i < 4:
                    continue
                n, = WORD.unpack_from(fx, i-4)
                if 8 <= n <= len(fx)-i and fx[i+n-4:i+n] == b"\xff\xff\0\0":
                    assert i in found and n == len(found[i]), (path, i, n)
            for i, code in found.items():
                assert i >= 4 and WORD.unpack_from(fx, i-4)[0] == len(code), (path, i)
                add(code)
            add(fx, True)
    assert counts == {0xfffe0101: 146, 0xffff0101: 78, 0xffff0103: 1, 0xffff0104: 8,
                      0xfffe0200: 61, 0xffff0200: 86, 0xfeff0901: 59}, counts


def compile_shader(dll, source, entry=None, profile=None):
    """Read the SDK buffer through ID3DXBuffer. Release diagnostics even on failure."""
    import ctypes as ct
    ptr = ct.c_void_p

    def method(obj, index, result):
        table = ct.cast(obj, ct.POINTER(ct.POINTER(ptr)))[0]
        return ct.WINFUNCTYPE(result, ptr)(table[index])(obj)

    code, errors = ptr(), ptr()
    args = [source, len(source), None, None]
    if entry:
        fn = dll.D3DXCompileShader
        args.extend([entry, profile])
    else:
        fn = dll.D3DXAssembleShader
    args.extend([0, ct.byref(code), ct.byref(errors)])
    if entry:
        args.append(None)
    try:
        hr = fn(*args)
        if hr or not code:
            detail = ct.string_at(method(errors, 3, ptr)) if errors else b""
            raise ValueError((entry, profile, hr, detail[:200]))
        return ct.string_at(method(code, 3, ptr), method(code, 4, ct.c_uint))
    finally:
        for obj in (code, errors):
            if obj:
                method(obj, 2, ct.c_uint)


def missing_inventory(root, target):
    """Private source only. Also exercise the legacy profiles for standalone FX
    vertex stages and the paired low-end stages. No includes or disk cache."""
    import ctypes
    dll = ctypes.WinDLL("d3dx9_25.dll", winmode=0x800)  # LOAD_LIBRARY_SEARCH_SYSTEM32
    counts = Counter()
    kinds = Counter()
    with target.open("wb") as out:
        def add(code):
            version, = WORD.unpack_from(code)
            assert version in (0xfffe0101, 0xfffe0200, 0xffff0101, 0xffff0104, 0xffff0200)
            counts[version] += 1
            out.write(struct.pack("<II", 0, len(code)))
            out.write(code)

        for path in sorted(root.iterdir()):
            if path.suffix.lower() not in (".fx", ".vsh", ".psh"):
                continue
            source = path.read_bytes()
            entries = re.findall(rb"(?im)^\s*([vp]s)output\w*\s+(\w+)\s*\(", source)
            try:
                if not entries:
                    assert path.suffix.lower() != ".fx"
                    add(compile_shader(dll, source))
                    kinds["asm"] += 1
                    continue
                fx = path.suffix.lower() == ".fx"
                kinds["fx" if fx else "hlsl"] += 1
                standalone = fx and all(stage.lower() == b"vs" for stage, _ in entries)
                for stage, name in entries:
                    stage = stage.lower()
                    add(compile_shader(dll, source, name, stage+b"_2_0"))
                    if standalone or name.lower().endswith(b"_lowend"):
                        legacy = b"vs_1_1" if stage == b"vs" else b"ps_1_4"
                        add(compile_shader(dll, source, name, legacy))
            except ValueError as exc:
                raise ValueError(path.name, *exc.args) from exc
    assert kinds == {"asm": 27, "hlsl": 2, "fx": 7}, kinds
    assert sum(counts.values()) == 49 and len(counts) == 5, counts
    print("MissingShaders", {f"{v:08x}": n for v, n in counts.items()})


if __name__ == "__main__":
    import sys
    for name in sys.argv[1:]:
        print(name, Counter(f"{WORD.unpack_from(code)[0]:08x}" for _, _, code in scan(Path(name))))
