"""SH-4 functions held only in tables of code pointers (handler, state and dispatch tables) or in one literal-pool word,
found by decoding: the entries no call reaches, so the census never makes them; and the data filter for other rules'
candidates (is_code).

tables() searches columns in records of 1..64 aligned words. A column can skip three null fields in a row.
It needs at least three good entries and a majority or tie. With no known function, every pointer must decode
and stay in the observed code span plus 8 KiB. Only a strided column at least half known admits short stubs.
Entries inside another candidate's flow are dropped individually, or the entire column for an unrolled sled.
A target must lie less than REACH after a known body or before one: never deep in the data after the code.

pool_held() finds the callbacks a function loads with mov.l @(disp,PC) and stores, passes or calls (Power Stone 2's
stage handlers 8c128bc0, 8c136a68). It reads the image, so it works in a workspace with no packets, where
core/data_funcs.candidates has no listings to read. An address any function reads or writes through is data.

flow(image, base, a, starts, bodies) decodes from a the way the CPU would run it: both ways of each conditional
branch, on through calls, to an rts, rte, jmp or braf on every path, with each delay slot checked (a branch or an
illegal word there is no code). It refuses an illegal or privileged word, a path that runs into a literal pool its own
code loads, into another function's body or out of the image, a path longer than MAX_INSNS, and fewer than MIN_INSNS
instructions in all: tables of floats, vertices and offsets decode as instructions often enough, but almost never as
a closed flow of them. entry_sane checks the first block for missing saves and uninitialized jump registers.

  python -m core.ptr_tables IMAGE BASE CODE_END STATE_DIR   counts, then each new target and its table or pool words

Nearest existing: core/data_funcs.tables requires known starts. This pass can also find all-new tables.
"""
import bisect
import json
import pathlib
import struct
import sys

_TR = pathlib.Path(__file__).resolve().parents[1] / "targets" / "dreamcast_sh4" / "translator"
if str(_TR) not in sys.path:
    sys.path.insert(0, str(_TR))
from sh4translate.decode import SLOT_ILLEGAL, SYSTEM, decode  # noqa: E402
from sh4translate.reg_effects import reads, writes  # noqa: E402

MAX_STRIDE = 64  # words per record
TABLE_MIN = 3     # code pointers in a run that make a table
NULL_GAP = 3      # consecutive empty fields in the same column
MAX_INSNS = 4096  # instructions one subroutine's flow may decode
MIN_INSNS = 2     # ... and at least (an "rts; nop" stub is code)
MIN_NEW = 4       # instructions a table target that is no function yet must decode to (two words of data rarely do)
REACH = 0x1000    # bytes a new target may lie from the nearest known body
LOOKAHEAD = 16    # instructions a loaded address is followed for (core/data_funcs)
ENDS = {"rts", "rte", "jmp", "braf"}
CALLS = {"jsr", "bsr", "bsrf"}
CACHE_OPS = {"pref", "ocbi", "ocbp", "ocbwb", "tas.b"}  # they address memory, with no @ in the decoder's name
POOL_LOADS = {"mov.l@pc": 4, "mov.w@pc": 2}


def p1(v):
    """The P1 (0x8c...) form of an SH-4 RAM address, or None outside RAM's P0/P1/P2 forms."""
    return (v & 0x1FFFFFFF) | 0x80000000 if v >> 29 in (0, 4, 5) and 0x0C000000 <= v & 0x1FFFFFFF < 0x0D000000 else None


class Bodies:
    """Sorted, merged body ranges of state/function_bodies.txt ("entry lo hi"); owner(a) is the entry whose body holds a."""

    def __init__(self, rows):
        self.rows = sorted(rows)  # (lo, hi, entry)
        self.lows = [r[0] for r in self.rows]
        self.ends = []
        for _, hi, _ in self.rows:
            self.ends.append(max(hi, self.ends[-1] if self.ends else 0))

    @classmethod
    def read(cls, path):
        rows = []
        for ln in pathlib.Path(path).read_text(encoding="utf-8").splitlines():
            t = ln.split()
            if len(t) == 3:
                rows.append((int(t[1], 16), int(t[2], 16), int(t[0], 16)))
        return cls(rows)

    def owner(self, a):
        k = bisect.bisect_right(self.lows, a) - 1
        while k >= 0 and self.ends[k] > a:  # an earlier body may contain a shorter one
            if self.rows[k][0] <= a < self.rows[k][1]:
                return self.rows[k][2]
            k -= 1
        return None

    def beside(self, a):
        """Is a less than REACH after a known body's end or before another's start?"""
        k = bisect.bisect_right(self.lows, a)
        return k > 0 and a - self.ends[k - 1] < REACH or k < len(self.lows) and self.lows[k] - a < REACH


