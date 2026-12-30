"""Compile overlapping SH-2 images into guarded straight-line C blocks for a Saturn port.
Nearest existing: overlay.py - its function ABI cannot keep the entire machine context
live across internal calls and interrupts. Reuse its discovery and instruction emitter.
Run after gen_saturn.py, before nativise.py. Use a fresh generated directory.
"""
import argparse
from collections import defaultdict
import json
from pathlib import Path
import re

from overlay import DP, Image, PortTranslator, Signature, TargetFacts, TranslateError, writable_slots

FLAGS = {'t': 0, 'ss': 1, 'sq': 8, 'sm': 9}
BRANCHES = {'bt', 'bf', 'bt/s', 'bf/s', 'bra', 'bsr', 'jmp', 'jsr', 'braf', 'bsrf', 'rts'}
SPECIAL = {'mac.w', 'rte', 'trapa', 'sleep'}


def branch(i):
    o, pc = i.op, i.addr
    if o == 'rts':
        return 'x->tgt = x->pr; return K_RET;'
    if o in ('bt', 'bf', 'bt/s', 'bf/s'):
        delayed = o.endswith('/s')
        field = 'tgt' if delayed else 'next'
        kind = 'K_JUMP' if delayed else 'K_NONE'
        sense = '!' if o.startswith('bf') else ''
        return (f'x->{field} = {sense}(c->sr & 1u) ? {i.ea}u : {pc + (4 if delayed else 2)}u; '
                f'return {kind};')
    target = f'{i.ea}u' if o in ('bra', 'bsr') else f'x->R[{i.m}]'
    if o in ('braf', 'bsrf'):
        target += f' + {pc + 4}u'
    if o in ('bsr', 'bsrf', 'jsr'):
        return f'x->pr = {pc + 4}u; x->tgt = {target}; return K_CALL;'
    return f'x->tgt = {target}; return K_JUMP;'


def instruction(ft, i):
    """Emit directly against the shared register file. Keep pool reads live and off the bus."""
    if i.op in BRANCHES:
        return branch(i)
    if i.op in SPECIAL or (i.op.startswith(('ldc', 'stc')) and i.imm == 2):
        return None
    if i.op in ('mov.l@pc', 'mov.w@pc'):
        if (i.addr ^ i.ea) >> 20:
            return None  # a cross-bank literal must use the full bus
        value = f'sat_block_long({i.ea}u)' if i.op == 'mov.l@pc' else f'(u32)(s32)(s16)sat_block_word({i.ea}u)'
        return f'x->R[{i.n}] = {value};'
    try:
        text = ' '.join(ft.emit_insn(i, {}))
    except TranslateError:
        return None
    text = re.sub(r'\br(\d+)\b', r'x->R[\1]', text)
    text = re.sub(r'\b(pr|mach|macl)\b', r'x->\1', text)
    text = text.replace('sh4_stc_sr()', 'c->sr').replace('sh4_stc_gbr()', 'c->gbr')
    for flag, shift in FLAGS.items():
        if not re.search(rf'\b{flag}\b', text):
            continue
        write = re.search(rf'\b{flag} = ', text)
        init = f'u32 {flag} = (c->sr >> {shift}) & 1u;'
        flush = f' c->sr = (c->sr & ~{1 << shift}u) | ({flag} << {shift});' if write else ''
        text = '{ ' + init + ' ' + text + flush + ' }'
    return text


