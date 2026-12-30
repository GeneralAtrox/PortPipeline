"""Select import packs and link the translated program with the shared desktop host."""
import argparse
import os
import json
from pathlib import Path
import shutil
import subprocess
import sys

from imports64 import resolve, uses_dx12, entry, UNITS

PORT = Path(__file__).resolve().parents[1]
ROOT = PORT.parents[2]
BASE = ROOT/'port/base'
RUNTIME = PORT/'runtime'
CPU = ROOT/'targets/x64_core/runtime'
SHARED = ROOT/'targets/x86_core/runtime'
KERNELS = [SHARED/f'xb_x87{x}.c' for x in ('','_num','_conv','_trans')]
# Host allocations then stay far below the guest's fixed addresses.
IDENTITY = ['/HIGHENTROPYVA:NO']
INCLUDES = [CPU,RUNTIME/'core',BASE]
# The host's name for a game that shares its renderer with an earlier stage.
TITLES = {'vampiresurvivors.exe': 'VAMPIRE_SURVIVORS', 'zemeroth.exe': 'ZEMEROTH', 'teeworlds.exe': 'TEEWORLDS'}
# Single-file extensions live with the subsystem they extend. They remain
# independent manifest choices even when core or GDI is already linked.
FOLDERS = {
    'drawing': 'gdi', 'dialogs': 'gdi', 'peripherals': 'input', 'joysticks': 'sdl2',
    'address_ex': 'net', 'socket_ex': 'net', 'spatial': 'audio', 'effects': 'audio',
    'diagnostics': 'd3d11', 'interop': 'd3d11', 'debug_layer': 'd3d12',
}
# API-set aliases targeting a whole pack must not turn its main source
# into a gated unit. Explicit subfolder overrides are individual files.
OPTIONAL = {RUNTIME/FOLDERS.get(unit, 'core')/(unit+'.c'): pack
            for pack, unit in UNITS.values() if pack != 'core' and (unit != pack or unit in FOLDERS)}
EXTENSIONS = {
    **OPTIONAL,
    RUNTIME/'core/fh4.c': 'eh',
    RUNTIME/'core/system.c': 'winapi',
    RUNTIME/'gdi/window.c': 'ui',
    RUNTIME/'gdi/image.c': 'ui',
    RUNTIME/'core/platform.c': 'platform',
    RUNTIME/'audio/optional.c': 'codecs',
    RUNTIME/'audio/midi.c': 'winmm',
    RUNTIME/'audio/voices.c': 'xaudio2',
    RUNTIME/'net/http.c': 'offline',
    RUNTIME/'d3d12/features.c': 'vendor',
}


def extension_flags(batches):
    # W64_IDENTITY is reserved for the direct guest address mapping.
    names = {'effects': 'EFFECTS', 'diagnostics': 'DIAGNOSTICS',
             'winrt': 'WINRT', 'debug_info': 'DEBUG_INFO', 'joysticks': 'JOYSTICKS',
             'peripherals': 'PERIPHERALS', 'address_ex': 'ADDRESS_EX', 'socket_ex': 'SOCKET_EX',
             'identity': 'TOKEN_SERVICES', 'process_info': 'PROCESS_INFO', 'automation': 'AUTOMATION',
             'providers': 'PROVIDERS', 'calendar': 'CALENDAR', 'drawing': 'DRAWING', 'dialogs': 'DIALOGS'}
    crt = ['/DW64_UCRT'] if batches.get('ucrt') else []
    from optin64 import PACKS, SERVICES
    if any(batches.get(pack) for pack in set(SERVICES.values())):
        crt.extend(['/DW64_SDK', '/DW64_OFFLINE_SDK'])
    elif any(src.parent.name == pack for pack in set(PACKS.values()) for src in batches.get(pack, ())):
        crt.append('/DW64_SDK')
    if batches.get('media_foundation'):
        crt.append('/DW64_MF')
    return crt + ['/DW64_'+names[path.stem] for path, pack in OPTIONAL.items()
            if path.stem in names and path in batches.get(pack, ())]


def arena_mib(info):
    size=info.get('arena_mib',768)
    if type(size) is not int or not 16 <= size <= 4096:
        raise ValueError('arena size must be 16..4096 MiB')
    return size


def verify_spans(gen, info, modules, first):
    spans = info.get('image_spans')
    if spans is None:
        return
    size = max(m['base']+m['length']-first for m in modules.values())
    if not 0<size<=2<<30 or bool(spans)!=(size>512<<20):
        raise ValueError('invalid image layout')
    last = packed = 0
    for r,n in spans:
        if type(r) is not int or type(n) is not int or r<last or n<=0 or r+n>size:
            raise ValueError('invalid image span')
        last = r+n
        packed += n
    if (gen/'image.bin').stat().st_size!=(packed if spans else size):
        raise ValueError('wrong image.bin size')


