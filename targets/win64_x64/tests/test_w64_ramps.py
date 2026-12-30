"""Synthetic Win64 imports and restartable guest contracts for ramps 6-9."""
from pathlib import Path
import hashlib
import subprocess
from types import SimpleNamespace

import pytest
from test_w64_port import build, gate, generate
from test_w64_factorio import CPP
from contracts64 import lookups
from imports64 import resolve, entry
import gl_codegen


LATE_SETS = [
    {
        'd3d11.dll': '''
            D3D11CreateDevice''',
        'dxgi.dll': '''
            CreateDXGIFactory CreateDXGIFactory1 CreateDXGIFactory2''',
        'kernel32.dll': '''
            FlsAlloc FlsFree FlsGetValue FlsSetValue GetLogicalProcessorInformation
            InitializeCriticalSectionAndSpinCount SetWaitableTimer''',
        'shell32.dll': '''
            SHGetKnownFolderPath''',
        'xinput1_3.dll': '''
            XInputGetState''',
        'xinput9_1_0.dll': '''
            XInputGetState''',
    },
    {
        'api-ms-win-core-synch-l1-2-0.dll': '''
            WaitOnAddress WakeByAddressAll WakeByAddressSingle''',
        'bcrypt.dll': '''
            BCryptGenRandom''',
        'dxgi.dll': '''
            CreateDXGIFactory1 CreateDXGIFactory2''',
        'kernel32.dll': '''
            FlsAlloc FlsGetValue FlsSetValue GetActiveProcessorCount GetActiveProcessorGroupCount
            GetCurrentProcessorNumber GetSystemTimePreciseAsFileTime InitOnceExecuteOnce
            InitializeConditionVariable InitializeCriticalSectionAndSpinCount SetThreadDescription
            SetThreadGroupAffinity SleepConditionVariableCS SleepConditionVariableSRW
            TryAcquireSRWLockShared WaitOnAddress WakeAllConditionVariable WakeByAddressAll
            WakeByAddressSingle WakeConditionVariable''',
        'shell32.dll': '''
            SHGetKnownFolderPath''',
        'xinput1_3.dll': '''
            XInputGetBatteryInformation XInputGetCapabilities XInputGetState XInputSetState''',
        'xinput1_4.dll': '''
            XInputGetBatteryInformation XInputGetCapabilities XInputGetState XInputSetState''',
        'xinput9_1_0.dll': '''
            XInputGetBatteryInformation XInputGetCapabilities XInputGetState XInputSetState''',
    },
    {
        'bcrypt.dll': 'BCryptGenRandom',
        'd3d11.dll': 'D3D11CreateDevice',
        'dxgi.dll': 'CreateDXGIFactory1',
        'kernel32.dll': """
            CreateIoCompletionPort CreateWaitableTimerW FlsAlloc FlsFree FlsGetValue FlsSetValue
            GetCurrentProcessorNumber GetLogicalProcessorInformation GetLogicalProcessorInformationEx
            GetQueuedCompletionStatus GetSystemTimePreciseAsFileTime InitOnceExecuteOnce
            InitializeConditionVariable InitializeCriticalSectionAndSpinCount PostQueuedCompletionStatus
            SetThreadDescription SetThreadGroupAffinity SleepConditionVariableCS SleepConditionVariableSRW
            WakeAllConditionVariable WakeConditionVariable""",
        'shell32.dll': 'SHGetKnownFolderPath',
        'xinput9_1_0.dll': 'XInputGetState XInputSetState',
    },
    {
        'kernel32.dll': '''
            AcquireSRWLockExclusive AcquireSRWLockShared GetFinalPathNameByHandleW
            ReleaseSRWLockExclusive ReleaseSRWLockShared SetThreadDescription
            SetThreadStackGuarantee SleepConditionVariableSRW WakeConditionVariable''',
        'shcore.dll': '''
            GetDpiForMonitor SetProcessDpiAwareness''',
        'shell32.dll': '''
            SHGetKnownFolderPath''',
        'user32.dll': '''
            EnableNonClientDpiScaling GetDpiForWindow SetProcessDPIAware
            SetProcessDpiAwarenessContext''',
        'xinput1_3.dll': '''
            XInputEnable XInputGetBatteryInformation XInputGetCapabilities
            XInputGetDSoundAudioDeviceGuids XInputGetKeystroke XInputGetState XInputSetState''',
        'xinput1_4.dll': '''
            XInputEnable XInputGetAudioDeviceIds XInputGetBatteryInformation
            XInputGetCapabilities XInputGetKeystroke XInputGetState XInputSetState''',
        'xinput9_1_0.dll': '''
            XInputEnable XInputGetBatteryInformation XInputGetCapabilities XInputGetState
            XInputSetState''',
    },
    {
        'dsound.dll': '''
            DirectSoundCaptureCreate8 DirectSoundCaptureEnumerateW DirectSoundCreate8
            DirectSoundEnumerateW''',
        'dxgi.dll': '''
            CreateDXGIFactory''',
        'kernel32.dll': '''
            AreFileApisANSI CompareStringEx FlsAlloc FlsFree FlsGetValue FlsSetValue
            GetDateFormatEx GetSystemTimePreciseAsFileTime GetTimeFormatEx
            InitializeConditionVariable InitializeCriticalSectionAndSpinCount
            InitializeCriticalSectionEx LCMapStringEx LocaleNameToLCID SetThreadDescription
            SleepConditionVariableCS WakeAllConditionVariable''',
        'ntdll.dll': '''
            RtlGetVersion''',
        'psapi.dll': '''
            GetModuleFileNameExW''',
        'shcore.dll': '''
            GetDpiForMonitor''',
        'user32.dll': '''
            CloseTouchInputHandle GetTouchInputInfo RegisterTouchWindow''',
        'xinput1_3.dll': '''
            XInputGetBatteryInformation XInputGetCapabilities XInputGetState XInputSetState''',
        'xinput1_4.dll': '''
            XInputGetBatteryInformation XInputGetCapabilities XInputGetState XInputSetState''',
        'xinput9_1_0.dll': '''
            XInputGetBatteryInformation XInputGetCapabilities XInputGetState XInputSetState''',
    },
]


