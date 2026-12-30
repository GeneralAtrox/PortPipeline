"""Compiled M1 contract. W32_DEMO enables the private media census, never a game build.
Nearest existing: test_decomp_packets_and_cpp_judge.py - exercises the judge ABI only.
"""
import hashlib
import json
import os
from pathlib import Path
import re
import struct
import shutil
import subprocess
import sys

import pytest

HERE = Path(__file__).resolve().parent
TOOLS = HERE.parent / "port/tools"
sys.path.insert(0, str(TOOLS))
import w32_build as build
from w32_fast import simplify
from w32_tables import Writer
from w32_fixture import image
from w32_gate import check, evidence

pytestmark = pytest.mark.skipif(sys.platform != "win32", reason="Win32 x64 host required")


DIRECT = [("ddraw.dll", "DirectDrawCreate"), ("DSOUND.dll", "DirectSoundCreate"),
          ("DINPUT.DLL", "DirectInputCreateA")]


def test_fast_prune_helper_arguments():
    # BW2 has multi-argument helpers in declarations shared with dead flags.
    code = "{ u32 a = helper(eax, edx), b = ecx; cf = b; eax = a; }"
    assert simplify(code, 0) == "{ u32 a = helper(eax, edx); eax = a; }"


def fixture(root):
    ws = image(root, DIRECT)
    base = ws.base
    writer = Writer(root/"src", {base+0x1070})
    start = base+4096
    # A taken back edge spans four units. Preserve both flags and GPRs.
    body = ['#include "xb_rt.h"', "void xb_fn_00101050(XbCpu *c)", "{", "    XB_ENTER(c);",
            "    eax=0; ecx=2; cf=1;", "L_00101052:", "    eax+=cf;", *(["    eax++;"]*250),
            *(["    edx++;"]*250), "    if (--ecx) goto L_00101052;",
            "    esp += 4u; goto xb_out;", "xb_out:", "    XB_SAVE(c);", "}"]
    writer.add(start+80, "\n".join(body))
    writer.add(base+24576, """#include "w32.h"
void xb_fn_00106000(XbCpu *c)
{
    w_abi(c,7,0);
}""")
    # Bind in one fragment and take the nonlocal return from another.
    body = ['#include "w32.h"', 'void xb_fn_00101060(XbCpu *c)', '{', '    XB_ENTER(c);',
            '    eax=w_alloc(48); ebx=eax; edx=77;',
            '    { wr32(esp-4,0x101065); esp-=4; XB_SAVE(c); xb_call(c, 0x101070u); XB_LOAD(c); }',
            '    if (eax) goto L_0010106a;', *(['    ecx++;']*180),
            '    eax=ebx; edx=0; esp-=4; wr32(esp,0x101069); XB_SAVE(c); xb_call(c,0x101080u); XB_LOAD(c);',
            '    w_fail("longjmp returned",eax);', 'L_0010106a:',
            '    if (edx!=77) w_fail("register restore",edx);',
            '    esp += 4u; goto xb_out;', 'xb_out:', '    XB_SAVE(c);', '}']
    writer.add(start+96, "\n".join(body))
    # A shared epilogue consumes a saved word before the enclosing RET.
    # Neither the direct nor the indirect JMP owns a new continuation.
    writer.add(start+144, """#include "w32.h"
void xb_fn_00101090(XbCpu *c)
{
    c->esp-=4; wr32(c->esp,0x27f);
    xb_call(c, 0x1010a0u); return;
}
void xb_fn_001010a0(XbCpu *c)
{
    u32 t=0x1010b0;
    xb_calli(c, t, 0x1010a0u); return;
}
void xb_fn_001010b0(XbCpu *c)
{
    u32 saved=rd32(c->esp);
    c->esp+=4;
    w_abi(c,saved,0);
}""")
    writer.tables(ws, list(range(start, start+192, 16))+[base+24576], Path("sample.exe"))
    src = [root/"src"/name for name in writer.hashes]
    return build.select_packs(ws.info["imports"]), src + [HERE/"w32_fixture.c", HERE/"w32_devices.c",
                                                         HERE/"w32_code_test.c"]