def flow(image, base, a, starts=frozenset(), bodies=None, own=None):
    """(ok, why, instructions decoded, pool addresses) for the subroutine at a. own: the entry whose body a path may run
    in (a catalog function checked against itself); bodies None: no body check."""
    end = base + len(image)
    seen, pools, todo, n = set(), set(), [a], 0

    def word(pc):
        return struct.unpack_from("<H", image, pc - base)[0]

    while todo:
        pc = todo.pop()
        while True:
            if pc in seen:
                break
            if not base <= pc < end - 1 or pc % 2:
                return False, f"runs out of the image at {pc:08x}", n, pools
            if pc != a and pc in starts:
                break  # falls or branches into a known function: that path ends in code already judged
            if bodies is not None and (o := bodies.owner(pc)) is not None and o != own:
                return False, f"runs into function {o:08x}'s body at {pc:08x}", n, pools
            if pc in pools:
                return False, f"executes its own literal pool at {pc:08x}", n, pools
            x = decode(word(pc), pc)
            seen.add(pc)
            n += 1
            if n > MAX_INSNS:
                return False, f"more than {MAX_INSNS} instructions", n, pools
            if x.op == "illegal" or x.op in SYSTEM:
                return False, f"{'an illegal' if x.op == 'illegal' else 'a privileged'} word {x.word:04x} at {pc:08x}", n, pools
            if x.op in POOL_LOADS or x.op == "mova":
                ea = x.ea
                if not base <= ea < end:
                    return False, f"loads from {ea:08x}, outside the image, at {pc:08x}", n, pools
                if x.op in POOL_LOADS:
                    pools.update(range(ea, ea + POOL_LOADS[x.op], 2))
                    if seen & set(range(ea, ea + POOL_LOADS[x.op], 2)):
                        return False, f"loads its own code as a constant at {pc:08x}", n, pools
            if x.delayed:
                s = pc + 2
                if not base <= s < end - 1:
                    return False, f"delay slot out of the image at {s:08x}", n, pools
                y = decode(word(s), s)
                if y.op == "illegal" or y.op in SLOT_ILLEGAL or y.op in SYSTEM:
                    return False, f"a branch or illegal word in the delay slot at {s:08x}", n, pools
                if y.op in POOL_LOADS:
                    pools.update(range(y.ea, y.ea + POOL_LOADS[y.op], 2))
                seen.add(s)
                n += 1
                if x.op in ENDS:
                    break
                if x.op == "bra":
                    pc = x.ea
                    continue
                if x.op in ("bt/s", "bf/s"):
                    todo.append(x.ea)
                pc += 4  # bsr, jsr, bsrf return here; a delayed conditional falls through
                continue
            if x.op in ("bt", "bf"):
                todo.append(x.ea)
            pc += 2
    if n < MIN_INSNS:
        return False, "fewer than two instructions", n, pools
    flow.span = (min(seen), max(seen) + 2)
    return True, "", n, pools


def code_pools(image, base, starts, bodies=None):
    """Every literal-pool address the known functions' code loads (no table word sits there)."""
    out = set()
    for s in starts:
        if base <= s < base + len(image):
            out |= {p & ~3 for p in flow(image, base, s, frozenset(), None)[3]}
    return out


def entry_sane(image, base, a):
    """Check only the entry block, through the first transfer and its delay slot."""
    written = {4, 5, 6, 7, 15}
    pushed = set()
    slot = False
    for i in range(65):  # include a slot after instruction 64
        if i == 64 and not slot:
            break
        pc = a + i * 2
        if not base <= pc <= base + len(image) - 2:
            return False
        x = decode(struct.unpack_from("<H", image, pc - base)[0], pc)
        if x.op == "illegal" or x.op in SYSTEM or (slot and x.op in SLOT_ILLEGAL):
            return False
        if x.op in ("jmp", "jsr", "braf", "bsrf") and x.m not in written:
            return False
        if x.op == "mov.l@-_st" and x.n == 15:
            pushed.add(x.m)
        if x.word == 0x4f22:
            pushed.add("pr")
        if x.word == 0x4f26 or (x.op == "mov.l@+_ld" and x.m == 15 and 8 <= x.n <= 14):
            reg = "pr" if x.word == 0x4f26 else x.n
            if reg not in pushed:
                return False
            pushed.remove(reg)
        if slot or x.op in ("bt", "bf"):
            break
        slot = x.delayed
        written.update(int(r[1:]) for r in writes(x) if r.startswith("r"))
    return True


def columns(words, code_word):
    """Maximal runs in each residue class, visiting only pointer words and their possible null successors."""
    for s in range(1, MAX_STRIDE + 1):
        visited = set()
        for first in code_word:
            if first in visited:
                continue
            run = [first]
            i = first + s
            gap = 0
            while i < len(words):
                if i in code_word:
                    visited.add(i)
                    run.append(i)
                    gap = 0
                elif words[i] == 0 and gap < NULL_GAP:
                    gap += 1
                else:
                    break
                i += s
            if len(run) >= TABLE_MIN:
                yield s, run