def late_fixture():
    rows = {}
    for groups, (count,desktop) in zip(LATE_SETS, ((14,False),(39,False),(27,False),(35,True),(40,True)), strict=True):
        pairs = {(d, n) for d, names in groups.items() for n in names.split()}
        data = b''.join(s.encode()+b'\0' for pair in sorted(pairs) for s in pair)
        pe = SimpleNamespace(buf=data, head=len(data), sections=[], exports={}, delay=[],
                             imports=[('kernel32.dll', 'GetProcAddress', 0)])
        slots = lookups({'test.exe': pe},desktop=desktop)
        assert len(slots) == count
        assert {(s['dll'],s['name']) for s in slots} == pairs
        for slot in slots:
            d, n = slot['dll'], slot['name']
            rows[d,n] = f'{{"{d}","{n}",w_{entry(slot)}}},'
    return '\n'.join(rows.values())


def test_desktop_slices_require_opt_in_and_adjacent_evidence():
    data = (b'xinput1_4.dllxinput1_3.dllXInputGetState\0kernel32AcquireSRWLockExclusive'
            b'SetThreadDescriptionSleepConditionVariableSRW!ReleaseSRWLockExclusiveX')
    pe = SimpleNamespace(buf=data, head=len(data), sections=[], exports={}, delay=[],
                         imports=[('kernel32.dll', 'GetProcAddress', 0)])
    assert not lookups({'guest.exe':pe})
    slots = lookups({'guest.exe':pe},desktop=True)
    assert {(s['dll'],s['name']) for s in slots} == {
        ('xinput1_4.dll','XInputGetState'), ('xinput1_3.dll','XInputGetState'),
        ('kernel32.dll','AcquireSRWLockExclusive'), ('kernel32.dll','SetThreadDescription'),
        ('kernel32.dll','SleepConditionVariableSRW')}


def test_mixed_probes():
    data = b''.join(s.encode()+b'\0' for s in (
        'kernel32', 'FlsGetValue2', 'D3D11CreateDevice', 'D3D11', 'XInputGetState',
        'API-MS-WIN-CORE-SYNCH-L1-2-0.dll', 'WaitOnAddress', 'NotAnAPI'))
    data += 'XINPUT1_4\0'.encode('utf-16le')
    imports = [('kernel32.dll','GetProcAddress',0),('d3d12.dll',101,8),
               ('d3d11.dll','D3D11CreateDevice',16),('dxgi.dll','CreateDXGIFactory',24)]
    pe = SimpleNamespace(buf=data,head=len(data),sections=[],exports={},imports=imports,delay=[])
    dynamic = lookups({'guest.exe': pe})
    assert {(s['dll'],s['name'],entry(s)) for s in dynamic} == {
        ('kernel32.dll','FlsGetValue2','platform'), ('d3d11.dll','D3D11CreateDevice','d3d11'),
        ('kernel32.dll','WaitOnAddress','winapi'),
        ('api-ms-win-core-synch-l1-2-0.dll','WaitOnAddress','threads'),
        ('d3d12.dll','D3D12CreateDevice','d3d12'), ('dxgi.dll','CreateDXGIFactory','d3d12'),
        ('xinput1_4.dll','XInputGetState','input')}
    for dll,symbol in [('winmm','midiInRestart'),('opengl32','glBogus'),('user32','SetConsoleCP'),
                       ('api-ms-win-crt-math-l1-1-0','_strtoi64_l')]:
        with pytest.raises(ValueError):
            resolve(dll,symbol)