def verify_bindings(info, modules, first):
    exports = {(dll,symbol):(kind,target) for dll,rows in info.get('guest_exports',{}).items()
               for symbol,kind,target in rows}
    for slot in info['imports']+info.get('dynamic',[]):
        key = slot['dll'].lower(), slot['name']
        chain = slot.get('forwarded_from',[])
        if bool(chain)!=('original' in slot):
            raise ValueError(slot)
        if chain:
            from guest64 import forward
            dll,symbol = slot['original']
            for hop in chain:
                if [dll.lower(),symbol]!=list(hop):
                    raise ValueError(slot)
                kind,raw = exports.get(tuple(hop),(None,None))
                if kind!='forward':
                    raise ValueError(slot)
                dll,symbol = forward(raw)
            if (dll.lower(),symbol)!=key:
                raise ValueError(slot)
        if slot['pack']!='guest':
            if key[0] in modules:
                raise ValueError(slot)
            continue
        mod = modules.get(key[0])
        kind,rva = exports.get(key,(None,None))
        if (not mod or kind not in ('code','data') or kind!=slot.get('kind') or
                type(rva) is not int or not 0<rva<mod['length'] or
                mod['base']+rva!=first+slot.get('target',-1)):
            raise ValueError(slot)


def static_plan(paths, out, directory=None, *, desktop=False):
    """Plan explicitly supplied roots and their IAT closure without translating code."""
    translator = str(PORT.parent/'translator')
    if translator not in sys.path:
        sys.path.insert(0,translator)
    from contracts64 import lookups
    from modules64 import layout, export_records
    modules,order,slots = layout(paths,True,roots=paths[1:],directory=directory)
    stats = [dict(name=name,sha256=p.digest,base=p.base,preferred=p.preferred,length=len(p.buf),
                  fh4=sum(h.kind=='fh4' for h in p.handlers.values())) for name,p in modules.items()]
    info = dict(modules=stats,imports=slots,dynamic=lookups(modules,desktop),init_order=order,
                guest_exports=export_records(modules,slots),units=[],plan_only=True,
                hook_count=0,addons='off',refused=0,unresolved=sum(s['pack']=='unresolved' for s in slots))
    out.mkdir(parents=True,exist_ok=True)
    (out/'port.json').write_text(json.dumps(info,indent=2))
    batches,_ = plan(out,out/'plan.exe')
    return info,batches


def sources(gen):
    info = json.loads((gen/'port.json').read_text())
    arena_mib(info)
    if info['hook_count'] or info['addons']!='off' or info['refused']:
        raise ValueError('expected closed, zero-hook program')
    modules = {m['name']:m for m in info.get('modules',())}
    first = info.get('modules',[{}])[0].get('base',0)
    verify_spans(gen,info,modules,first)
    verify_bindings(info,modules,first)
    dx12 = uses_dx12((s['dll'],s['name']) for s in info['imports'])
    packs = {'core'}
    gl = any(s['name']=='SDL_GL_GetProcAddress' for s in info['imports'])
    if any(m.get('fh4') for m in modules.values()):
        packs.add('eh')
    for slot in info['imports']+info.get('dynamic',[]):
        if slot['pack']=='guest':
            continue
        if slot['pack']=='unresolved' and info.get('unresolved'):
            continue
        pack = resolve(slot['dll'],slot['name'],gl,dx12)
        if pack!=slot['pack']:
            raise ValueError(slot)
        packs.add(pack)
    print('Packs:',*sorted(packs))
    selected = {entry(s) for s in info['imports']+info.get('dynamic', []) if s['pack'] != 'guest'}
    # An unavailable interop or debug interface needs no renderer. Keep the
    # diagnostic unit under its owner without pulling in a second WARP bridge.
    def required(src):
        if src.parent.name == 'diagnostics':
            return 'profiling' in selected
        if src in OPTIONAL:
            return src.stem in selected
        owner = EXTENSIONS.get(src, src.parent.name)
        return owner not in ('d3d11', 'd3d12') or owner in selected
    return [src for src in pack_sources(packs) if required(src)]


def pack_sources(packs):
    """Use the same source boundaries for fixtures and for desktop plans."""
    return [src for src in sorted(RUNTIME.glob('*/*.c'))
            if EXTENSIONS.get(src,src.parent.name) in packs]


