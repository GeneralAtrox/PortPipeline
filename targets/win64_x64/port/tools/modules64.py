"""Lay out PE modules before decoding. Keep metadata in module-relative RVAs."""
from winx64.pe import SparseImage
from image64 import read_image, Relocated
from imports64 import resolve, uses_dx12
from guest64 import forward, follow


def dependencies(paths, directory, cache=None):
    """Discover guest edges including DLLs reached solely through forwarded exports."""
    files = {p.name.lower():p for p in directory.glob('*.dll')}
    queue = list(paths)
    exports = {}
    imports = []
    # A single unknown import selects a whole DLL. Revisit earlier service matches
    # after adding images so their guest export chains take precedence as well.
    while True:
        for path in queue[len(exports):]:
            key = path.name.lower()
            if key in exports:
                raise ValueError(f'duplicate module {key}')
            p = read_image(path)
            exports[key] = p
            if cache is not None:
                cache[path] = p
            imports.extend(p.imports+p.delay)
        needed = {}
        dx12 = uses_dx12(follow(exports,d,n)[:2] for d,n,_ in imports)
        for dll, symbol, _ in imports:
            dll, symbol, _ = follow(exports, dll, symbol)
            key = dll.lower()
            if key in exports or key not in files:
                continue
            try:
                resolve(dll,symbol,dx12=dx12)
            except ValueError:
                needed[key] = files[key]
        if not needed:
            return queue
        if len(queue)+len(needed)>32:
            raise ValueError('module limit')
        queue.extend(needed.values())


def rebase(pe,base):
    if pe.base != base:
        pe.buf = Relocated(pe,base) if isinstance(pe.buf,SparseImage) else bytes(pe.relocated(base))
        pe.code = [(lo-pe.base+base, hi-pe.base+base) for lo,hi in pe.code]
        pe.base = base


def layout(paths, audit, roots=(), directory=None):
    cache = {}
    if directory:
        paths = dependencies(paths,directory,cache)
    modules = {}
    for path in paths:
        name = path.name.lower()
        stem = name.translate(str.maketrans('','',' .-_'))
        if name in modules or not name.isascii() or not stem.isalnum():
            raise ValueError(f'invalid or duplicate module {name}')
        pe = cache.pop(path,None) or read_image(path)
        pe.preferred = pe.base
        pe.tls_src = pe.word(pe.dirs[9][0],'Q')-pe.base if pe.tls and pe.tls[0] else 0
        modules[name] = pe
    first = next(iter(modules))
    order, visited = [], set()

    effective = {}
    edges = {name:[] for name in modules}
    for name, pe in modules.items():
        for dll,n,_ in pe.imports+pe.delay:
            resolved = effective.setdefault((dll,n),follow(modules,dll,n))
            end,_,chain = resolved
            parent = name
            for child in [k for k,_ in chain]+[end.lower()]:
                if child in modules and child not in edges[parent]:
                    edges[parent].append(child)
                parent = child

    def visit(name):
        if name in visited:
            return
        visited.add(name)
        for child in edges[name]:
            visit(child)
        order.append(name)

    for root in roots:
        visit(root.name.lower())
    visit(first)
    if len(order) != len(modules) or len(order)>32:
        raise ValueError('unused DLL or module limit')
    start = modules[first].base
    if len(order)>1:
        start = 0x140000000 if modules[first].relocs else start
    base = start
    for name, pe in modules.items():
        pe.offset = base-start
        rebase(pe,base)
        base = (base+len(pe.buf)+65535) & ~65535
    if base-start > 2<<30 or base>0x40000000000:
        raise ValueError('image span')
    gl = any(n=='SDL_GL_GetProcAddress' for _,n,_ in effective.values())
    dx12 = uses_dx12((d,n) for d,n,_ in effective.values())
    slots = []
    for name, pe in modules.items():
        delays = {r for _,_,r in pe.delay}
        for dll,n,r in pe.imports+pe.delay:
            original = dll,n
            dll,n,chain = effective[original]
            slot = dict(module=name,dll=dll,name=n,rva=pe.offset+r)
            if r in delays:
                slot['delay'] = True
            if chain:
                slot['original'] = original
                slot['forwarded_from'] = chain
            try:
                slot['pack'] = resolve(dll,n,gl,dx12,guests=modules)
            except ValueError:
                if not audit or dll.lower() in modules:
                    raise
                slot['pack'] = 'unresolved'
            if slot['pack']=='guest':
                guest = modules[dll.lower()]
                target = guest.exports[n]
                slot.update(target=guest.offset+target,
                            kind='code' if guest.executable(guest.base+target) else 'data')
            slots.append(slot)
    return modules, order, slots