def test_api_set_boundaries():
    for dll, symbol, owner, unit in [
        ('core-memory-l1-1-0','MapViewOfFileEx','core','mapping'),
        ('core-localregistry-l1-1-0','RegQueryInfoKeyW','core','registry'),
        ('core-libraryloader-l1-1-0','LoadResource','winapi','pe_resources'),
        ('eventing-provider-l1-1-0','EventRegister','winapi','event_log'),
        ('crt-private-l1-1-0','_o_malloc','ucrt','ucrt'),
        ('crt-private-l1-1-0','_o___std_exception_copy','eh','vcruntime'),
    ]:
        dll = 'api-ms-win-'+dll+'.dll'
        assert resolve(dll, symbol) == owner
        assert entry(dict(dll=dll, name=symbol, pack=owner)) == unit
        for other in [dll.replace('-0.dll','-9.dll'), 'api-ms-win-core-file-l1-1-0.dll']:
            with pytest.raises(ValueError):
                resolve(other, symbol)
    with pytest.raises(ValueError):
        resolve('api-ms-win-crt-private-l1-1-0', '_o_system')


def test_gl_contracts():
    from extra64 import EXTRA
    gl = set(EXTRA['opengl32'])
    commands = {'gl'+k for k in gl_codegen.commands()} | {'glGetString'}
    assert len(gl)==61 and {'glAlphaFunc','glOrtho'} <= gl
    assert all(resolve('opengl32',name)=='opengl' for name in gl)
    assert not {name for name in gl-commands if not name.startswith('wgl')}


@pytest.fixture(scope="module")
def unity_images(tmp_path_factory):
    """Freestanding synthetic PEs. Never load them through Windows."""
    root = tmp_path_factory.mktemp("unity_guest")
    common = CPP[:CPP.index('static volatile int trace;')] + """
#define EXPORT extern "C" __declspec(dllexport)
#define IMPORT extern "C" __declspec(dllimport)
""" + CPP[CPP.index('extern "C" unsigned __int64 __readgsqword'):]
    common += """
EXPORT int resume(void **p){
    auto record=(unsigned *)p[0];
    if(record[0]!=0x12345678 || record[6]!=1 || record[8]!=99) return 0;
    ((unsigned __int64 *)p[1])[15]=654;
    return -1;
}
EXPORT int search(void **){return 0;}
"""
    dll = 'extern "C" int entry(void *,unsigned,void *){return 1;}\n'
    sources = {
        'baselib.dll': dll + """
            EXPORT volatile int cpu_id=17;
            EXPORT volatile int timer_factor=23;
            EXPORT int fetch9(int raise){if(raise) throw 37; return 9;}
        """ + ''.join(f'EXPORT int fetch{i}(int){{return {i};}}\n' for i in range(9)),
        'GameAssembly.dll': dll + """
            IMPORT volatile int cpu_id;
            IMPORT volatile int timer_factor;
        """ + ''.join(f'IMPORT int fetch{i}(int);\n' for i in range(10)) + """
            EXPORT int managed(){
                int value=cpu_id+timer_factor;
        """ + ''.join(f'value+=fetch{i}(0);\n' for i in range(10)) + """
                try {fetch9(1);} catch(int v){value+=v;}
                return value;
            }
        """,
        'UnityPlayer.dll': dll + """
            IMPORT void *LoadLibraryW(const wchar_t *);
            EXPORT int UnityMain2(){
                void *h=LoadLibraryW(L"GameAssembly.dll");
                auto run=(int(*)())GetProcAddress(h,"managed");
                return run?run():0;
            }
            EXPORT const char libs[]="d3d11.dll\\0D3D11CreateDevice\\0dxgi.dll\\0CreateDXGIFactory1";
        """,
        'app.exe': """
            IMPORT int UnityMain2();
            extern "C" int entry(){return UnityMain2();}
        """
    }
    vc = gate.VS/'Auxiliary/Build/vcvars64.bat'
    commands = [f'set "PATH={gate.INSTALLER};%PATH%"',
                f'call "{vc}" -vcvars_ver=14.44 >nul']
    for name,source in sources.items():
        src = Path(name).stem+'.cpp'
        (root/src).write_text(common+source)
        lib = {'GameAssembly.dll':'baselib.lib','app.exe':'UnityPlayer.lib'}.get(name,'')
        mode = '/dll' if name.endswith('.dll') else ''
        commands.append(f'cl /nologo /W4 /WX /GS- /EHs /O1 /Zl {src} /link /WX {mode} '
                        f'kernel32.lib {lib} /nodefaultlib /entry:entry /subsystem:console '
                        f'/include:_tls_used /out:{name}')
    subprocess.run(' && '.join(commands),shell=True,cwd=root,check=True,timeout=120)
    out = root/'unity'
    info = generate(root/'app.exe',out,[root/'UnityPlayer.dll',root/'GameAssembly.dll'],
                    guest_dir=root,arena_mib=4096)
    assert len(info['modules'])==4 and all(m['callbacks'] for m in info['modules'])
    assert not (info['unresolved'] or info['refused'] or info['hook_count'])
    guest = [s['kind'] for s in info['imports'] if s['pack']=='guest']
    assert guest.count('code')==11 and guest.count('data')==2
    assert any(s['name']=='D3D11CreateDevice' for s in info['dynamic'])
    build.sources(out)
    return out, [out/name for name in info['units']]