def groups(gen):
    by_pack = {}
    for src in sources(gen):
        by_pack.setdefault(EXTENSIONS.get(src,src.parent.name),[]).append(src)
    if 'vulkan' in by_pack:
        by_pack['vulkan'] = [s for s in by_pack['vulkan'] if s.name!='headless.c']
    base = sorted(BASE.glob('*.c'))+sorted(BASE.glob('*.cpp'))+sorted(BASE.glob('third_party/*.cpp'))
    units = [gen/unit for unit in json.loads((gen/'port.json').read_text())['units']]
    return {'base':base, **by_pack, 'w64':KERNELS+units}


def plan(gen,exe):
    batches = groups(gen)
    exe.parent.mkdir(parents=True,exist_ok=True)
    objects = [exe.parent/f'obj_{name}'/(s.stem+'.obj') for name,src in batches.items() for s in src]
    return batches,link_plan(exe,objects)


def link_plan(exe,objects,response="link.rsp"):
    if len(set(objects))!=len(objects):
        raise ValueError('duplicate object path')
    args = ['/nologo',f'/Fe{exe}',*map(str,objects)]
    (exe.parent/response).write_text('\n'.join(f'"{a}"' if ' ' in a else a for a in args),encoding='utf-8')
    return args


def clang_plan(batches,exe,bundle):
    """Use the actual include closure and object names even on a compiler-free dry run."""
    import w64_compile as cc
    units = batches['w64'][len(KERNELS):]
    work = cc.bundles(units,exe.parent/'bundles',bundle)
    generated = len(work)
    work.extend((p,()) for p in KERNELS)
    work.extend((p,tuple(cc.included(p)) if name=='ucrt' else ())
                for name in batches if name not in ('base','w64') for p in batches[name])
    objects = [exe.parent/'obj_base'/(p.stem+'.obj') for p in batches['base']]
    objects.extend(exe.parent/'obj_clang'/cc.target(src) for src,_ in work)
    print(f'{len(units)} generated C files, {generated} generated / {len(work)} total cold clang-cl invocations')
    # Launchers check selected pack directories in the original link.rsp.
    return work,link_plan(exe,objects,"clang-link.rsp")


def thin_link(tool,env,exe,objects,libs,jobs):
    """Use lld directly. The shared desktop host can remain ordinary COFF."""
    linker = tool.with_name('lld-link.exe')
    if jobs<1 or not linker.is_file():
        raise ValueError('ThinLTO requires a positive job count and lld-link beside clang-cl')
    args = ['/nologo','/WX',*IDENTITY,f'/out:{exe}',f'/threads:{jobs}',
            f'/opt:lldltojobs={jobs}',*map(str,objects),*libs]
    rsp = exe.parent/'link.rsp'
    rsp.write_text('\n'.join(f'"{a}"' for a in args),encoding='utf-8')
    subprocess.run([str(linker),'@'+str(rsp)],env=env,timeout=1800,check=True)