class Overlay:
    """One code file and what is known of it: its entries, the instructions they reach and its literal pool words."""

    def __init__(self, spec, facts):
        image, base, bodies = spec
        self.name, self.origin, self.facts = Path(image).name, int(base, 16), facts
        self.img = Image(Path(image).read_bytes(), self.origin)
        self.end = self.origin + len(self.img.data)
        if self.origin & 1 or self.origin >> 20 not in (2, 96) or (self.origin & 0xfffff) + len(self.img.data) > 0x100000:
            raise ValueError('image must fit in one work RAM bank')
        self.entries = {int(s.split()[0], 16) for s in Path(bodies).read_text().splitlines() if s.strip()}
        if not self.entries or any(e & 1 or not self.img.has(e, 2) for e in self.entries):
            raise ValueError("empty entry list or invalid code address")
        self.live = writable_slots(self.img)
        self.visited, self.pool, self.starts, self.tried = set(), set(), set(self.entries), set()

    def trace(self, entry, entries, found=False):
        """Adds what entry reaches. found: a guess, dropped when it does not decode as a whole function."""
        ft = PortTranslator(self.img, entry, Signature.generic(entry), self.facts, entries=entries)
        ft.call_sites = ft.hw_push = True
        ft.live_slots = self.live
        try:
            ft.discover()
        except TranslateError:
            if found:
                return False
            raise
        reached = ft.primary | ft.slots
        if found and (ft.fall_out or reached & self.pool):
            return False
        self.visited |= reached
        for i in map(self.img.insn, reached):
            if i.op == 'mov.l@pc':
                self.pool.update((i.ea, i.ea + 2))
        self.starts.update(ft.leaders | ft.slots | {a + 2 for a in ft.slots})
        return True

    def words(self):
        """The even longwords its code loads from its literal pools."""
        return {self.img.u32(a) for a in self.pool if a % 4 == 0 and self.img.has(a, 4)}


ROW = re.compile(r'^\s*\{0x([0-9a-f]{8})u, (.+)\},$', re.M)  # a function in gen_saturn.py's table


def translated_rows(gen):
    """The image's functions, which the interpreter calls out to: all but the table's overlay rows (sat.h SatFn.ovl)."""
    table = gen / 'sat_table.c'
    rows = ROW.findall(table.read_text(encoding='utf-8')) if table.exists() else []
    return {int(addr, 16) for addr, rest in rows if rest.split(', ')[4:5] != ['1']}


def follow_pointers(overlays, translated):
    """Entries the lists lack: a function whose address a literal pool holds (a callback, a task, a call through a register
    whose load the translator cannot tie to it), in the file itself or in another it is in memory with. A wrong guess costs
    only its C: a block runs where the interpreter already is, and only while the words there are the ones it was made
    from. translated: addresses the port has a function for, which never reach a block."""
    added = dict.fromkeys(overlays, 0)
    more = True
    while more:
        more = False
        for source in overlays:
            for word in sorted(source.words()):
                for o in overlays:
                    beside = o is source or o.end <= source.origin or source.end <= o.origin
                    if not beside or not o.origin <= word < o.end or word & 1 or word in translated:
                        continue
                    if word in o.visited or word in o.pool or word in o.tried:
                        continue
                    o.tried.add(word)
                    if o.trace(word, o.entries | translated | {word}, found=True):
                        o.entries.add(word)
                        o.starts.add(word)
                        added[o] += 1
                        more = True
    return added


def collect(overlay, code, edges, starts):
    img, visited = overlay.img, overlay.visited
    starts.update(overlay.starts)
    ft = PortTranslator(img, min(overlay.entries), Signature.generic(min(overlay.entries)), overlay.facts, entries=overlay.entries)
    ft.call_sites = ft.hw_push = True
    ft.live_slots = overlay.live
    ft.discover()
    for pc in sorted(visited):
        i = img.insn(pc)
        key = pc, img.u16(pc)
        # Variable shifts can jump to any suffix of an unrolled shift run,
        # including the instruction just past it for a count of zero.
        if i.op in ('shll', 'shal', 'shlr', 'shar') and pc + 2 in visited and img.u16(pc + 2) == i.word:
            starts.update((pc, pc + 2, pc + 4))
        text = instruction(ft, i)
        if text is None:
            starts.add(pc + 2)
            continue
        end = i.op in BRANCHES
        code[key] = text, end
        if end or pc + 2 not in visited:
            starts.add(pc + 2)
        else:
            edges[key].add((pc + 2, img.u16(pc + 2)))


def blocks(code, edges, starts):
    # Split before any point where images with the same prefix differ.
    incoming = set()
    for (pc, _), targets in edges.items():
        # Different prefixes can converge on the same word too. Give that
        # suffix its own entry so neither predecessor loses the translation.
        if len(targets) > 1 or incoming.intersection(targets):
            starts.add(pc + 2)
        incoming.update(targets)
    done = set()
    for key in sorted(code):
        if key in done:
            continue
        body = []
        while key in code and key not in done:
            done.add(key)
            pc, op = key
            text, end = code[key]
            body.append((pc, op, text, end))
            if end or pc + 2 in starts or len(body) == 32 or len(edges[key]) != 1:
                break
            key = next(iter(edges[key]))
        yield body


