"""Convert consecutive port frame captures to a sealed Xenia v1 diagnostic replay.

Nearest existing: xb_xtr_trace.py reads PM4. XBDV contains expanded float4
inputs, not the original vertex declaration, indices or Xenos shaders. Replay
attribute zero as clip position and pixel c0 as color. The trace can check
submission, constants and viewport state, never prove original shader parity.
"""
import argparse
import hashlib
import json
import math
from pathlib import Path
import struct
import sys
import tempfile

TOOLS = Path(__file__).resolve().parents[2] / "targets/xbox360_ppc/port/tools"
sys.path.insert(0, str(TOOLS))
try:
    from xb_xtr_trace import EVENT, PACKET, PACKET_END, READ, STATE, records
finally:
    sys.path.pop(0)

HEADER = struct.Struct("<8sIHHIIQIIQ16x")
ENTRY = struct.Struct("<8sIHHQII")
VERTICES = 0x1000000
FRONT = 0x10000000
MAX_SIZE = 0x7fffffff


def registers(trace, first, data):
    # RegistersCommand includes three padding bytes after execute_callbacks.
    trace.extend(struct.pack("<III?3xII", STATE, first, len(data)//4, True, 0, len(data)))
    trace.extend(data)


def state(trace, first, *words):
    registers(trace, first, struct.pack(f"<{len(words)}I", *words))


def packet(trace, opcode, *payload):
    count = len(payload)
    trace.extend(struct.pack("<III", PACKET, 0x10000, count+1))
    header = 0xc0000000 | (count-1) << 16 | opcode << 8
    trace.extend(struct.pack(f">{count+1}I", header, *payload))
    trace.extend(struct.pack("<I", PACKET_END))


def program(trace, stage, instructions):
    # One pair of 48-bit CF instructions (ALLOC, EXEC_END), then 96-bit
    # instructions. VS fetches float4 at r0.x, MAX(a,a) exports it unchanged.
    alloc = 0xc000 | (stage+1) << 9
    execute = 1 | len(instructions) << 12
    sequence = 0 if stage else 1 | (2 << 2)  # fetch then synchronized ALU
    words = [0, alloc | execute << 16, 0x20000000 | sequence]
    for instruction in instructions:
        words.extend(instruction)
    packet(trace, 0x2b, stage, len(words), *words)


def draw(trace, row, path):
    data = path.read_bytes()
    magic, count, attrs = struct.unpack_from("<4sII", data)
    end = 12 + count * attrs * 16
    prim = row["prim"]
    if (magic != b"XBDV" or not 0 < count <= 65535 or not 0 < attrs <= 16
            or count != row.get("verts", count) or attrs != row.get("attrs", attrs)
            or prim not in (1, 2, 3, 4, 5, 6, 8, 13, 14, 15)
            or len(data) not in (end+8224, end+8256)):
        raise ValueError(f"{path}: invalid XBDV dimensions, primitive or payload")
    x, y, w, h, near, far, game_w, game_h = struct.unpack_from("<8f", data, end+4096)
    if not all(map(math.isfinite, (x, y, w, h, near, far, game_w, game_h))):
        raise ValueError(f"{path}: invalid viewport")
    rt = row.get("rt0", {})
    width, height = int(rt.get("w") or game_w or w), int(rt.get("h") or game_h or h)
    if not (0 < width <= 8192 and 0 < height <= 8192):
        raise ValueError(f"{path}: invalid render target")
    state(trace, 0x2000, width, 0)
    state(trace, 0x200e, 0, width | height << 16)
    state(trace, 0x2081, 0x80000000, width | height << 16)
    state(trace, 0x2100, count-1, 0, 0)
    state(trace, 0x2104, int(row.get("write_mask", "f"), 16) & 15)
    registers(trace, 0x210f, struct.pack("<6f", w/2, x+w/2, -h/2, y+h/2, far-near, near))
    state(trace, 0x2180, 0x30001)
    state(trace, 0x2201, 0x00010001)  # replace color and alpha
    state(trace, 0x2205, int(row.get("cull", "0"), 16) & 7, 0x3f)
    state(trace, 0x2208, 4)
    registers(trace, 0x4000, data[end:end+4096] + data[end+4128:end+8224])
    registers(trace, 0x4900, data[end+8224:] or bytes(32))
    size = end - 12
    trace.extend(struct.pack("<5I", READ, VERTICES, 0, size, size))
    trace.extend(data[12:end])
    state(trace, 0x4800, VERTICES | 3, size)  # little endian, size in dwords << 2
    export = 50 << 26 | 15 << 16 | 1 << 15  # retain scalar, write xyzw
    program(trace, 0, [(0x81000, 38 << 16 | 0x688, 4*attrs),
                       (export | 62, 0, 0xc2010100)])
    program(trace, 1, [(export, 0, 0x02000000)])
    packet(trace, 0x36, count << 16 | 2 << 6 | prim)  # DRAW_INDX_2, auto-index
    return width, height


def frame(trace, root, expected):
    summary = root / "summary.json"
    if summary.exists():
        doc = json.loads(summary.read_text(encoding="utf-8-sig"))
        if doc.get("truncated") or doc.get("frame", expected) != expected:
            raise ValueError(f"{root}: truncated or wrong capture frame")
    presented = False
    size = None
    drawn = 0
    with (root / "frame.jsonl").open(encoding="utf-8-sig") as f:
        for line in f:
            row = json.loads(line)
            if row["k"] == "draw" and row.get("drawn", True):
                if presented:
                    raise ValueError(f"{root}: draw after present")
                size = draw(trace, row, root / f"draw_{int(row['n'])}.bin")
                drawn += 1
            elif row["k"] == "present":
                if presented:
                    raise ValueError(f"{root}: multiple presents")
                presented = True
                src = row.get("src", {})
                size = row.get("game") or size or (src.get("w"), src.get("h"))
            if len(trace) > MAX_SIZE - 4096:
                raise ValueError("trace exceeds Xenia snapshot limit")
    if not presented or not size or len(size) != 2 or not all(type(n) is int and 0 < n <= 8192 for n in size):
        raise ValueError(f"{root}: missing present or invalid display size")
    w, h = size
    # Resolve the diagnostic color target to a tiled front buffer. The
    # copy engine takes its rectangle from three float2 vertices at VF0.
    pitch = (w+31) // 32
    rect = struct.pack("<6f", 0, 0, w, 0, 0, h)
    trace.extend(struct.pack("<5I", READ, VERTICES, 0, len(rect), len(rect)))
    trace.extend(rect)
    state(trace, 0x4800, VERTICES | 3, len(rect))
    state(trace, 0x2208, 6)
    state(trace, 0x2318, 1 << 8, FRONT, pitch*32 | ((h+31) & ~31) << 16, 6 << 7)
    packet(trace, 0x36, 3 << 16 | 2 << 6 | 8)
    # VdSwap reads the frontbuffer descriptor in texture fetch 0.
    state(trace, 0x4800, 0x80000002 | pitch << 22, FRONT | 6, (w-1) | (h-1) << 13, 0x688 << 1, 0, 1 << 9)
    packet(trace, 0x64, 0x53574150, FRONT, w, h)
    trace.extend(struct.pack("<II", EVENT, 0))
    return drawn


def check_trace(trace, frames):
    swaps = 0
    pending = False
    for tag, args, start, end in records(trace):
        if tag == PACKET:
            if pending or start == end or args[0] + end-start > 0x20000000:
                raise ValueError("invalid Xenia packet")
            pending = True
        elif tag == PACKET_END:
            if not pending:
                raise ValueError("unexpected Xenia packet end")
            pending = False
        elif tag == READ:
            if args[1] or args[0]+args[3] > 0x20000000 or args[3] != end-start:
                raise ValueError("invalid memory read")
        elif tag == STATE:
            if args[3] or args[0]+args[1] > 0x5003 or args[1]*4 != end-start:
                raise ValueError("invalid register block")
        elif tag == EVENT and args[0] == 0 and not pending:
            swaps += 1
        else:
            raise ValueError("unexpected trace command")
    if pending or swaps != frames:
        raise ValueError("incomplete packet or wrong Xenia swap count")


def convert(captures, out, base, title=0, rtc=946684800, xtr=None):
    span = len(captures)
    if not 1 <= span <= 60 or not 0 <= base <= 0xffffffff-span:
        raise ValueError("invalid Xbox 360 timeline")
    trace = bytearray(struct.pack("<I40sI", 1, b"0"*40, title))
    counts = [frame(trace, Path(folder), base+i) for i, folder in enumerate(captures, 1)]
    check_trace(trace, span)
    meta = json.dumps(dict(schema="phangrade.qa_snapshot.v1", console="xbox360_ppc", tier=2,
                           base_vblank=base, frame_span=span, rtc_seed=rtc, game_id=f"{title:08X}",
                           draw_counts=counts, diagnostic="XBDV position and c0, diagnostic shaders and resolve")).encode()
    offset = 128 + len(meta) + (-len(meta) % 16)
    total = offset + len(trace) + (-len(trace) % 16) + 32
    if total > MAX_SIZE:
        raise ValueError("snapshot too large")
    header = HEADER.pack(b"QASNAP01", 1, 4, 2, base, span, rtc, 2, 0, total)
    directory = (ENTRY.pack(b"META", 1, 0, 0, 128, len(meta), len(meta)) +
                 ENTRY.pack(b"FIFO", 1, 0, 0, offset, len(trace), len(trace)))
    digest = hashlib.sha256()
    out = Path(out)
    with tempfile.NamedTemporaryFile(dir=out.parent, delete_on_close=False) as f:
        for block in (header, directory, meta, bytes(-len(meta) % 16), trace, bytes(-len(trace) % 16)):
            digest.update(block)
            f.write(block)
        f.write(digest.digest())
        f.close()
        Path(f.name).replace(out)
    if xtr:
        Path(xtr).write_bytes(trace)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("captures", type=Path, nargs="+", help="ordered frame capture directories")
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--xtr", type=Path, help="also save the embedded trace")
    parser.add_argument("--base-vblank", "--base", type=int, required=True)
    parser.add_argument("--title-id", type=lambda s: int(s, 16), default=0)
    parser.add_argument("--rtc-seed", type=int, default=946684800)
    args = parser.parse_args()
    try:
        convert(args.captures, args.out, args.base_vblank, args.title_id, args.rtc_seed, args.xtr)
    except (OSError, KeyError, ValueError, TypeError, struct.error, OverflowError) as exc:
        parser.error(str(exc))


if __name__ == "__main__":
    main()