def test_mono_services():
    for symbol in (55,56):
        assert resolve('ws2_32.dll',symbol)=='net'
    for symbol in ('FatalAppExitA','MoveFileA','LocalFileTimeToFileTime'):
        assert resolve('kernel32.dll',symbol)=='core'


@pytest.fixture(scope='module')
def reference():
    return []


@pytest.mark.parametrize('compiler',gate.COMPILERS)
def test_restart(tmp_path,compiler,reference,unity_images):
    packs = {'core','ui','gdi','winapi','platform','audio','opengl','net','winmm','ucrt',
             'd3d11','d3d12','eh','input','xaudio2'}
    runtime = [p for p in build.pack_sources(packs) if p.name!='desktop.c']
    groups = {name:build.pack_sources({name}) for name in packs}
    # The kit uses per-pack objects. Keep both warp.c, device.c, etc. in
    # this single-invocation compiler fixture too.
    names = set()
    for i,p in enumerate(runtime):
        if p.name in names:
            wrapper = tmp_path/(p.parent.name+'_'+p.name)
            wrapper.write_text(f'#include "{p.as_posix()}"\n')
            runtime[i] = wrapper
        names.add(p.name)
    out,units = unity_images
    (tmp_path/'unity').mkdir()
    (tmp_path/'unity/image.bin').write_bytes((out/'image.bin').read_bytes())
    gl_codegen.generate(tmp_path)
    (tmp_path/'late.inc').write_text(late_fixture())
    args = [*build.extension_flags(groups),'/D_CRT_SECURE_NO_WARNINGS','/DW64_PORT','/DW64_GL',
            '/DW64_VAMPIRE_SURVIVORS','/DW64_CONTROLLERS','/DW64_FH4','/DW64_D3D11','/DW64_D3D12',
            '/DWIN32_LEAN_AND_MEAN','/DW64_PIPES','/MT',f'/I{tmp_path}',
            *(f'/I{p}' for p in build.INCLUDES), *runtime, *build.KERNELS, *units,
            Path(__file__).with_name('w64_ramps.c')]
    (tmp_path/'test.rsp').write_text('\n'.join(f'"{a}"' for a in args))
    version = '14.44' if compiler=='clang-cl' else compiler
    tool = gate.VS/'Tools/Llvm/x64/bin/clang-cl.exe' if compiler=='clang-cl' else 'cl'
    cmd = (f'set "PATH={gate.INSTALLER};%PATH%" && call "{gate.VS}/Auxiliary/Build/vcvars64.bat" '
           f'-vcvars_ver={version} >nul && "{tool}" /nologo /TC /std:c11 /W4 /WX /arch:AVX2 '
           '/fp:strict /O2 @test.rsp /Fe:test.exe /link /WX shell32.lib ole32.lib normaliz.lib '
           'opengl32.lib user32.lib gdi32.lib d3d11.lib dxgi.lib d3d12.lib')
    subprocess.run(cmd, shell=True, cwd=tmp_path, check=True, timeout=300)
    (tmp_path/'saves').mkdir()
    (tmp_path/'assets/Data').mkdir(parents=True)
    for name in ('global-metadata.dat','data.unity3d'):
        (tmp_path/'assets/Data'/name).write_bytes(b'Unity123')
    subprocess.run([tmp_path/'test.exe'], cwd=tmp_path, check=True, timeout=30)
    data = (tmp_path/'state.bin').read_bytes() + (tmp_path/'unity.bin').read_bytes()
    print(compiler,len(data),hashlib.sha256(data).hexdigest())
    if not reference:
        reference.append(data)
    assert data==reference[0]
