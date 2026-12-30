"""Build a guest image and restartable C from PE bytes. No Windows loader."""
from pathlib import Path
import argparse
from collections import Counter
from concurrent.futures import ProcessPoolExecutor
from contextlib import nullcontext
import json
import os
import sys
from w64_shards import Shards, dispatch, relocations

TARGET = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(TARGET/'translator'), str(TARGET.parent/'x64_core/translator')]
from image64 import write_image
from w64_cache import walks
from w64_lift import Permissions, translate_module
from w64_parts import chunks, partitions, faultable
from contracts64 import lookups
from imports64 import service_symbol, entry
from modules64 import layout, metadata, export_records


def service_name(slot):
    name = service_symbol(slot['dll'], slot['name'])
    if isinstance(name, int):
        return slot['dll'].lower().removesuffix('.dll') + '#' + str(name)
    return name


def generate(path, out, dlls=(), audit=False, guest_dir=None, arena_mib=None, *, desktop=False,
             jobs=None, cache_dir=None):
    jobs = int(os.getenv('W64_GEN_JOBS','1')) if jobs is None else jobs
    if jobs < 1:
        raise ValueError('jobs must be positive')
    if arena_mib is None:
        arena_mib = {'factorio.exe': 2048, 'witcher3.exe': 4096}.get(path.name.lower(), 768)
    if type(arena_mib) is not int or not 16 <= arena_mib <= 4096:
        raise ValueError('arena size must be 16..4096 MiB')
    # Address space for games whose allocator reserves tens of GiB at startup.
    space_gib = {'witcher3.exe': 128}.get(path.name.lower(), 0)
    paths=[path,*dlls]
    modules,order,slots = layout(paths,audit,roots=dlls,directory=guest_dir)
    main = next(iter(modules.values()))
    out.mkdir(parents=True,exist_ok=True)
    if list(out.glob('*.c')):
        raise ValueError('use an empty generation directory')
    table,required,stats = {},set(),[]
    units = []
    symbols = set()
    header = '#include "w64.h"'

    def emit(name, lines):
        if len(lines)>400:
            raise ValueError(f'oversized unit {name}')
        (out/name).write_text('\n'.join(lines)+'\n',encoding='ascii')
        units.append(name)

    # Segmented includes keep declarations and initializers bounded too.
    def rows(name, values):
        includes = []
        for j in range(0,len(values),380):
            file = f'{name}_{j}.inc'
            (out/file).write_text('\n'.join(values[j:j+380])+'\n',encoding='ascii')
            includes.append(f'#include "{file}"')
        if len(includes)>380:
            links=[]
            for j in range(0,len(includes),380):
                part=f'{name}_list{j}.inc'
                (out/part).write_text('\n'.join(includes[j:j+380])+'\n',encoding='ascii')
                links.append(f'#include "{part}"')
            return links
        if len(includes)>32:
            (out/f'{name}.inc').write_text('\n'.join(includes)+'\n',encoding='ascii')
            return [f'#include "{name}.inc"']
        return includes

    shards = Shards(emit,rows)
    static = None if os.getenv('W64_REGISTER_FRAMES','on')=='off' else Permissions(modules,main.base)
    cacheable,traffic = set(),Counter()

    def emit_function(start, result):
        if result is None:
            shards.flush()
            return
        evidence, counts, parts = result
        traffic.update(counts)
        for entries, lines, found in parts:
            # Multiple leaf thunks may branch backwards into the same tail.
            # Their sorted first PC is shared, but their entry switches differ.
            symbol=f'{entries[0]:x}'
            if symbol in symbols:
                if all(pc in table for pc in entries):
                    continue
                symbol+=f'_{start:x}'
                if symbol in symbols and evidence=='fragment':
                    # A second wave can extend the same part again.
                    symbol+=f'_{next(pc for pc in entries if pc not in table):x}'
                lines[0]=lines[0].replace(f'x64_{entries[0]:x}(',f'x64_{symbol}(')
            if symbol in symbols:
                raise ValueError('duplicate translated symbol')
            symbols.add(symbol)
            shards.add(symbol,lines,found)
            for pc in entries:
                table.setdefault(pc,symbol)

    workers = ProcessPoolExecutor(jobs) if jobs>1 else nullcontext()
    with workers as pool, walks(modules, pool, cache_dir) as (pending, core):
        for name,p in modules.items():
            p.fh4 = sorted({p.handler_data[a] for a,h in p.handlers.items() if h.kind=='fh4'})
            result, needed, graph = translate_module(
                p, pending[name], core, cache_dir, pool, jobs, static, emit_function)
            required.update(needed)
            for pc in graph:
                if table.get(pc)!=f'{pc:x}':
                    raise ValueError(f'changed direct target {pc:x}')
            cacheable.update(graph)
            shards.flush()
            stats.append(dict(name=name,sha256=p.digest,base=p.base,preferred=p.preferred,
                              length=len(p.buf),**result,units_end=len(units),
                              relocs=len(p.relocs),callbacks=p.callbacks,fh4=len(p.fh4)))
            print(name,stats[-1],flush=True)
    required.update(main.base+s['target'] for s in slots if s.get('kind')=='code')
    missing = required.difference(table)
    if missing:
        raise ValueError(f'{len(missing)} missing dispatch entries: {sorted(map(hex,missing))[:12]}')
    shards.flush()
    for name,pcs in shards.targets.items():
        lines = [text for pc in pcs for text in (
            [f'X64_PART x64_{table[pc]}(X64Cpu*);',f'#define T_{pc:x} x64_{table[pc]}']
            if pc in table else [f'#define T_{pc:x} NULL'])]
        if len(lines)>400:
            lines = rows(f'links_{name}',lines)
        (out/f'next_{name}.inc').write_text('\n'.join(lines)+'\n',encoding='ascii')
    size,spans,digest = write_image(out/'image.bin',modules)
    relocs,sections = [],[]
    for p in modules.values():
        relocs.extend(p.offset+r for r in p.relocs)
        if p.offset or p.head>4096:
            end = max(p.head,min(4096,p.sections[0].start))
            sections.append(f'{{{p.offset},{p.offset+end},0x40000000u}},')
        sections.extend(f'{{{p.offset+s.start},{p.offset+s.end},{s.flags}u}},' for s in p.sections)
    iat = []
    for s in slots:
        if s['pack']=='guest':
            continue
        fn = 'NULL' if s['pack']=='unresolved' else 'w_'+entry(s)
        iat.append(f'{{{s["rva"]},"{service_name(s)}",{fn}}},')
    dynamic=lookups(modules,desktop)
    span_rows = [f'{{{r},{n}}},' for r,n in spans]
    late=[f'{{"{s["dll"]}","{service_name(s)}",w_{entry(s)}}},' for s in dynamic]
    code_rows,code,eligible,pages = dispatch(table,cacheable,emit,rows)
    rel_rows,rel,rel_pages = relocations(relocs,emit,rows)
    emit('program.c', [header,
        'static const WSpan spans[]={',*rows('spans',span_rows),'{0,0}};',
        'static const WDynamic late[]={',*rows('late',late),'{NULL,NULL,NULL}};',
        *code_rows, 'static const WImport imports[]={', *rows('iat',iat),
        '{0,NULL,NULL}};', *rel_rows, 'static const WSection sections[]={',*rows('sec',sections),'};',
        *rows('module',metadata(modules,order,slots,dynamic)),
        '#ifndef W64_ARENA_MIB', f'#define W64_ARENA_MIB {arena_mib}', '#endif',
        '#ifndef W64_SPACE_GIB', f'#define W64_SPACE_GIB {space_gib}', '#endif',
        'const WProgram program={',
        f'"{digest}",{main.base}ull,{size},{main.entry},{code},{len(table)},imports,{len(iat)},',
        f'{rel},{len(relocs)},sections,{len(sections)},modules,{len(order)},bindings,late,W64_ARENA_MIB,{eligible},spans,{pages},{rel_pages},W64_SPACE_GIB}};'])
    total=sum(m['functions'] for m in stats)
    meta = dict(image_spans=spans,guest_exports=export_records(modules,slots),
                calls=dict(traffic),arena_mib=arena_mib,space_gib=space_gib,sha256=digest,functions=total,entries=len(table),modules=stats,
                hook_count=0,addons='off',refused=0,imports=slots,dynamic=dynamic,units=units,
                unresolved=sum(s['pack']=='unresolved' for s in slots))
    (out/'port.json').write_text(json.dumps(meta,indent=2))
    print(f'{total} functions, {len(table)} entries, {len(units)} units, {len(slots)} imports')
    return meta


