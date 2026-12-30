"""Bounded, read-only DXBC census. Never load the input as a module."""
from struct import pack, unpack_from


def programs(data, tag=b'SHEX', offsets=False):
    pos = 0
    while (pos := data.find(b'DXBC', pos)) >= 0:
        start = pos
        pos += 4
        if start + 32 > len(data):
            continue
        version, length, count = unpack_from('<III', data, start+20)
        if version != 1 or not 0 < count <= 128 or not 32+4*count <= length <= len(data)-start:
            continue
        blob = memoryview(data)[start:start+length]
        chunks = {}
        for off in unpack_from(f'<{count}I', blob, 32):
            if not 32+4*count <= off <= length-8:
                break
            chunk_tag, size = unpack_from('<4sI', blob, off)
            if size > length-off-8:
                break
            chunks[chunk_tag] = blob[off+8:off+8+size]
        else:
            pos = start+length
            if tag in chunks and len(chunks[tag])>=8:
                token, words = unpack_from('<II', chunks[tag])
                assert words*4 == len(chunks[tag])
                yield (start, token, blob, chunks) if offsets else (token, blob, chunks)


def signature(chunk):
    for i in range(unpack_from('<I', chunk)[0]):
        off, index, system, kind, reg, mask = unpack_from('<5IB', chunk, 8+24*i)
        if not system:
            name = bytes(chunk[off:]).split(b'\0', 1)[0]
            assert name in (b'TEXCOORD', b'COLOR', b'SV_Position') and kind in (1, 3)
            yield name, index, kind, reg, mask


def pair_programs(image, output):
    # SM5.1, no RDEF. Match the declared interpolant names, indices, scalar
    # types, register numbers and masks. Exercise every occurrence in the PE.
    shaders = [{}, {}]
    for token, blob, chunks in programs(image.read_bytes()):
        assert token in (0x51, 0x10051)
        vs = token >> 16
        key = tuple(signature(chunks[b'OSGN' if vs else b'ISGN']))
        inputs = list(signature(chunks[b'ISGN'])) if vs else []
        shaders[vs].setdefault(key, []).append((blob, inputs))
    ps, vs = shaders
    assert ps.keys() == vs.keys()
    assert [sum(map(len, d.values())) for d in shaders] == [194, 100]
    count = 0
    with output.open('wb') as f:
        for key, vertices in vs.items():
            pixels = ps[key]
            for i in range(max(len(vertices), len(pixels))):
                vertex, inputs = vertices[i % len(vertices)]
                pixel, _ = pixels[i % len(pixels)]
                f.write(pack('<III', len(vertex), len(pixel), len(inputs)))
                f.write(vertex)
                f.write(pixel)
                for name, index, kind, _, _ in inputs:
                    f.write(pack('<16sII', name, index, kind))
                count += 1
    return count