def emit(body, name):
    yield f'int {name}(Ctx *x, SatCpu *c, u32 *ip) {{'
    yield '    (void)c; (void)ip;'
    for j, (pc, op, text, end) in enumerate(body):
        if j:
            yield f'    if (!sat_block_continue(x, c, ip, {pc}u, {op}u)) return ip ? K_REDISPATCH : K_NONE;'
        if text:
            yield '    ' + text
    if not end:
        yield f'    x->next = {pc + 2}u; return K_NONE;'
    yield '}'


def generate(gen, bodies):
    """Direct PC index, one alternative per distinct first instruction at an address."""
    chunks = gen / 'sat_chunks.txt'
    files = chunks.read_text().split()
    marker = gen / 'sat_blocks_gen.h'
    if marker.exists():
        raise ValueError('generate into a fresh port')
    rows, index, decl = [], {}, []
    unit = []
    def save(lines):
        name = f'txchunk_{len(files):03d}.c'
        if (gen / name).exists():
            raise ValueError(f'chunk already exists: {name}')
        files.append(name)
        (gen / name).write_text('#include "sat_blocks.h"\n' + '\n'.join(lines) + '\n')
    count = 0
    for body in bodies:
        pc, op = body[0][:2]
        index.setdefault(pc, len(rows))
        name = f'sat_b_{pc:08x}_{op:04x}'
        decl.append(f'int {name}(Ctx *, SatCpu *, u32 *);')
        rows.append(f'{{{pc}u,{op}u,{name}}},')
        unit.extend(emit(body, name))
        count += len(body)
        if len(unit) >= 4500:
            save(unit)
            unit = []
    if unit:
        save(unit)
    if not rows:
        raise ValueError('no code discovered')
    table = decl + ['const SatBlock sat_blocks[] = {'] + rows + ['{0,0,NULL}};']
    for bank in sorted({pc >> 20 for pc in index}):
        addrs = [a for a in index if a >> 20 == bank]
        lo, hi = min(addrs), max(addrs)
        table.append(f'const u32 sat_index_{bank}[] = {{')
        for p in range(lo, hi + 1, 32):
            table.append(','.join(str(index.get(a, len(rows))) for a in range(p, min(p + 32, hi + 2), 2)) + ',')
        table.append('};')
    save(table)
    header = ['extern const SatBlock sat_blocks[];', 'static SatBlockFn sat_lookup(u32 pc, u32 op) {',
              '    const SatBlock *b = NULL;']
    for bank in sorted({pc >> 20 for pc in index}):
        addrs = [a for a in index if a >> 20 == bank]
        lo, hi = min(addrs), max(addrs)
        header += [f'    extern const u32 sat_index_{bank}[];',
                   f'    if (pc - {lo}u <= {hi-lo}u) b = sat_blocks + sat_index_{bank}[(pc - {lo}u) >> 1];']
    header += ['    for (; b && b->pc == pc; ++b) if (b->op == op) return b->fn;', '    return NULL;', '}']
    marker.write_text('\n'.join(header) + '\n')
    chunks.write_text('\n'.join(files) + '\n')
    print(count, 'static instructions in', len(rows), 'blocks')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--gen', type=Path, required=True)
    parser.add_argument('--overlay', action='append', nargs=3, required=True, metavar=('IMAGE', 'BASE', 'ENTRIES'))
    parser.add_argument('--no-pointers', dest='pointers', action='store_false',
                        help='only the listed entries, without the functions their literal pools point to')
    args = parser.parse_args()
    facts = TargetFacts.from_target_json(json.loads((DP / 'targets/saturn_sh2/target.json').read_text()))
    code, edges, starts = {}, defaultdict(set), set()
    overlays = [Overlay(spec, facts) for spec in args.overlay]
    for o in overlays:
        for entry in sorted(o.entries):
            o.trace(entry, o.entries)
    listed = {o: len(o.entries) for o in overlays}
    added = follow_pointers(overlays, translated_rows(args.gen)) if args.pointers else dict.fromkeys(overlays, 0)
    for o in overlays:
        collect(o, code, edges, starts)
        print(o.name, listed[o], 'entries,', added[o], 'more held as pointers,', len(o.visited), 'instruction addresses')
    generate(args.gen, blocks(code, edges, starts))


if __name__ == '__main__':
    main()