def tables(image, base, code_end, starts, bodies, pools=frozenset()):
    """Map each new target to its distinct table word addresses across all strides."""
    starts = set(starts)
    min_body = min(bodies.lows, default=base)
    max_body = max(bodies.ends, default=base)
    words = struct.unpack_from(f"<{len(image) // 4}I", image)
    code_word = {}
    for i, w in enumerate(words):
        t = p1(w)
        if t is None or t % 2 or not base <= t < code_end:
            continue
        at = base + 4 * i
        if at not in pools and bodies.owner(at) is None and bodies.owner(at + 2) is None:
            code_word[i] = t

    sizes, spans = {}, {}

    def size(t):
        if t in starts:
            return MAX_INSNS
        if t not in sizes:
            sizes[t] = 0
            if (t & ~3) not in pools and bodies.owner(t) is None and bodies.beside(t) and entry_sane(image, base, t):
                ok, _, n, _ = flow(image, base, t, starts, bodies)
                if ok:
                    sizes[t] = n
                    spans[t] = flow.span
        return sizes[t]

    out = {}
    for s, run in columns(words, code_word):
        known = sum(code_word[i] in starts for i in run)
        if known == len(run):
            continue
        if not known and any(not min_body <= code_word[i] <= max_body + 0x2000 for i in run):
            continue
        minimum = MIN_INSNS if s > 1 and 2 * known >= len(run) else MIN_NEW
        good = [i for i in run if size(code_word[i]) >= minimum]
        if len(good) < TABLE_MIN or 2 * len(good) < len(run) or (not known and len(good) != len(run)):
            continue
        new_ts = {code_word[i] for i in good} - starts
        nested = {u for t in new_ts for lo, hi in [spans[t]] for u in new_ts if u != t and lo < u < hi}
        if 2 * len(nested) >= len(new_ts):
            continue
        for i in good:
            t = code_word[i]
            if t in new_ts and t not in nested:
                out.setdefault(t, set()).add(base + 4 * i)
    return {t: sorted(ats) for t, ats in out.items()}


def scan(image, base, code_end, starts, bodies):
    """tables() with the known functions' literal pools left out, then pool_held(): {target: [table or pool words]}."""
    pools = code_pools(image, base, starts)
    return {**pool_held(image, base, code_end, starts, bodies, pools), **tables(image, base, code_end, starts, bodies, pools)}


def _use(image, base, pc, hi, reg):
    """How the code after pc uses the address it loaded there into reg: "data" (memory is reached through it), "value"
    (stored, passed, compared or called) or None."""
    r, value = f"r{reg}", None
    for p in range(pc + 2, min(pc + 2 + 2 * LOOKAHEAD, hi - 1), 2):
        x = decode(struct.unpack_from("<H", image, p - base)[0], p)
        used = r in reads(x)
        if used and ("@" in x.op or x.op in CACHE_OPS) and not (x.op.endswith("_st") and x.m == reg and x.n != reg):
            return "data"
        if used or (x.op in CALLS and 4 <= reg <= 7):
            value = "value"
        if x.op in ENDS or x.op in ("bra", "illegal") or x.op in CALLS and 4 <= reg <= 7 or r in writes(x) and not used:
            break
    return value


def pool_held(image, base, code_end, starts, bodies, pools):
    """{target: [literal-pool words]} of the subroutines outside every body whose address known code only loads and uses
    as a value. Two whose flows share code are one block of data read twice: neither is kept."""
    held, data = {}, set()
    for lo, hi, _ in bodies.rows:
        for pc in range(max(lo, base), min(hi, base + len(image)) - 1, 2):
            x = decode(struct.unpack_from("<H", image, pc - base)[0], pc)
            if x.op != "mov.l@pc" or (pc & ~3) in pools or not base <= x.ea <= base + len(image) - 4:
                continue
            t = p1(struct.unpack_from("<I", image, x.ea - base)[0])
            if t is None or t % 2 or not base <= t < code_end or t in starts or (t & ~3) in pools or not bodies.beside(t):
                continue
            use = _use(image, base, pc, hi, x.n)
            if use == "data":
                data.add(t)
            held.setdefault(t, set()).update([x.ea] if use == "value" else [])
    spans = {}
    for t in held:
        if bodies.owner(t) is None and entry_sane(image, base, t):
            ok, _, n, _ = flow(image, base, t, starts, bodies)
            if ok and n >= MIN_NEW:
                spans[t] = flow.span
    return {t: sorted(held[t]) for t, (lo, hi) in spans.items() if held[t] and t not in data
            and not any(u != t and lo < b and a < hi for u, (a, b) in spans.items())}


def is_code(image, base, a, starts, bodies):
    """Does a decode as a whole subroutine outside every body (flow())? The data filter for other rules' candidates."""
    return bodies.owner(a) is None and flow(image, base, a, starts, bodies)[0]


def main(argv):
    if len(argv) != 5:
        print(__doc__)
        return 2
    image = pathlib.Path(argv[1]).read_bytes()
    state = pathlib.Path(argv[4])
    starts = {int(f["addr"], 16) for f in json.loads((state / "catalog.json").read_text(encoding="utf-8"))["functions"]}
    new = scan(image, int(argv[2], 16), int(argv[3], 16), starts, Bodies.read(state / "function_bodies.txt"))
    print(f"new table-held or pool-held functions: {len(new)}")
    for t, ws in sorted(new.items()):
        print(f"  {t:08x}  in table or pool word(s) {' '.join(f'{w:08x}' for w in ws[:4])}")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
