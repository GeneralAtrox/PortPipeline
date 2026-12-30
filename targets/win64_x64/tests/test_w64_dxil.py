"""Read-only audit of one PE build. Only shader bytes enter the translated fixture."""
from collections import Counter
from hashlib import sha256
import os
from pathlib import Path
from struct import pack, unpack_from
import zlib

import pytest

from test_w64_d3d12_render import TARGET, gate, run_fixture
from shex import programs

DIGEST = '6d0d60127b4fdd9b06d7f4027350bcb2386c1d4b3369424bb41b5510ed5fa534'
STAGES = ('PS', 'VS', 'GS', 'HS', 'DS', 'CS', 'Lib')
REQUIRES = {'wave': 0x4000, 'native16': 0x40000, 'DXR1.1': 0x100000,
            'direct_resource': 0x2000000, 'direct_sampler': 0x4000000}

# File offsets in the pinned PE. Match HairID, Luminance, RES, COLOR and
# hair strip interpolants. Two additional GS combinations have no pixel shader.
# VS, PS, GS, HS, DS. A zero leaves that stage unbound.
GRAPHICS = [
    (0x36bfe40, 0x36c1300),
    (0x36dd090, 0x36de660),
    (0x36e5140, 0x36e6950),
    (0x36ec310, 0x36e7770),
    (0x36ed5b0, 0x36f6a50),
    (0x36fa010, 0x36fb660),
    (0x36f89a0, 0x36fe160, 0x36ff330),
    (0x36fc740, 0x36fd580, 0x36ea8d0),
    (0x3706990, 0x36f7b20, 0x36eed50, 0x3700620, 0x3707190),
    (0x3706990, 0x36f7b20, 0x3703580, 0x3700620, 0x3707190),
    (0x370da40, 0x370ec70),
    (0x36d1380, 0, 0x36d1e20),
    (0x3706990, 0, 0x36e33e0, 0x3700620, 0x36df6f0),
]


def profile(token, chunks, profiles, features):
    stage = STAGES[token >> 16]
    assert chunks[b'DXIL'][8:12] == b'DXIL'
    profiles[stage, (token >> 4) & 15, token & 15] += 1
    flags, = unpack_from('<Q', chunks[b'SFI0'])
    features['RTS0'] += int(b'RTS0' in chunks)
    for name, mask in REQUIRES.items():
        features[name] += int(bool(flags & mask))
    return stage, flags


def audit(data):
    profiles, features, libraries = Counter(), Counter(), Counter()
    blobs = {}
    for offset, token, blob, chunks in programs(data, b'DXIL', True):
        stage, flags = profile(token, chunks, profiles, features)
        if stage == 'Lib':
            r = chunks[b'RDAT']
            count, = unpack_from('<I', r, 4)
            for part in unpack_from(f'<{count}I', r, 8):
                if unpack_from('<I', r, part)[0] == 4:  # FunctionTable
                    n, stride = unpack_from('<2I', r, part+8)
                    for i in range(n):
                        libraries[unpack_from('<I', r, part+32+i*stride)[0]] += 1
        blobs[offset] = (stage, flags, blob)
    print(profiles, features, libraries)
    return blobs


def cache(path):
    data = path.read_bytes()
    profiles, features = Counter(), Counter()

    def scan(buf):
        n = 0
        for token, _, chunks in programs(buf, b'DXIL'):
            profile(token, chunks, profiles, features)
            n += 1
        return n

    raw = scan(data)
    pos = records = dxil = 0
    while pos+17 <= len(data):
        flag, size, length = unpack_from('<BII', data, pos+8)
        if flag != 1 or not 0 < length <= len(data)-pos-17 or size > 1 << 24:
            break
        stream = zlib.decompressobj()
        inflated = stream.decompress(data[pos+17:pos+17+length], size+1)
        assert stream.eof and len(inflated) == size
        dxil += scan(inflated)
        records += 1
        pos += 17+length
    print(path.name, raw, records, dxil, 'outside zlib prefix', len(data)-pos, profiles, features)


def prepare(gen):
    if not (image := os.getenv('W64_DXIL_IMAGE')):
        return
    data = Path(image).read_bytes()
    assert sha256(data).hexdigest() == DIGEST
    blobs = audit(data)
    assert len(blobs) == 435
    cases = [(*row, *([0]*(6-len(row)))) for row in GRAPHICS]
    cases += [(0, 0, 0, 0, 0, off) for off, (stage, _, _) in blobs.items() if stage == 'CS']
    covered = {off for case in cases for off in case if off}
    assert covered == {off for off, (stage, _, _) in blobs.items() if stage != 'Lib'}
    with (gen/'dxil.bin').open('wb') as f:
        f.write(pack('<I', len(cases)))
        for offsets in cases:
            flags = 0
            shaders = []
            for off, expected in zip(offsets, ('VS', 'PS', 'GS', 'HS', 'DS', 'CS')):
                stage, bits, blob = blobs[off] if off else (expected, 0, b'')
                assert stage == expected
                flags |= bits
                shaders.append(blob)
            layout = {0x36e5140: 1, 0x370da40: 2}.get(offsets[0], 0)
            f.write(pack('<9I', offsets[0] or offsets[5], flags, layout, *map(len, shaders)))
            for blob in shaders:
                f.write(blob)


@pytest.mark.parametrize('compiler', gate.COMPILERS)
def test_stream_replay(tmp_path, compiler):
    guest = (TARGET/'tests/w64_dxil_guest.c').read_text()
    host = (TARGET/'tests/w64_dxil_host.c').read_text()
    run_fixture(tmp_path, compiler, guest, host, prepare)


if __name__ == '__main__':
    image_path = Path(os.environ['W64_DXIL_IMAGE'])
    audit(image_path.read_bytes())
    for candidate in (image_path.parents[2]/'content/content0').glob('*dx12*'):
        cache(candidate)