def run(binary, root, index, fault=None, history=False):
    media = root/"media"
    (media/"Data").mkdir(parents=True, exist_ok=True)
    (media/"sample.exe").write_bytes((root/"image.bin").read_bytes())
    original = media/"Data/FILE.dat"
    original.write_bytes(b"abcde")
    overlay = root/f"save{index}"
    command = [binary, "--headless", "--addons", "off", "--media", media, "--save", overlay,
               "--image", root/"image.bin"]
    if history:
        command.extend(["--history-test", "4,2", "--input", "START@1+1"])
    if fault:
        command.extend(["--fault", fault])
    p = subprocess.run(command, cwd=root, capture_output=True, text=True, timeout=30)
    assert original.read_bytes() == b"abcde"
    if fault:
        assert p.returncode == 3 and all(key in p.stderr for key in ("VA=", "slot/token=", "caller=", "ESP=")), p.stderr
        diagnostic = {"write": "guest code write", "unknown": "unknown COM method",
                      "opcode": "unsupported opcode bytes=0f0b", "selector": "invalid guest segment",
                      "jump": "invalid nonlocal return"}
        assert diagnostic[fault] in p.stderr
        if fault == "opcode":
            assert "VA=00106000" in p.stderr
        return
    assert p.returncode == 0 and "M1 synthetic complete" in p.stderr, p.stderr
    assert "hook_count=0" in p.stderr and "pcm=ef9a2f45" in p.stderr, p.stderr
    assert re.search(r"frame=2 .*xrgb=71868362 ", p.stderr), p.stderr
    assert (overlay/"data/file.dat").read_bytes() == b"Zbcde"
    frames = re.findall(r"index=(\w+) palette=(\w+) xrgb=(\w+) nonblank=1", p.stderr)
    if history:
        assert "preview cancelled frame=4" in p.stderr and "rewind committed frame=2" in p.stderr
        assert len(frames) == 5 and frames[1:3] == frames[3:]
        frames = frames[:3]
    assert len(frames) == 3 and frames[0][0] == frames[1][0] and frames[0][1:] != frames[1][1:]
    return frames, re.search(r"pcm=(\w+)", p.stderr)[1]


def check_bundle(binary, root):
    # All defaults resolve against the executable even from another working directory.
    out = binary.parent
    shutil.copy2(root/"image.bin", out)
    shutil.copytree(root/"media", out/"media")
    args = out/"guest-args.txt"
    args.write_bytes(b"one\r\ntwo")
    bad = subprocess.run([binary, "--headless"], cwd=root, capture_output=True, timeout=30)
    assert bad.returncode == 2 and b"guest-args.txt" in bad.stderr
    override = subprocess.run([binary, "--headless", "--guest-args", "override", "--save", out/"override"],
                              cwd=root, capture_output=True, timeout=30)
    assert override.returncode == 0, override.stderr
    args.write_bytes(b"default argument\r\n")
    bmp = out/"red.bmp"
    p = subprocess.run([binary, "--headless", "--bmp", bmp], cwd=root, capture_output=True, timeout=30)
    assert p.returncode == 0 and (out/"data/saves/data/file.dat").read_bytes() == b"Zbcde", p.stderr
    assert not (out/"saves").exists()  # port/base moves that folder at the next launch
    data = bmp.read_bytes()
    offset, = struct.unpack_from("<I", data, 10)
    assert struct.unpack_from("<ii", data, 18) == (640, 480)
    assert data[offset+479*640*3:][:6] == bytes((0, 0, 255, 0, 0, 0))
    p = subprocess.run([binary, "--headless", "--wall-fixture", "on", "--save", out/"wall",
                        "--input", "START@0+100", "--history-test", "4,2", "--session-test", out/"test.ptrec"],
                       cwd=root, capture_output=True, timeout=30)
    assert p.returncode == 0 and b"rewind committed frame=2 indexed=" in p.stderr, p.stderr
    assert b"indexed preview 128 seeks" in p.stderr and b"hook_count=0" in p.stderr
    print(p.stderr.decode())
    replay = subprocess.run([binary, "--headless", "--wall-fixture", "on", "--save", out/"replay",
                             "--replay", out/"test.ptrec"], cwd=root, capture_output=True, timeout=30)
    assert replay.returncode == 0, replay.stderr
    capture = out/"wall.bmp"
    wall = subprocess.run([binary, "--headless", "--wall-clock", "--trace", "--wall-fixture", "on",
                           "--save", out/"capture", "--input", "START@0+100", "--stop-frame", "3",
                           "--capture-bmp", capture, "--addons", "off"], cwd=root, capture_output=True, timeout=30)
    assert wall.returncode == 0 and b"headless wall clock" in wall.stderr, wall.stderr
    assert re.search(rb"nonzero_samples=[1-9]", wall.stderr) and b"frames=3 " in wall.stderr
    assert struct.unpack_from("<ii", capture.read_bytes(), 18) == (640, 480)
    # The last recorded frame precedes guest teardown. The runtime checks
    # the indexed image, PCM and time at each frame before accepting it.
    assert b"W32 exit=0 frames=4 nonblank=3" in replay.stderr
    assert b"xrgb=d47fb4c5" in replay.stderr
    broken = bytearray((out/"test.ptrec").read_bytes())
    broken[-1] ^= 1
    (out/"bad.ptrec").write_bytes(broken)
    mismatch = subprocess.run([binary, "--headless", "--wall-fixture", "on", "--save", out/"replay",
                               "--replay", out/"bad.ptrec"], cwd=root, capture_output=True, timeout=30)
    assert mismatch.returncode == 3 and b"session frame mismatch" in mismatch.stderr


