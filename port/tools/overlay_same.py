"""Whether two overlay units need telling apart (gen_overlays.py): a unit's C runs right over another's bytes when its
code is the same there and so is all data the translator writes into the C as values. Code alone is not enough: two
stage files can hold the same instructions and differ in one pool word, which the C has as a number.

What the translator takes from the image besides instructions (every use of Image.u16, u32 and data in
targets/dreamcast_sh4/translator/sh4translate):
  - pool words, `mov.w` and `mov.l @(disp,PC)`;
  - jump tables (jumptab.py, translate_jump_tables.py, gconst.def_table): byte, halfword or word entries, each a `case`
    of a switch, from a mova or a pointer in the pool. Code only such a table reaches is taken from the gap it lies in;
  - the FPSCR word an `lds.l @Rm+,FPSCR` loads from a constant address (framestore.fpscr_pool_word).
folded() lists that data. A table's length is not known here, so it takes the whole gap from a mova up to the next code,
and from a pointer all entries that could be code addresses: more than the C holds, so that it is not less. Everything
else the C reads from RAM when it runs, as the game does.

A slot unit's own addresses move with it (overlay_slots.rebase_text), so two slot units may differ in a pool or table
word that points into each one's own block at the same offset. Any other difference counts.

Nearest existing: overlay_slots.py - where units may lie and what moves with them; this reads what their C holds."""
import bisect

JMP_REACH = 0x4000   # jumptab.extent_table's limit from a table to the next code
CODE_WORDS = 1024    # ... and on its entries
LOADED = 16          # the words jumptab.loaded_table may read whatever they hold


def in_block(value, block):
    """Whether the address value (the 0x8c, 0x0c and 0xac forms alike) lies in block (lo, hi): overlay_slots.rebase_text
    moves a literal by this very test."""
    return block[0] & 0x0fffffff <= value & 0x0fffffff < block[1] & 0x0fffffff


def moved(x, y, home, rival):
    """1 if word x of a unit whose block is home and word y of a rival whose block is rival name the same offset of each
    one's own block."""
    return (in_block(x, home) and in_block(y, rival) and x >> 28 == y >> 28
            and (x - home[0]) & 0x0fffffff == (y - rival[0]) & 0x0fffffff)


def written(cfg):
    """The addresses a workspace's project.json "written_code" names (translate.written_code): the C reads those."""
    out = set()
    for k in cfg.get("written_code") or {}:
        lo, _, hi = k.partition("..")
        out.update(range(int(lo, 16), int(hi, 16) if hi else int(lo, 16) + 2))
    return out


def _table_jumps(half, blocks):
    """(brafs, word) of one function: the addresses of its `braf`, and whether a `jmp @rN` takes rN from anything but
    the pool word loaded nearest before it (then a table may hold its targets)."""
    brafs, word = [], False
    for s, e in blocks:
        last = {}
        for a in range(s, e - 1, 2):
            w = half(a)
            n = w >> 8 & 15
            if w & 0xf0ff == 0x0023:
                brafs.append(a)
            elif w & 0xf0ff == 0x402b:
                word |= last.get(n) != 13
            elif w >> 12 not in (2, 8, 10, 11, 15):    # (stores, branches, FPU: the rest may write rN, 12 r0)
                last[0 if w >> 12 == 12 else n] = w >> 12
    return brafs, word


