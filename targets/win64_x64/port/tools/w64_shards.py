"""Pack restartable parts without changing their entry PCs or calling convention."""
from zlib import crc32

ENTRY_COUNT = 32768
RELOC_COUNT = 65536


def dense(lines):
    """Only whitespace changes. Keep preprocessor and comment boundaries intact."""
    packed = []
    for j in range(0,len(lines),6):
        group = lines[j:j+6]
        line = ' '.join(group)
        if len(line)>2048 or '#' in line or '//' in line or '\\' in line:
            packed.extend(group)
        else:
            packed.append(line)
    return packed


class Shards:
    """Stable symbol-based cuts for small edits, with hard space and line limits."""

    def __init__(self, emit, rows):
        self.emit, self.rows = emit, rows
        self.targets = {}
        self.pending = []
        self.named = set()
        self.size = 0

    def add(self, symbol, lines, found):
        body = dense(lines)
        size = sum(map(len,body))+2*len(body)+96*len(found)
        if len(body)>398:
            body = self.rows(f'body_{symbol}',body)
        if (len(self.pending)+len(body)>398 or self.size+size>112*1024
                or crc32(symbol.encode())%128==0):
            self.flush()
        if not self.pending:
            self.name = symbol
        self.pending.extend(body)
        self.named.update(found)
        self.size += size

    def flush(self):
        if not self.pending:
            return
        header = ['#include "w64.h"']
        if self.named:
            header.append(f'#include "next_{self.name}.inc"')
            self.targets[self.name] = sorted(self.named)
            self.named.clear()
        self.emit(f'unit_{self.name}.c',header+self.pending)
        self.pending.clear()
        self.size = 0


def packed(values, width=16):
    return [''.join(values[j:j+width]) for j in range(0,len(values),width)]


def dispatch(table, cacheable, emit, rows):
    """One sorted address space. Avoid a single million-initializer compiler AST."""
    keys = sorted(table)
    split = len(keys)>ENTRY_COUNT
    directory, declarations = [], []
    for start in range(0,len(keys),ENTRY_COUNT):
        group = keys[start:start+ENTRY_COUNT]
        symbols = sorted({table[pc] for pc in group})
        tag = f'_{start//ENTRY_COUNT:05d}' if split else ''
        storage = '' if split else 'static '
        body = [
            *rows('decl'+tag,packed([f'X64_PART x64_{x}(X64Cpu*);' for x in symbols])),
            f'{storage}const WEntry code{tag}[]={{',
            *rows('entry'+tag,packed([f'{{0x{pc:x}ull,x64_{table[pc]}}},' for pc in group])),
            f'}}; {storage}const u8 eligible{tag}[]={{',
            *rows('eligible'+tag,packed(['1,' if pc in cacheable else '0,' for pc in group],128)),
            '};']
        if not split:
            return body,'code','eligible','NULL'
        emit(f'entries{tag}.c',['#include "w64.h"',*body])
        declarations.append(f'extern const WEntry code{tag}[]; extern const u8 eligible{tag}[];')
        directory.append(f'{{code{tag},eligible{tag}}},')
    return [f'_Static_assert(W_ENTRY_COUNT=={ENTRY_COUNT},"entry page");',
            *rows('pages',declarations),'static const WPage pages[]={',
            *rows('directory',directory),'};'],'NULL','NULL','pages'


def relocations(values, emit, rows):
    if len(values)<=RELOC_COUNT:
        return ['static const u32 relocs[]={',*rows('rel',packed([f'{v},' for v in values],64)),
                '0};'],'relocs','NULL'
    names = []
    for j in range(0,len(values),RELOC_COUNT):
        name = f'reloc_{j//RELOC_COUNT:05d}'
        names.append(name)
        emit(name+'.c',['#include "w64.h"',f'const u32 {name}[]={{',
                        *rows(name,packed([f'{v},' for v in values[j:j+RELOC_COUNT]],64)),'};'])
    return [f'_Static_assert(W_RELOC_COUNT=={RELOC_COUNT},"relocation page");',
            *rows('rel_decl',[f'extern const u32 {n}[];' for n in names]),
            'static const u32 *const reloc_pages[]={',
            *rows('rel_pages',[n+',' for n in names]),'};'],'NULL','reloc_pages'