@pytest.fixture(scope="session")
def compilers(tmp_path_factory):
    # Both runner fixtures use the same content-checked host cache.
    root = Path(os.environ.get("W32_TEST_HOST_CACHE", tmp_path_factory.getbasetemp()/"host"))
    root.mkdir(parents=True, exist_ok=True)
    sdl = build.sdk(root)
    link_env = build.environment("14.44")
    host = build.compile_units(root, build.host(), link_env, sdl)
    versions = [("14.44", link_env, False)]
    full = os.getenv("W32_MATRIX")
    graphics_only = os.getenv("W32_GRAPHICS_MATRIX")
    if full or graphics_only:
        versions += [("14.38", build.environment("14.38"), False), ("clang", link_env, True)]

    def binaries(tmp_path, packs, src, matrix=True, *, graphics=False, force_matrix=False):
        expand = matrix and (full or (graphics and graphics_only))
        selected = versions if expand else versions[:1]
        if force_matrix:
            selected = [versions[0], ("14.38", build.environment("14.38"), False), ("clang", link_env, True)]
        for name, env, clang in selected:
            out = tmp_path/name
            # Share identical runtime builds across fixtures. The compiler's
            # dependency and flag stamps still validate every cached object.
            runtime = set(build.runtime(packs))
            objects = build.compile_units(out, [p for p in src if p not in runtime], env, sdl, clang, packs=packs, fixture=True)
            cache = root/"runtime"/name
            units = build.compile_units(cache, [p for p in src if p in runtime], env, sdl, clang, packs=packs)
            objects = [Path(shutil.copy2(obj, out/"obj")) for obj in units] + objects
            yield out, build.link(out, objects+host, link_env, sdl)

    return binaries


@pytest.mark.parametrize("pack", [None, "ddraw", "audio", "input", "gdi", "net"])
def test_minimal_port(tmp_path, compilers, pack):
    ws = image(tmp_path)
    packs = build.select_packs(ws.info["imports"], [pack] if pack else [])
    assert packs == ([pack] if pack else [])
    writer = Writer(tmp_path/"src")
    writer.tables(ws, [ws.info["entry"]], Path("sample.exe"))
    manifest = dict(imports=ws.info["imports"], packs=packs, sources=writer.hashes)
    (tmp_path/"port.json").write_text(json.dumps(manifest))
    selected, src = build.build_inputs(tmp_path)
    assert selected == packs
    assert {p.parent.name for p in src if p.is_relative_to(build.RUNTIME)} == {"core", *packs}
    src.append(HERE/"w32_minimal.c")
    for out, binary in compilers(tmp_path, packs, src, matrix=not pack):
        # Check the actual linker inputs as well as the Python selection.
        inputs = (out/"link.rsp").read_text(encoding="utf-16")
        for name in ("input", "audio", "ddraw", "gdi", "net"):
            for path in (build.RUNTIME/name).glob("*.c"):
                obj = out/"obj"/(path.stem+".obj")
                assert obj.exists() == (str(obj) in inputs) == (name in packs)
        (out/"media").mkdir()
        shutil.copy2(tmp_path/"image.bin", out/"media/sample.exe")
        shutil.copy2(tmp_path/"image.bin", out)
        p = subprocess.run([binary, "--headless", "--addons", "off", "--expect", pack or "core"],
                           cwd=out, capture_output=True, timeout=30)
        assert b"pcm=811c9dc5" in p.stderr and b"samples=0" in p.stderr, p.stderr
        # A successful headless exit without video has a dedicated status.
        assert p.returncode == 4 and b"W32 exit=0 frames=0" in p.stderr and b"hook_count=0" in p.stderr, p.stderr