def export_records(modules, slots):
    """Independent EAT evidence for each imported export, including every hop."""
    wanted = {name:set() for name in modules}
    for slot in slots:
        for name,symbol in slot.get('forwarded_from',()):
            wanted[name].add(symbol)
        if slot['pack']=='guest':
            wanted[slot['dll'].lower()].add(slot['name'])
    records = {}
    for name,pe in modules.items():
        rows = []
        for symbol in sorted(wanted[name],key=lambda x:(isinstance(x,str),x)):
            r = pe.exports[symbol]
            if isinstance(r,str):
                rows.append([symbol,'forward',r])
            else:
                pe.span(r,1)
                rows.append([symbol,'code' if pe.executable(pe.base+r) else 'data',r])
        records[name] = rows
    return records


def metadata(modules, order, slots, dynamic=()):
    # Tag guest forwarders above all possible module RVAs. A service alias uses
    # the exact same import token as its statically bound caller.
    services = {(s['dll'].lower(),s['name']):j for j,s in enumerate(
        s for s in slots if s['pack']!='guest')}
    late = {(s['dll'],s['name']):j for j,s in enumerate(dynamic)}
    lines = []
    handler_counts = []
    for j,name in enumerate(order):
        p = modules[name]
        # Tag validated FH3 handler-data offsets outside the image RVA range.
        fh = p.fh4 + sorted({p.handler_data[a] | 0x80000000 for a,h in p.handlers.items()
                             if h.kind=='fh3'})
        handler_counts.append(len(fh))
        lines.append(f'static const u32 fh{j}[]={{')
        lines.extend(','.join(map(str,fh[i:i+12]))+',' for i in range(0,len(fh),12))
        lines.append('0};')
        lines.append(f'static const u32 cb{j}[]={{'+''.join(f'{a},' for a in p.callbacks)+'0};')
        lines.append(f'static const WExport ex{j}[]={{')
        for symbol,r in p.exports.items():
            if not isinstance(r,int):
                dll,n,_ = follow(modules,name,symbol)
                key = dll.lower()
                if key in modules:
                    r = (1<<32) + modules[key].offset + modules[key].exports[n]
                elif (key,n) in services:
                    r = 0x80000000 + services[key,n]
                elif (key,n) in late:
                    r = 0xc0000000 + late[key,n]
                else:
                    continue
            if isinstance(symbol,str):
                if '"' in symbol or '\\' in symbol or not symbol.isprintable():
                    raise ValueError('invalid export name')
                lines.append(f'{{"{symbol}",0,{r}}},')
            else:
                lines.append(f'{{NULL,{symbol},{r}}},')
        lines.append('{NULL,0,0}};')
    lines.append('static const WModule modules[]={')
    for j,name in enumerate(order):
        p = modules[name]
        tls,zero,index = p.tls or (b'',0,0)
        src = p.tls_src
        r,n = p.dirs[3]
        lines.append(f'{{"{name}",{p.offset},{len(p.buf)},{p.entry},{r},{n//12},'
                     f'{src},{len(tls)},{zero},{index},cb{j},ex{j},fh{j},{handler_counts[j]}}},')
    lines += ['};','static const WBinding bindings[]={']
    lines += [f'{{{s["rva"]},{s["target"]}}},' for s in slots if s['pack']=='guest']
    return lines+['{0,0}};']
