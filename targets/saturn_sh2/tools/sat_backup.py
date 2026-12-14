"""Make a new Saturn port --save image from Vmem BUP files or internal backup RAM.

Nearest existing: port/saturn/sat_bup.c - reads and writes the port's SBUP
container, but does not decode console block chains or single-file exports.
"""
import argparse
from pathlib import Path
from struct import pack


def raw_files(ram):
    """Walk each file's block list, which can itself span nonconsecutive blocks."""
    if len(ram) == 65536:
        ram = ram[1::2]  # internal RAM occupies odd addresses on the Saturn bus
    if len(ram) != 32768 or not ram.startswith(b"BackUpRam Format" * 4):
        raise ValueError("expected Vmem BUP or formatted Saturn internal backup RAM")
    blocks = [ram[i:i + 64] for i in range(0, len(ram), 64)]
    used = {0, 1}
    for index, head in enumerate(blocks[2:], 2):
        if head[0] != 0x80:
            continue
        chain = [index]
        used.add(index)
        # First block has a 30-byte directory after the four reserved bytes.
        # Continuation blocks carry 60 bytes of block numbers and/or payload.
        stream = bytearray(head[34:])
        offset = 0
        while True:
            if offset + 2 > len(stream):
                raise ValueError("missing block list terminator")
            nxt = int.from_bytes(stream[offset:offset + 2], "big")
            offset += 2
            if not nxt:
                break
            if nxt >= len(blocks) or nxt in used or blocks[nxt][0] & 0x80:
                raise ValueError(f"invalid or shared continuation block {nxt}")
            used.add(nxt)
            chain.append(nxt)
            stream.extend(blocks[nxt][4:])
        size = int.from_bytes(head[30:34], "big")
        if size > len(stream) - offset:
            raise ValueError(f"truncated payload at block {index}")
        directory = (head[4:15] + b"\0" + head[16:26] + b"\0" + head[15:16]
                     + head[26:34] + pack(">H", len(chain)))
        yield directory, bytes(stream[offset:offset + size])


def decode(data):
    if data.startswith(b"Vmem"):
        if len(data) < 64 or int.from_bytes(data[44:48], "big") != len(data) - 64:
            raise ValueError("invalid BUP payload length")
        yield data[16:50], data[64:]
    elif data.startswith(b"123-456-STD") and data[3904:3906] == b"MC":
        raise ValueError("PlayStation DexDrive memory card, incompatible with Saturn")
    else:
        yield from raw_files(data)


def encode(files):
    entries = []
    names = set()
    blocks = 2
    for directory, payload in files:
        name = directory[:11]
        if not name[0] or name in names:
            raise ValueError(f"empty or duplicate filename {name!r}")
        names.add(name)
        # Match the internal device's capacity check in sat_bup.c (blocks_of).
        blocks += 1 + (len(payload) + 63) // 64
        if blocks > 512 or len(names) > 128:
            raise ValueError("files exceed the port's internal backup RAM capacity")
        entries.append(directory + pack(">I", len(payload)) + payload)
    if not entries:
        raise ValueError("no files found")
    return b"SBUP" + pack(">I", len(entries)) + b"".join(entries)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("sources", type=Path, nargs="+")
    parser.add_argument("--out", type=Path, required=True, help="new file, never overwritten")
    args = parser.parse_args()
    try:
        files = [entry for path in args.sources for entry in decode(path.read_bytes())]
        image = encode(files)
        with args.out.open("xb") as f:
            f.write(image)
    except (OSError, ValueError) as exc:
        parser.error(str(exc))
    for directory, payload in files:
        print(f"{directory[:11]!r} {directory[12:22]!r} {len(payload)} bytes")


if __name__ == "__main__":
    main()