def test_compiled_port(tmp_path, compilers):
    packs, src = fixture(tmp_path)
    assert packs == ["ddraw", "audio", "input"]
    reference = None
    for out, binary in compilers(tmp_path, packs, build.runtime(packs) + src):
        for i in range(2):
            result = run(binary, tmp_path, out.name+str(i))
            reference = reference or result
            assert result == reference
        assert run(binary, tmp_path, out.name+"history", history=True) == reference
        run(binary, tmp_path, 3, "write")
        run(binary, tmp_path, 4, "unknown")
        for fault in ("opcode", "selector", "jump"):
            run(binary, tmp_path, fault, fault)
        check_bundle(binary, tmp_path)
        workspace = out/"workspace"
        workspace.mkdir()
        (workspace/"image.bin").write_bytes((tmp_path/"image.bin").read_bytes())
        gate = check(out, tmp_path/"media", [0x101000, 0x101050], "file.dat", 30)
        assert gate["runs"] == 2 and gate["first"]["xrgb"] == result[0][0][2]
        m2 = check(out, tmp_path/"media", [0x101000, 0x101050], "file.dat", 30, [3, 2, 4], "START@1+1")
        assert m2["runs"] == 2 and len(m2["history"]) == 2


def test_import_driven_packs(tmp_path, monkeypatch):
    def imports(*rows):
        return [dict(dll=dll, name=name) for dll, name in rows]

    core = imports(("USER32.DLL", "PeekMessageA"), ("WINMM.DLL", "timeSetEvent"), ("gdi32", "GetStockObject"))
    assert build.select_packs(core) == []
    assert build.select_packs(imports(("winmm.dll", "waveOutOpen"))) == ["audio"]
    assert build.select_packs(core, "winmm.waveOut") == ["audio"]
    assert build.select_packs(imports(("DInput8.DLL", None))) == ["input"]
    assert build.select_packs(imports(*reversed(DIRECT)), ["audio", "ddraw"]) == ["ddraw", "audio", "input"]
    assert build.select_packs(core, ["DSOUND.dll,ddraw", "opengl32"]) == ["ddraw", "audio", "gl"]
    # A declaration supplements imports, including in a hand-edited manifest.
    manifest = dict(imports=imports(DIRECT[0]), sources={}, packs=["dsound"])
    (tmp_path/"port.json").write_text(json.dumps(manifest))
    packs, sources = build.build_inputs(tmp_path)
    assert packs == ["ddraw", "audio"] and sources == build.runtime(packs)
    with pytest.raises(ValueError, match="unknown Win32 pack"):
        build.runtime(["../unused"])
    monkeypatch.setattr(build, "RUNTIME", tmp_path)
    with pytest.raises(ValueError, match="not implemented"):
        build.runtime(["gl"])


def test_local_return_requires_adjacent_push_and_proved_label():
    from w32_tables import units
    code = """    /* 00101100 push */ { u32 t = 0x101110u; esp -= 4u; wr32(esp, t); }
    /* 00101105 jmp */ XB_SAVE(c); xb_call(c, 0x101200u); return;
L_00101110:
    /* 00101110 ret */ esp += 4u; goto xb_out;"""
    raw = {0x101100: bytes.fromhex("6810111000"), 0x101105: bytes.fromhex("e9f6000000"),
           0x101110: b"\xc3"}

    def emit(source, instructions):
        return "\n".join(next(units(0x101100, source, instructions=instructions)))

    result = emit(code, raw)
    assert "w_thread->ret != 0x101110u" in result and "goto L_00101110;" in result
    assert "w_diff(0x00101100u,5u)" in result and "w_diff(0x00101105u,5u)" in result
    assert "goto L_" not in emit(code.replace("L_00101110:", ""), raw)
    assert "goto L_" not in emit(code.replace("00101105", "00101106"), raw)
    assert "goto L_" not in emit(code, {**raw, 0x101100: bytes.fromhex("6811111000")})


