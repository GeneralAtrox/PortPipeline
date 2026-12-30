"""Read-only replay against the seven original images, independent of pytest.

Pass the STK and Witcher EXE paths and Bannerlord's Win64_Shipping_Client
directory, in that order. The manifests pin the images and the switch map
before recovery. Each case lists the jump RVA, table RVA and selector domain.
"""
import hashlib
import json
from pathlib import Path
import sys

TARGET = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(TARGET/'translator'),str(TARGET.parent/'x64_core/translator')]
from winx64.discover import Discovery
from winx64.pe import PE


# Image SHA-256, original site count and map digest, signed offsets, new cases.
IMAGES = {
    'supertuxkart.exe': (
        'cbbc2e03a79c669c02878a7345e46094657a7a8c4f4fd97496f909a0bcd5a650',
        228, 'e82c8833e57af4667b03282eb5f0ce3e191efa638e6e1392a724e146d1dbc91d', True, [
            (0x7d685, 0xb82edc, 6),
            (0x32f4c7, 0xbb38b8, 10),
            (0x48d839, 0xbcc894, 7),
            (0xa693f4, 0xc3fcbc, 22),
            (0xa695f4, 0xc3f06c, 22),
            (0xa697f4, 0xc3fd14, 22),
            (0xa699f4, 0xc3f0c4, 22),
        ]),
    'gfesdk.dll': (
        '85b728e8e6a0f9b8cddb0c457cd6d623dcf714a7fc6f0541de753b4960760766',
        114, 'e8224261add93227fc4d1661c4d56e960d7c80b5885a09c46c12dd4d63d07c16', False, [
            (0x2663ab, 0x26634c, 17),
        ]),
    'amd_ags_x64.dll': (
        '3a1a1167919c6c0c8e5fdb6570f1ac217b92b4540ae7bfc2e41cac9e274a729a',
        1, '4277abb9d1418d8da6b8d1906961a77137c863066a444d53cd7d6b29904f024d', False, [
            (0x53f2, 0x53f5, 16),
        ]),
    'taleworlds.native.dll': (
        '27df81f6a94555bed79d9bd9a61bf523b64066e5fdb0dd9ac69d9eded20bbc26',
        363, 'b71d1a0b5f1ce94eb6fb817674e05ccbe7ee066b122743394f6696e14219f471', False, [
            (0x6789aa, 0x67aa00, 19),
        ]),
    'd3dcompiler_47.dll': (
        '798493253f23d637649d58858956886ba821edbd9f7d905aba89d718cff7aa9d',
        804, 'c774025bd05353fbd5d63a2e182bf67880d70b3d0921e90769c1835c49f040c1', False, [
            (0x4082c, 0x40b88, 5),
            (0x60cfa, 0x61400, 5),
            (0x611ba, 0x6169c, 5),
            (0x73836, 0x73ecc, 5),
            (0x775f8, 0x77728, 5),
            (0x77a38, 0x77b60, 5),
            (0x9d19c, 0x9d828, 5),
            (0xb7d88, 0xb8038, 5),
            (0xb8fb4, 0xb9e34, 5),
            (0xb9744, 0xba100, 5),
            (0xbf408, 0xbf6b0, 5),
            (0xd9ac8, 0xda588, 5),
            (0xdad9b, 0xdc0b0, 5),
            (0x1868c2, 0x187428, 5),
            (0x186b2c, 0x1876c4, 5),
            (0x188df4, 0x189db8, 5),
            (0x1890db, 0x18a054, 5),
            (0x18aaab, 0x18bc40, 5),
            (0x18abf3, 0x18bedc, 5),
            (0x18af21, 0x18c178, 5),
            (0x18c53c, 0x18cab4, 5),
            (0x18c685, 0x18cd50, 5),
            (0x1961ec, 0x196dd4, 5),
            (0x196490, 0x197070, 5),
            (0x1dbc63, 0x1dbfa0, 5),
        ]),
    'eossdk-win64-shipping.dll': (
        '9f65eeaeec672826f505bf742c2c704c5ff0ec504c58534aa12262c7ad52a3b6',
        437, '67a889016033884d4657e64a8ebd4e516d92ffa6000d46bdfbe9ece278977710', True, [
            (0xcf86, 0xd264, 4),
            (0xf4ae1, 0xf4c80, 8),
            (0x11d4d4, 0x11d6dc, 4),
            (0x11d580, 0x11d6ec, 4),
            (0x17b209, 0x17b220, 4),
            (0x17b272, 0x17b2a0, 4),
            (0x1a9ba9, 0x1a9f04, 6),
            (0x1e6e13, 0x1e6e34, 4),
            (0x2109d2, 0x2109ec, 4),
            (0x24ec57, 0x24f1f8, 4),
            (0x24f00c, 0x24f1e8, 4),
            (0x25611a, 0x256600, 4),
            (0x2566de, 0x256704, 4),
            (0x2567fa, 0x256818, 4),
            (0x2568f9, 0x256910, 4),
            (0x256e8b, 0x256ef8, 4),
            (0x289a18, 0x289a50, 4),
            (0x28b2a8, 0x28b358, 4),
            (0x294f20, 0x294f64, 4),
            (0x2a26b8, 0x2a2758, 4),
            (0x2a50c3, 0x2a57bc, 4),
            (0x2a58c4, 0x2a5cfc, 4),
            (0x2a764b, 0x2a7724, 4),
            (0x2f9ae5, 0x2f9b50, 4),
            (0x307e2b, 0x307e48, 4),
        ]),
    'witcher3.exe': (
        '6d0d60127b4fdd9b06d7f4027350bcb2386c1d4b3369424bb41b5510ed5fa534',
        1364, 'a4ce1e534223786a41ddfe0cbefcd59559aede3ba16cb17acbd2d3253c7149b8', False, [
            (0xf0ba23, 0xf0e7dc, 16),
            (0xf0a925, 0xf0e6f4, 16),
            (0x1cbb801, 0x1cbb854, (2, 7)),
            (0x1cbba10, 0x1cbba64, (2, 7)),
            (0x1d4af12, 0x1d4af84, (2, 7)),
        ]),
}


