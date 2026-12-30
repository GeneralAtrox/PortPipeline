"""Verify eight pinned port.json plans with one cached, guest-free Win64 loader.

Pass eight generation/plan directories or a parent containing */port.json.
Use --images with the eight EXEs to seed plans from adjacent dependencies.
Nearest existing: w64_build.static_plan - resolves one import set without linking it.
"""
import argparse
from collections import defaultdict
from hashlib import sha256
import json
import os
from pathlib import Path
import subprocess
import tempfile
import time

import w64_build as build
import w64_compile as cc
from gen_win64_x64 import service_name
from imports64 import entry

# Hash the complete ordered binding evidence, including the module SHA-256s.
PINS = {
    'chocolate-doom.exe': (1769, 'eabdb052a3eb931c1dd88214f17db0304d0f61ce2e9caad28a423b5b2ce1aac2'),
    'vkquake.exe': (2312, '24a15a3aa572a4f0a05a4669b1c6ca1c35c278c94f8b277303a2ead8ce0ca7e4'),
    'supertuxkart.exe': (29827, 'cc334568769fa0fa3604037f8ec16afc89744451076c54ebf62e9806e73cf08f'),
    'factorio.exe': (87600, 'b95efdb27e457557b7ade74cf14d8943d6965fe0cc85cbfcfb51c6ab72bcadc0'),
    'witcher3.exe': (148984, 'f572ec50c76ae8e80323091c1a285410ab57a58d07d1623c4857ed56e6db7e77'),
    'vampiresurvivors.exe': (374, '8dfd054829ad785d3087634e1652e8d1522b909b526a861ac20d92a8bc78e389'),
    'zemeroth.exe': (6393, '4a2b9d5140d849f3370df2a8418d03134397a9e0e2b87108fd2e56d6c3fc04b9'),
    'teeworlds.exe': (2565, '4f973221572280ff750d70f323afd79578d88558a0420607b3ac3c9a95863a4c'),
}


def prepare(paths, folder):
    companions = {'supertuxkart.exe':['OpenAL32.dll'], 'teeworlds.exe':['SDL2.dll','freetype.dll'],
                  'vampiresurvivors.exe':['UnityPlayer.dll','GameAssembly.dll']}
    for path in paths:
        name = path.name.lower()
        if name not in PINS:
            raise ValueError(name)
        directory = path.parent if name in ('supertuxkart.exe','witcher3.exe','vampiresurvivors.exe') else None
        build.static_plan([path, *(path.parent/n for n in companions.get(name,()))],
                          folder/path.stem, directory, desktop=name in ('zemeroth.exe','teeworlds.exe'))


def validate(info):
    main = info['modules'][0]
    name = main['name']
    if name not in PINS or info['unresolved'] or info['hook_count'] or info['refused'] or info['addons']!='off':
        raise ValueError(f'unexpected or open plan: {name}')
    roots, expected = PINS[name]
    if not info.get('plan_only') and main['functions']!=roots:
        raise ValueError(f'root count changed: {name}')
    data = [[(m['name'],m['sha256'],m['base'],m['length']) for m in info['modules']],
            info['imports'],info['dynamic'],info['guest_exports']]
    if sha256(json.dumps(data, sort_keys=True).encode()).hexdigest()!=expected:
        raise ValueError(f'module or binding evidence changed: {name}')
    return name


def plans(paths):
    files = sorted(paths[0].glob('*/port.json')) if len(paths)==1 else [
        p/'port.json' if p.is_dir() else p for p in paths]
    programs, sources = {}, set()
    for path in files:
        info = json.loads(path.read_text())
        name = validate(info)
        if name in programs:
            raise ValueError(f'duplicate plan: {name}')
        programs[name] = info
        # Check guest exports/forwarders and the same pack selections as a real build.
        sources.update(build.sources(path.parent))
    if programs.keys()!=PINS.keys():
        raise ValueError(f'missing ramps: {sorted(PINS.keys()-programs.keys())}')
    return [programs[n] for n in PINS], sorted(p for p in sources if p.name!='desktop.c')