def test_live_immediate_stays_conditional():
    from w32_tables import guarded
    source = "/* 00101ffc cmp */ { u32 a = eax, b = 0x12345678u; }"
    text = guarded(source, {0x101ffc: bytes.fromhex("81f878563412")}, True)
    assert "w_diff(0x00101ffcu,2u)" in text
    assert "w_live(0x00101ffcu) ? rd32(0x101ffeu) : 0x12345678u" in text
    assert "w_direct(" not in text and "w_ptr(" not in text


def test_silent_replay_gate():
    lines = ["call 00101000", "opened media test.dat id=3", "read test.dat 8", "seek test.dat 12"]
    lines += [f"frame={i} index=11223344 palette=00000000 xrgb=12345678 nonblank=1 samples=0 audio=811c9dc5"
              for i in (1, 2, 2, 3)]
    lines += ["preview cancelled frame=2 xrgb=12345678 audio=811c9dc5",
              "rewind committed frame=1 xrgb=12345678 audio=811c9dc5", "pcm=811c9dc5"]
    args = (lines, [0x101000], "test.dat", (2, 1, 3))
    with pytest.raises(ValueError, match="PCM did not advance"):
        evidence(*args)
    assert evidence(*args, require_audio=False)["pcm"] == "811c9dc5"
    lines[-1] = "pcm=00000000"
    with pytest.raises(ValueError, match="unexpected PCM"):
        evidence(*args, require_audio=False)


def test_reject_incomplete_gate():
    lines = ["call 00101000", "call 00101010", "opened media test.dat id=3", "read test.dat 8",
             "seek test.dat 12", "frame=1 index=11223344 palette=00000000 xrgb=12345678 nonblank=1", "pcm=00000001"]
    with pytest.raises(ValueError, match="unordered"):
        evidence(lines, [0x101010, 0x101000], "test.dat")
    with pytest.raises(ValueError, match="media evidence"):
        evidence(lines, [0x101000], "other.dat")
    with pytest.raises(ValueError, match="media evidence"):
        evidence([line.replace("read test.dat 8", "read test.dat 0") for line in lines],
                 [0x101000], "test.dat")
    with pytest.raises(ValueError, match="missing first frame"):
        evidence(lines[:-2], [0x101000], "test.dat")


@pytest.mark.skipif(not os.getenv("W32_DEMO"), reason="private demo PE unavailable")
def test_demo_codegen(tmp_path):
    exe = Path(os.environ["W32_DEMO"])
    subprocess.run([sys.executable, TOOLS/"gen_win32_x86.py", exe, "--out", tmp_path], check=True, timeout=300)
    manifest = json.loads((tmp_path/"port.json").read_text())
    assert (manifest["emitted"], manifest["refused"], manifest["hook_count"]) == (2434, 5, 0)
    assert len(manifest["roots"]) == 2439 and len(manifest["nonlocal_saves"]) == 1
    assert manifest["sha256"] == hashlib.sha256(exe.read_bytes()).hexdigest()
    slots = manifest["imports"]
    assert len(slots) == 93 and len({(r["dll"].lower(), r["name"]) for r in slots}) == 88
    assert manifest["packs"] == ["ddraw", "audio", "input"]
    api = (build.RUNTIME/"core/w32_api.inc").read_text()
    api += "".join((build.RUNTIME/name/"api.inc").read_text() for name in manifest["packs"])
    for r in slots:
        assert f'API({r["dll"].lower().split(".")[0]}, {r["name"]},' in api
    selected = {}
    patterns = ["w_bind_jump(", "w_scope_begin(", "xb_port_out(", "xb_ftrans(", "xb_import(", "switch (pc)", "xb_fnsave(",
                "void xb_fn_%08x(" % manifest["entry"]]
    for name, sha in manifest["sources"].items():
        path = tmp_path/"src"/name
        data = path.read_bytes()
        assert len(data.splitlines()) <= 400 and hashlib.sha256(data).hexdigest() == sha
        if name.startswith(("slow_", "fast_")):
            for pattern in patterns:
                if pattern.encode() in data:
                    selected.setdefault(pattern, path)
    assert set(patterns[:6]) <= selected.keys()
    sample = sorted(set(selected.values())) + [tmp_path/"src"/n for n in ("import_names.c","imports_0.c","entries_0.c")]
    assert len(sample) <= 12
    for version, clang in [("14.38", False), ("14.44", False), ("14.44", True)]:
        build.compile_units(tmp_path/("clang" if clang else version), sample,
                            build.environment(version), build.sdk(tmp_path), clang, packs=manifest["packs"])
