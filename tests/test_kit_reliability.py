"""Small Windows fixtures for rollback, fiber recycling and first-peer refusal."""
from functools import lru_cache
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

import pytest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "port/tools"))
import game_config

XBOX = "targets/xbox_x86/port/runtime"
BASE = "port/base"
DC = ("port/runtime", "port/sdk", "port/pvr", "targets/dreamcast_sh4/runtime_rd")
XB = (XBOX, "targets/xbox_x86/runtime")


@pytest.fixture
def scratch():
    with tempfile.TemporaryDirectory(prefix="kit_reliability_") as folder:
        yield Path(folder)


def functions(path, *names):
    """Link just the named functions from large runtime units without a game or graphics backend."""
    source = (ROOT / path).read_text(encoding="utf-8")
    parts = []
    for name in names:
        match = re.search(rf"^[\w *]+\b{name}\([^;{{]*\)\s*{{(?:[^\n]*}}|.*?^}})", source, re.M | re.S)
        assert match, (path, name)
        parts.append(match[0])
    return "\n".join(parts) + "\n"


@lru_cache(None)
def environment(arch):
    vc = game_config.vcvars32()
    if not vc:
        pytest.skip("MSVC environment required")
    vc = Path(vc).with_name("vcvars" + arch + ".bat")
    cfg = game_config.toolchain()
    from core import toolcfg
    if "KIT_VCVARS_ARGS" in os.environ:
        cfg["vcvars_args"] = os.environ["KIT_VCVARS_ARGS"]
    result = subprocess.run(toolcfg.vcvars_command(vc, cfg), capture_output=True, text=True, check=True)
    env = dict(line.split("=", 1) for line in result.stdout.splitlines() if "=" in line and not line.startswith("="))
    return toolcfg.loaded(result.returncode, env, vc, cfg)


def compile_run(scratch, name, arch, includes, units=(), asan=False, cases=(("", 0, ""),)):
    env = environment(arch)
    (scratch / "port_config.h").write_text("")
    (scratch / "xbp_native_c.h").write_text("")
    flags = ["/nologo", "/std:c11", "/utf-8", "/MT", "/O2", "/W4", "/WX", "/Gy", "/Gw",
             "/DWIN32_LEAN_AND_MEAN", "/D_CRT_SECURE_NO_WARNINGS", "/I."]
    if includes == XB:
        flags += ["/DXBP_PORT", "/DNOMINMAX"]
    if asan:
        flags += ["/fsanitize=address", "/Z7"]
    compiler = os.environ.get("KIT_CC", "cl")
    if compiler == "clang-cl":
        flags += ["-m" + arch]
    sources = [ROOT / "tests" / (name + ".c"), *(ROOT / f for f in units)]
    args = [compiler, *flags, *("/I" + str(ROOT / d) for d in (*includes, BASE)), *map(str, sources)]
    link = ["/OPT:REF", "/INCREMENTAL:NO", "/WX"]

    def run(command):
        return subprocess.run(command, env=env, cwd=scratch, capture_output=True, text=True, timeout=90)

    def build(tool, *options):
        path = next(v for k, v in env.items() if k.upper() == "PATH")
        exe = shutil.which(tool, path=path)
        assert exe, tool
        result = run([exe, *options])
        assert result.returncode == 0, result.stdout + result.stderr

    if asan and compiler == "clang-cl" and arch == "32":
        # VS ships clang-cl with only an x64 compiler-rt. Use the x86 VS ASan runtime.
        build(*args, "/c")
        build("link", "/out:check.exe", *link, *(s.stem + ".obj" for s in sources),
              "clang_rt.asan_dynamic-i386.lib", "/wholearchive:clang_rt.asan_static_runtime_thunk-i386.lib")
    else:
        build(*args, "/Fecheck.exe", "/link", *link)
    for arg, expected, marker in cases:
        result = run([str(scratch / "check.exe"), arg])
        assert result.returncode == expected, result.stdout + result.stderr
        assert marker in result.stdout, result.stdout + result.stderr
        assert "AddressSanitizer" not in result.stderr, result.stderr


@pytest.mark.parametrize("arch", ["32", "64"])
def test_recycle(scratch, arch):
    compile_run(scratch, "test_xbox_fiber_reuse", arch, XB, asan=True,
                cases=[(mode, 0, "reused=") for mode in ("recycle", "foreign")])


@pytest.mark.parametrize("arch", ["32", "64"])
def test_prediction(scratch, arch):
    rewind = (ROOT / DC[0] / "dc_rewind.c").read_text(encoding="utf-8")
    (scratch / "checkpoint.h").write_text(
        rewind[:rewind.index('#include "dc_rewind_keep.h"')] +
        "static Snapshot *recent[2];\n" +
        functions("port/runtime/dc_rewind.c", "dc_net_forget", "dc_rewind_barrier", "dc_net_capture",
                  "dc_net_restore", "dc_net_release"), encoding="utf-8")
    net = (ROOT / DC[0] / "dc_net.c").read_text(encoding="utf-8")
    (scratch / "prediction.h").write_text(
        net[:net.index("static u32 room_seats")] +
        "typedef struct Pads { u32 mask; NetPad seat[4]; } Pads;\n"
        "static void *boot; static Pads pads, *history; static u32 count;\n"
        "static int active, silent, fixed; static LARGE_INTEGER due;\n" +
        functions("port/runtime/dc_net.c", "apply_pads", "record", "restart", "replay", "restore_prediction"),
        encoding="utf-8")
    (scratch / "audio_start.h").write_text(
        functions("port/runtime/gfx/gfx_audio.c", "key_log", "audio_start"), encoding="utf-8")
    compile_run(scratch, "test_dc_adx_prediction", arch, DC,
                ("port/runtime/media_dc.c", "port/base/media/media_mix.c", "port/base/media/adx.c"),
                asan=True)


def test_refusal(scratch):
    (scratch / "shutdown.h").write_text(
        functions("port/base/np_wire.c", "say", "event", "send_msg") +
        functions("port/base/np_identity.c", "np_identical") +
        functions("port/base/netplay.c", "np_turned_away", "np_close", "repeat_inputs", "enough", "wait_for") +
        functions(f"{XBOX}/xbp_call.c", "trace_word", "xbp_trace_dump", "xbp_call_report") +
        functions(f"{XBOX}/xbp_main.c", "xbp_frame_number", "report", "port_exit", "watchdog") +
        functions(f"{XBOX}/xbp_net.c", "log_line", "wait_pump", "xbp_net_shutdown"), encoding="utf-8")
    compile_run(scratch, "test_xbox_refusal", "64", XB,
                cases=[("mismatch", 1, "Different executable build. Install the same version."),
                       ("watchdog", 4, "STOP timeout"), ("partial", 4, "current thread 00000000")])