def folded(own, ranges, bodies, skip=()):
    """(words, halves, far) the translator may write into the C of a unit: the addresses of its 4-byte constants, of its
    other data by the halfword, and those of both that lie away from the code, where the game may keep variables too.
    own(a, n): image bytes; bodies: {function: [(start, end)]}; skip: written()."""
    code = sorted({b for v in bodies.values() for b in v})
    half = lambda a: int.from_bytes(own(a, 2), "little")  # noqa: E731
    full = lambda a: int.from_bytes(own(a, 4), "little")  # noqa: E731
    held = lambda a, n: any(lo <= a and a + n <= hi for lo, hi in ranges)  # noqa: E731
    starts = [s for s, _ in code]

    def code_end(a):    # of the code a lies in, or None
        i = bisect.bisect_right(starts, a) - 1
        return code[i][1] if i >= 0 and a < code[i][1] else None
    def offsets(a):     # what a table of halfwords or bytes, signed or not, bytes doubled or not, would add there
        w = half(a)
        return {w, w - 0x10000, *(k * v for b in (w & 255, w >> 8) for v in (b, b - 256) for k in (1, 2))}
    words, halves, far = set(), set(), set()
    for blocks in bodies.values():
        brafs, word = _table_jumps(half, blocks)
        movas, points, fpscr = set(), set(), False
        for s, e in blocks:
            for a in range(s, e - 1, 2):
                w = half(a)
                at = (a & ~3) + 4 + (w & 255) * 4
                if w >> 12 == 9:
                    halves.add(a + 4 + (w & 255) * 2)
                elif w >> 12 == 13:
                    words.add(at)
                    v = full(at)
                    if v & 0x1f000000 == 0x0c000000:
                        points.add(v & 0x0fffffff | 0x80000000)
                elif w >> 8 == 0xC7:
                    movas.add(at)
                fpscr |= w & 0xf0ff == 0x4066
        for a in movas | (points if fpscr else set()):
            halves.update((a, a + 2))
            far.update((a, a + 2) if a not in movas else ())
        if brafs or word:   # (a mova into code: the table's address less its first index)
            movas = {code_end(a) or a for a in movas}
        else:
            movas, points = set(), set()
        for a in movas | {b + 4 for b in brafs if code_end(b + 4) is None}:
            i = bisect.bisect_right(starts, a)
            if i < len(starts) and starts[i] - a <= JMP_REACH:
                halves.update(range(a & ~1, starts[i], 2))
            else:   # nothing but data after it
                halves.update(range(a & ~1, a + JMP_REACH // 16, 2))
                far.update(range(a & ~1, a + JMP_REACH // 16, 2))
        for a in movas | points:
            run = 0
            while word and run < 4 * CODE_WORDS and held(a + run, 4) and code_end(a + run) is None and (
                    run < 4 * LOADED or full(a + run) & 0x1f000001 == 0x0c000000):
                words.add(a + run)
                run += 4
            while (a in points and run < 4 * CODE_WORDS and held(a + run, 2) and code_end(a + run) is None
                    and any(code_end(b + 4 + e) for b in brafs for e in offsets(a + run))):
                halves.add((a + run) & ~1)
                run += 2
            if a in points:
                far.update(range(a & ~1, a + run, 2))
    words = {a for a in words if held(a, 4) and not any(a + k in skip for k in range(4))}
    halves = {a for a in halves if held(a, 2) and a & ~3 not in words and a not in skip and a + 1 not in skip}
    return words, halves, far


def same(own, read, blocks, data, rr, home=None, rival=None):
    """1 if a rival holds the unit's code, and the data its C has as values (folded), wherever the rival's ranges rr
    overlap them: either build of it runs right, so the two need no telling apart. Nor do they when the rival's ranges
    hold none of the unit's code: that code is still there when the rival is loaded, and still the unit's. home, rival:
    (lo, hi) of the two slot units' blocks, None for fixed units."""
    if not any(max(s, lo) < min(e, hi) for s, e in blocks for lo, hi in rr):
        return 1
    held = lambda a, n: any(lo <= a and a + n <= hi for lo, hi in rr)  # noqa: E731
    for s, e in blocks:
        for lo, hi in rr:
            a, b = max(s, lo), min(e, hi)
            if a < b and own(a, b - a) != read(a, b - a):
                return 0
    words, halves, _ = data
    if any(own(a, 2) != read(a, 2) for a in halves if held(a, 2)):
        return 0
    for a in words:
        if held(a, 4):
            x, y = (int.from_bytes(r(a, 4), "little") for r in (own, read))
            near = home and (in_block(x, home) or in_block(y, rival))
            if not (moved(x, y, home, rival) if near else x == y):
                return 0
    return 1


def data_windows(own, ranges, blocks, data, n):
    """[(addr, bytes)] of the n-byte windows that hold some of the unit's folded data and otherwise only more of it or
    code: nothing the game may change. None that holds a RAM address: the loader may have moved it."""
    words, halves, far = data
    fixed = (halves | {a + k for a in words for k in (0, 2)}) - far
    whole = fixed | {a for s, e in blocks for a in range(s, e, 2)}
    ram = lambda a: int.from_bytes(own(a, 4), "little") & 0x1f000000 == 0x0c000000  # noqa: E731
    out = []
    for a in sorted({a - k for a in fixed for k in range(0, n, 2)}):
        b = own(a, n)
        if (all(k in whole for k in range(a, a + n, 2)) and any(lo <= a and a + n <= hi for lo, hi in ranges)
                and len(b) == n and len(set(b)) > 1 and not any(ram(k) for k in range(a & ~3, a + n, 4))):
            out.append((a, b))
    return out


def compare(u, info, own, rivals, home=None):
    """(blocks, data, alike) of a unit: its code, folded() and the ids of the rivals (overlay_slots.rivals_of) that are
    same() to it. info: gen_overlays.worker's; home: the unit's own slot block. A body under 4 bytes (a return and its
    slot) is no function but data the census took for one, and does not count."""
    inu = lambda a: any(lo <= a < hi for lo, hi in u["ranges"])  # noqa: E731
    bodies = {f: [(s, e) for s, e in v if inu(s)] for f, v in info["bodies"].items()}
    bodies = {f: v for f, v in bodies.items() if sum(e - s for s, e in v) >= 4}
    blocks = [b for v in bodies.values() for b in v]
    data = folded(own, u["ranges"], bodies, set(info["written"]))
    return blocks, data, [rid for rid, rr, read, block in rivals if same(own, read, blocks, data, rr, home, block)]


def tells(a, b, rr, read):
    """Whether window (a, b) fails with the rival loaded whatever the RAM around the rival still holds: a byte the rival
    writes there differs."""
    over = [(max(a, lo), min(a + len(b), hi)) for lo, hi in rr]
    return any(read(x, y - x) != b[x - a:y - a] for x, y in over if x < y)


def untold(windows, rivals, alike):
    """The rivals no identity window tells the unit apart from, though they are not the same to it."""
    return [rid for rid, rr, read, *_ in rivals
            if rid not in alike and not any(tells(a, b, rr, read) for a, b in windows)]