# Newly reachable nested tables are separate from the original 65 reports.
NESTED = {
    'eossdk-win64-shipping.dll': [
        (0xcfc0, 0xd274, 4), (0xd006, 0xd274, 4), (0xd045, 0xd274, 4),
        (0xd07f, 0xd284, 4), (0xd0b9, 0xd284, 4), (0xd0f8, 0xd284, 4),
        (0x2561be, 0x256610, 4), (0x256202, 0x256620, 4),
        (0x25624d, 0x256620, 4), (0x256290, 0x256620, 4),
        (0x2562d0, 0x256630, 1), (0x256315, 0x256630, 4),
        (0x2563b1, 0x256640, 4), (0x2563f5, 0x256650, 4),
        (0x256437, 0x256650, 4), (0x256479, 0x256650, 4),
    ],
}


def replay(path):
    _, count, before, signed, cases = IMAGES[path.name.lower()]
    with PE.open(path) as pe:
        observed = {}

        def collect(f):
            if f.error:
                raise ValueError(f'{f.start:x}: {f.error}')
            for jump, targets in f.switches.items():
                observed[hex(jump-pe.base)] = [t-pe.base for t in targets]

        scan = Discovery(pe, collect)
        if scan.unrecovered:
            raise ValueError(f'{path.name}: unconfirmed {scan.unrecovered}')
        nested = NESTED.get(path.name.lower(), [])
        for jump, table, domain in cases+nested:
            indices = range(domain) if isinstance(domain, int) else domain
            expected = sorted({table+pe.word(table+4*i,'i') if signed else pe.word(table+4*i)
                               for i in indices})
            actual = observed.pop(hex(jump), None)
            if expected != actual:
                raise ValueError(f'{path.name}+{jump:x}: expected {expected}, got {actual}')
        payload = json.dumps(sorted(observed.items()),separators=(',',':')).encode()
        if len(observed)!=count or hashlib.sha256(payload).hexdigest()!=before:
            raise ValueError(f'{path.name}: baseline switch map changed ({len(observed)}/{count})')
    print(f'{path.name}: {len(cases)} recovered, {len(nested)} nested, {count} unchanged', flush=True)


def main(stk, witcher, directory):
    for name, (digest, *_) in IMAGES.items():
        path = {'supertuxkart.exe':stk, 'witcher3.exe':witcher}.get(name, directory/name)
        with path.open('rb') as file:
            if hashlib.file_digest(file,'sha256').hexdigest()!=digest:
                raise ValueError(f'Unexpected input {path}')
        replay(path)


if __name__=='__main__':
    main(*map(Path,sys.argv[1:]))