if __name__=='__main__':
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument('image',type=Path)
    cli.add_argument('out',type=Path)
    cli.add_argument('--addons', choices=['off'], default='off')
    cli.add_argument('--guest-dir',type=Path,help='supplemental PE dependencies to translate, never loaded')
    cli.add_argument('--dll',action='append',type=Path,default=[])
    cli.add_argument('--audit',action='store_true',help='emit diagnostics even with unbound imports, cannot build')
    cli.add_argument('--desktop-probes',action='store_true',help='include late desktop and multimedia APIs')
    cli.add_argument('--arena-mib',type=int,help='virtual guest arena in MiB (16..4096)')
    cli.add_argument('--jobs',type=int,help='parallel workers (W64_GEN_JOBS, default 1)')
    group = cli.add_mutually_exclusive_group()
    group.add_argument('--cache-dir',type=Path,help='persist walks and lifted functions (or W64_GEN_CACHE)')
    group.add_argument('--no-cache',action='store_true',help='bypass both persistent caches')
    args = cli.parse_args()
    cache = None if args.no_cache else args.cache_dir or os.getenv('W64_GEN_CACHE')
    generate(args.image,args.out,args.dll,args.audit,args.guest_dir,args.arena_mib,desktop=args.desktop_probes,
             jobs=args.jobs,cache_dir=cache)