def build(gen,exe,sdl,sdk=None,plan_only=False,compiler='msvc',jobs=2,bundle=16,extra=(),thin_lto=False):
    if thin_lto:
        compiler='clang-cl'
        extra=[*extra,'-flto=thin']
    batches,link = plan(gen,exe)
    info = json.loads((gen/'port.json').read_text())
    if info.get('plan_only') and not plan_only:
        raise ValueError('static import plan has no translated program')
    if info.get('unresolved'):
        if not plan_only:
            raise ValueError('unresolved guest imports, diagnostic plan only')
        print('Diagnostic plan only: unresolved guest imports')
    if compiler=='clang-cl' and not info.get('plan_only'):
        work,link = clang_plan(batches,exe,bundle)
    if plan_only:
        return
    sys.path.insert(0,str(ROOT/'port/tools'))
    from build_native import build_saturn as sc, cl_step, vcvars64
    vc = vcvars64()
    sdl = sdl or sc.sdl3(exe,'x64-windows')
    speed = [f for f in sc.FLAGS if f!='/O1']+['/O2']
    strict = speed+['/DW64_PORT','/DW64_IDENTITY','/std:c11','/arch:AVX2','/DWIN32_LEAN_AND_MEAN']
    size=arena_mib(json.loads((gen/'port.json').read_text()))
    strict.append(f'/DW64_ARENA_MIB={size}')
    title = TITLES.get(info['modules'][0]['name']) if info.get('modules') else None
    if title:
        strict.append('/DW64_'+title)
    loose = [f for f in sc.FLAGS if f not in ('/W4','/WX')]+sc.CXX_FLAGS+['/W3']
    loose.append('/DPORT_KEYS=\\"\\"')  # A PC game reads the keyboard itself; no key starts as a pad button.
    libs = [str(sdl/'lib/SDL3.lib'),*sc.KITLIBS]
    inc = list(INCLUDES)
    strict.extend(extension_flags(batches))
    for service in ('ucrt', 'media_foundation'):
        if service in batches:
            inc.append(RUNTIME/service)
    if RUNTIME/'core/pipes.c' in batches.get('winapi', ()):
        strict.append('/DW64_PIPES')
    if RUNTIME/'input/controllers.c' in batches.get('input', ()):
        strict.append('/DW64_CONTROLLERS')
    if 'eh' in batches:
        strict.append('/DW64_FH4')
    if RUNTIME/'d3d12/device.c' in batches.get('d3d12', ()):
        strict.append('/DW64_D3D12')
        libs.append('d3d12.lib')
    if 'platform' in batches:
        libs.append('normaliz.lib')
    if RUNTIME/'d3d11/device.c' in batches.get('d3d11', ()):
        strict.append('/DW64_D3D11')
    if 'opengl' in batches:
        import gl_codegen
        gl_codegen.generate(exe.parent/'gl')
        inc.append(exe.parent/'gl')
        libs.append('opengl32.lib')
        strict.append('/DW64_GL')
    if 'vulkan' in batches:
        import vk_codegen
        sdk = sdk or Path(os.environ.get('VULKAN_SDK',''))
        xml = next((sdk/p for p in ('share/vulkan/registry/vk.xml','registry/vk.xml')
                    if (sdk/p).is_file()),None)
        if not xml or not (sdk/'Lib/vulkan-1.lib').is_file():
            raise ValueError('supply a Win64 Vulkan SDK with vk.xml and vulkan-1.lib')
        vk_codegen.generate(xml,exe.parent/'vk')
        inc.extend([sdk/'Include',exe.parent/'vk'])
        strict.append('/DW64_ICD')
        libs.append(str(sdk/'Lib/vulkan-1.lib'))
    objects = []
    if compiler=='clang-cl':
        import w64_compile as cc
        env = cc.environment(vc)
        tool = cc.clang(env)
        flags = [f for f in strict if f!='/nologo']+['/nologo','/clang:-maes','/clang:-mpclmul',*extra]
        objects = cc.compile_all(tool,env,work,exe.parent/'obj_clang',flags,[*inc,SHARED],jobs)
        batches = {'base':batches['base']}
    for name,src in batches.items():
        obj = exe.parent/f'obj_{name}'
        if objects and all((obj/(p.stem+'.obj')).is_file() for p in src):
            continue  # The unchanged console-free host, built once per output folder.
        obj.mkdir(exist_ok=True)
        dirs = [BASE,sdl/'include'] if name=='base' else inc
        flags = loose if name=='base' else strict
        common = flags+[f'/MP{jobs}','/c',f'/Fo{obj}/']+[f'/I{x}' for x in dirs]
        for j in range(0,len(src),512):
            args=common+list(map(str,src[j:j+512]))
            ok,log=cl_step(vc,f'{name}_{j}',args,exe.parent,1800)
            if not ok:
                raise RuntimeError('\n'.join(log))
    if thin_lto:
        thin_link(tool,env,exe,link[2:],libs,jobs)
    else:
        ok,log = cl_step(vc,'link',link,exe.parent,240,['/link','/WX',*IDENTITY,*libs])
        if not ok:
            raise RuntimeError('\n'.join(log))
    shutil.copy2(sdl/'bin/SDL3.dll',exe.parent/'SDL3.dll')
    shutil.copy2(gen/'image.bin',exe.parent/'image.bin')


if __name__=='__main__':
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument('gen',type=Path)
    cli.add_argument('--exe',type=Path,required=True)
    cli.add_argument('--sdl',type=Path)
    cli.add_argument('--sdk',type=Path)
    cli.add_argument('--plan-only',action='store_true')
    cli.add_argument('--addons',choices=['off'],default='off')
    cli.add_argument('--compiler',choices=['msvc','clang-cl'],default='msvc')
    cli.add_argument('--jobs',type=int,default=int(os.environ.get('W64_JOBS','2')))
    cli.add_argument('--thin-lto',action='store_true',help='select clang-cl ThinLTO and lld-link')
    cli.add_argument('--bundle',type=int,default=16,help='target units per clang bundle (2 MiB code limit, separate tables)')
    cli.add_argument('--flag',action='append',default=[],help='extra clang-cl flag')
    args = cli.parse_args()
    build(args.gen.resolve(),args.exe.resolve(),args.sdl.resolve() if args.sdl else None,
          args.sdk.resolve() if args.sdk else None,args.plan_only,args.compiler,args.jobs,args.bundle,args.flag,args.thin_lto)