def tables(programs):
    """Bind real RVAs on sparse zero pages. Never execute guest instructions."""
    text = ['#include "w64.h"', 'static const WSpan spans[]={{0,1},{0,0}};']
    init = []
    for j, info in enumerate(programs):
        main = info['modules'][0]
        base = main['base']
        size = max(m['base']+m['length']-base for m in info['modules'])
        guest, host, pages = [], [], set()
        for slot in info['imports']:
            r = slot['rva']
            pages.update([r//4096,(r+7)//4096])
            if slot['pack']=='guest':
                guest.append(f'{{{r},{slot["target"]}}},')
                pages.add(slot['target']//4096)
            else:
                host.append(f'{{{r},"{service_name(slot)}",w_{entry(slot)}}},')
        late = [f'{{"{s["dll"]}","{service_name(s)}",w_{entry(s)}}},' for s in info['dynamic']]
        sections = [f'{{{n*4096},{min(size,(n+1)*4096)},0xc0000000u}},' for n in sorted(pages)]
        text.extend([f'static const WImport imports{j}[]={{',*host,'};',
                     f'static const WDynamic late{j}[]={{',*late,'{NULL,NULL,NULL}};',
                     f'static const WBinding bindings{j}[]={{',*guest,'{0,0}};',
                     f'static const WSection sections{j}[]={{',*sections,'};'])
        init.append(f'{{.base={base}ull,.length={size},.imports=imports{j},.count={len(host)},'
                    f'.bindings=bindings{j},.late=late{j},.arena_mib=16,.spans=spans,'
                    f'.sections=sections{j},.nsec={len(sections)}}},')
    return '\n'.join([*text,'static const WProgram plans[]={',*init,'};',CHECK])


CHECK = r"""
/* No desktop or input backend. The loader must never call these. */
#include "base.h"
#include "present.h"
GfxState g_gfx;
int g_work_on;
u64 g_work_now[WC_N];
void gfx_lock(void){abort();}
void gfx_unlock(void){abort();}
u32 host_pads_read(HostPad pad[HOST_PADS]){(void)pad;abort();}
void host_pad_right_stick(u32 j,s8 *x,s8 *y){(void)j;(void)x;(void)y;abort();}
static Machine m;
int main(void) {
    const u8 zero=0;
    for (unsigned i=0;i<sizeof plans/sizeof *plans;i++) {
        const WProgram *p=plans+i;
        if (!w_load(&m,p,&zero,p->base)) return 1;
        for (u32 j=0;j<p->count;j++) {
            u64 token;
            memcpy(&token,m.image+p->imports[j].rva,8);
            if (!token || !m.hot[j]) return 2;
        }
        for (const WBinding *b=p->bindings;b->slot;b++) {
            u64 addr;
            memcpy(&addr,m.image+b->slot,8);
            if (addr!=p->base+b->target) return 3;
        }
        for (u32 j=0;j<m.nlate;j++) if (!p->late[j].service) return 4;
        w_destroy(&m);
    }
    return 0;
}
"""


def compile_check(out, text, sources):
    vs = Path(os.environ.get('VCINSTALLDIR') or
              Path(os.environ['ProgramFiles'])/'Microsoft Visual Studio/2022/Community/VC')
    env = cc.environment((vs/'Auxiliary/Build/vcvars64.bat',' -vcvars_ver=14.44'))
    tool = cc.clang(env)
    batches = defaultdict(list)
    for src in sources:
        batches[build.EXTENSIONS.get(src,src.parent.name)].append(src)
    flags = ['/nologo','/TC','/std:c11','/W4','/WX','/MT','/arch:AVX2','/fp:strict',
             '/D_CRT_SECURE_NO_WARNINGS','/DW64_PORT','/DWIN32_LEAN_AND_MEAN',
             '/DW64_FH4','/DW64_D3D11','/DW64_D3D12','/DW64_CONTROLLERS',
             '/clang:-maes','/clang:-mpclmul',*build.extension_flags(batches)]
    dirs = [*build.INCLUDES,build.SHARED,build.RUNTIME/'ucrt']
    # Short includes avoid oversized generated translation units.
    lines = text.splitlines()
    src = out/'probe.c'
    includes = []
    for j in range(0,len(lines),360):
        part = out/f'part{j}.inc'
        part.write_text('\n'.join(lines[j:j+360])+'\n')
        includes.append(f'#include "{part.name}"')
    src.write_text('\n'.join(includes)+'\n')
    items = [(p,()) for p in [src,*sources,*build.KERNELS]]
    objects = cc.compile_all(tool,env,items,out/'obj',flags,dirs,1)
    libs = 'shell32.lib normaliz.lib ole32.lib d3d11.lib d3d12.lib dxgi.lib dxguid.lib'.split()
    rsp = out/'link.rsp'
    rsp.write_text('\n'.join(f'"{p}"' for p in objects))
    subprocess.run([tool,'/nologo','@link.rsp','/Fe:verify.exe','/link','/WX',*libs],
                   check=True,env=env,cwd=out)


def verify(paths, cache):
    programs, sources = plans(paths)
    text = tables(programs)
    h = sha256(text.encode())
    headers = [p for root in [build.RUNTIME,build.CPU,build.SHARED,build.BASE]
               for p in root.rglob('*') if p.suffix in ('.h','.inc','.inl')]
    for p in [Path(__file__),Path(build.__file__),Path(cc.__file__),*sources,*build.KERNELS,*sorted(headers)]:
        h.update(p.name.encode()+b'\0'+sha256(p.read_bytes()).digest())
    cache.mkdir(parents=True,exist_ok=True)
    exe = cache/(h.hexdigest()+'.exe')
    if not exe.exists():
        with tempfile.TemporaryDirectory(dir=cache) as tmp:
            compile_check(Path(tmp),text,sources)
            (Path(tmp)/'verify.exe').replace(exe)
    subprocess.run([exe.resolve()],cwd=cache,check=True,timeout=15)
    print(f'{len(programs)} plans, {sum(len(p["imports"]) for p in programs)} static slots, '
          f'{sum(len(p["dynamic"]) for p in programs)} dynamic, 0 unresolved, 0 refusals, 0 hooks')


if __name__=='__main__':
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument('paths',nargs='+',type=Path)
    cli.add_argument('--images',action='store_true',help='create the eight static plan directories in the cache')
    cli.add_argument('--cache-dir',type=Path,required=True)
    args = cli.parse_args()
    start = time.perf_counter()
    if args.images:
        folder = args.cache_dir/'plans'
        prepare(args.paths,folder)
        args.paths = [folder]
    verify(args.paths,args.cache_dir)
    print(f'{time.perf_counter()-start:.3f} s')
