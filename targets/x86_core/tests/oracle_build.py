"""Build the synthetic MASM and lifted C fixtures against the Xbox runtime."""
from functools import cache
import os
from pathlib import Path
import subprocess

CORE = Path(__file__).resolve().parents[1]


@cache
def environment(version, arch):
    installer = Path(os.environ['ProgramFiles(x86)']) / 'Microsoft Visual Studio/Installer'
    vs = subprocess.check_output([installer/'vswhere.exe', '-latest', '-products', '*', '-requires',
                                  'Microsoft.VisualStudio.Component.VC.Tools.x86.x64',
                                  '-property', 'installationPath'], text=True).strip()
    bat = Path(vs)/'VC/Auxiliary/Build/vcvarsall.bat'
    target = 'amd64_x86' if arch == 'x86' else 'amd64'
    env = dict(os.environ, PATH=str(installer)+os.pathsep+os.environ['PATH'])
    cmd = f'call "{bat}" {target} -vcvars_ver={version} >nul && set'
    lines = subprocess.check_output(cmd, shell=True, text=True, errors='replace', env=env)
    result = {k.upper(): v for k, _, v in (s.partition('=') for s in lines.splitlines()) if k}
    assert result['VSCMD_ARG_TGT_ARCH'] == arch and result['VCTOOLSVERSION'].startswith(version)
    return result


def build_oracle(tmp_path, version, opt, arch, *extra, fp=False):
    x86, clang = arch == "x86", version == "clang"
    env = environment("14.44" if clang else version, arch)
    tools = Path(env["VCTOOLSINSTALLDIR"])/"bin/Hostx64"/arch
    cc = Path(env["VCINSTALLDIR"])/"Tools/Llvm/x64/bin/clang-cl.exe" if clang else tools/"cl.exe"
    target = ["--target=i686-pc-windows-msvc"] if x86 and clang else []
    flags = ["/nologo", "/std:c11", "/"+opt, "/W4", "/WX", "/fp:strict", "/DXBP_PORT=1", "/DXB_WIDE_SIMD",
             "/I.", f"/I{CORE/'runtime'}", f"/I{CORE.parent/'xbox_x86/runtime'}"]
    harness = CORE/"tests"/("fp_hardware.c" if fp else "integer_hardware.c")
    sources = [CORE/"runtime"/f"xb_x87{s}.c" for s in ("", "_conv", "_num")] if fp else []

    def run(*args):
        subprocess.run(args, cwd=tmp_path, env=env, check=True, timeout=120)

    run(tools/("ml.exe" if x86 else "ml64.exe"), "/nologo", *(["/safeseh"] if x86 else []), "/c", "native.asm")
    run(tools/"cl.exe", *flags, "/c", "/DORACLE_SEH", *extra, "/Foseh.obj", harness)
    run(cc, *target, *flags, *extra, "/Feoracle.exe", harness, *sources, "native.obj", "seh.obj")
    # Set XB_INTEGER_REFERENCE_CPU to a logical Intel P-core index to
    # enforce its non-architectural OF choices as well.
    cpu = not fp and os.getenv("XB_INTEGER_REFERENCE_CPU")
    run(tmp_path/"oracle.exe", *([str(int(cpu))] if cpu else []))
