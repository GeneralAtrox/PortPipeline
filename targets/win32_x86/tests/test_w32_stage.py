"""Translated companion and device contracts through the production runner.
Nearest existing: test_w32_port.py exercises single-image Win32.
"""
from pathlib import Path
import struct
import subprocess

import pytest

from test_w32_port import HERE, Writer, build, compilers, image
from w32_bundle import digest, package, prepare


def test_rebase(tmp_path):
    from test_mapping import module
    from winx86 import pe
    # Force two equal preferred bases into different slots. The original
    # header survives, while lifted VAs and global IAT selectors move once.
    raw = module()
    struct.pack_into("<I", raw, 0x98+28, 0x10000000)
    struct.pack_into("<I", raw, 513, 0x10001020)
    paths = [tmp_path / n for n in ("main.exe", "side.dll")]
    for p in paths:
        p.write_bytes(raw)
    work, modules, imports = prepare(paths, tmp_path/"ws")
    assert [m["base"] for m in modules] == [0x10000000, 0x11000000]
    assert modules[1]["highlow"] == [0x1001] and len(imports) == 2
    assert modules[1]["exports"] == [dict(name="Run", ordinal=17, rva=0x1000)]
    assert work[1].buf[:512] == raw[:512]
    assert struct.unpack_from("<I", work[1].buf, 4097)[0] == 0x11001020
    assert struct.unpack_from("<I", work[1].buf, 0x20d0)[0] == 0x80000001
    for word in (0x3001, 0x1001, 0x33ff):
        struct.pack_into("<H", raw, 0x40a, word)
        paths[1].write_bytes(raw)
        with pytest.raises(pe.PeError):
            prepare(paths, tmp_path/"bad")


def dirty_page(writer):
    # Live displacement, register compare and adjacent unchanged x87 on a
    # writable page. A changed opcode must leave the compiled path.
    raw = {0x106040: bytes.fromhex("8b 15 78 56 34 12"),
           0x106046: bytes.fromhex("81 fe 78 56 34 12"),
           0x10604c: bytes.fromhex("db 05 00 20 10 00")}
    writer.add(0x106040, """#include "w32.h"
void xb_fn_00106040(XbCpu *c)
{
    XB_ENTER(c);
    /* 00106040 mov */ edx = rd32(0x12345678u);
    /* 00106046 cmp */ { u32 a = esi, b = 0x12345678u; zf = a==b; }
    /* 0010604c fild */ xb_fild(c,(s32)rd32(0x102000u));
    eax=edx+zf+(u32)xb_fist(c,32);
    esp += 4u; goto xb_out;
xb_out:
    XB_SAVE(c);
}""", raw)
    writer.add(0x101060, """#include "w32.h"
void test_windows(void);
void xb_fn_00101060(XbCpu *c)
{
    test_windows();
    u32 old=w_alloc(4);
    c->esp-=8;
    wr32(c->esp,W_END); wr32(c->esp+4,27901);
    xb_import(c,w_imports(0)->slot,0x101060);
    if (c->eax!=0xfd6c) w_fail("ordinal IAT",c->eax);
    u32 a[]={0x106040,32,4,old};
    if (!w_virtual(A_VirtualProtect,a)) w_fail("protect code",0);
    for (u32 i=0;i<2;++i) {
        wr32(0x102000,3); wr32(0x102010+4*i,10+i);
        wr32(0x106042,0x102010+4*i); wr32(0x106048,i+20);
        c->esi=20;
        if (w_callback(0x106040,NULL,0,0)!=14) w_fail("live operand",i);
    }
    wr8(0x106040,0xb8); wr32(0x106041,57); wr8(0x106045,0xc3);
    if (w_callback(0x106040,NULL,0,0)!=57) w_fail("changed opcode",0);
    wr32(0x102000,0);
    w_abi(c,0,0);
}""")
    return b"".join(raw.values())


def fixture(root):
    ws = image(root)
    modules, blobs, imports, entries = [], [], [], []
    writer = Writer(root/"src", {0x101030: "msvc"})
    code = dirty_page(writer)
    media = root/"media"
    media.mkdir()
    for i, name in enumerate(["sample.exe", "one.dll", "ScriptLibraryR.dll"]):
        b = [ws.base, 0x10000000, 0x11000000][i]
        data = bytearray(ws.buf)
        if not i:
            data[0x6040:0x6040+len(code)] = code
            ws.info["exe_sha256"] = digest(data)
        preferred = 0x10000000 if i else b
        struct.pack_into("<I", data, 180, preferred)
        relative = "PlugIns/"+name if i == 2 else name
        (media/relative).parent.mkdir(exist_ok=True)
        (media/relative).write_bytes(data)
        sha = digest(data)
        struct.pack_into("<I", data, 20480, 0x80000000 | i)
        if i:
            imports.append(dict(slot=b+20480, dll="kernel32.dll", name="GetCurrentProcessId"))
        else:
            imports.append(dict(slot=b+20480, dll="wsock32.dll", name=None, ordinal=9))
        modules.append(dict(id=i, path=name, media=relative, base=b, preferred=preferred, size=len(data),
                            entry=b+4096, first=i, count=1, sha256=sha, mapped=digest(data),
                            exports=[dict(ordinal=1, name="Sample", rva=4112)]))
        entries.extend([b+4096, b+4112])
        blobs.append(data)
    blob, _ = package(modules, imports, blobs)
    (root/"image.bin").write_bytes(blob)
    body = ['#include "w32.h"', 'void xb_fn_00101020(XbCpu *c)', '{', '    XB_ENTER(c);',
            '    XB_SAVE(c); w_callback(0x101060,NULL,0,0); XB_LOAD(c);',
            '    ebx=w_alloc(64); esp-=8; wr32(esp,ebx); wr32(esp+4,0);',
            '    { esp-=4; wr32(esp,0x101025); XB_SAVE(c); xb_call(c, 0x101030u); XB_LOAD(c); }',
            '    if (eax) goto L_0010102a;', *(['    ecx++;']*180),
            '    edx=ebx; XB_SAVE(c); xb_calli(c,rd32(edx+20),42);',
            '    w_fail("MSVC jump returned",eax);', 'L_0010102a:',
            '    esp+=8;', '    esp += 4u; goto xb_out;', 'xb_out:', '    XB_SAVE(c);', '}']
    writer.add(0x101020, "\n".join(body))
    writer.tables(ws, sorted(entries+[0x101020, 0x101030, 0x106040, 0x101060, 0x101070, 0x101080]), Path("sample.exe"), imports, digest(blob))
    return [root/"src"/name for name in writer.hashes] + [HERE/"w32_stage.c", HERE/"w32_streams.c"]


def test_stage(tmp_path, compilers):
    packs = build.select_packs([dict(dll="GDI32.dll", name="BitBlt")])
    for dll in ("wsock32.dll", "WS2_32.dll"):
        packs = build.select_packs([dict(dll=dll, name="bind")], packs)
        assert packs == ["gdi", "net"]
    packs = build.select_packs([dict(dll="winmm", name="waveOutWrite")], [*packs, "ddraw,dsound"])
    assert packs == ["ddraw", "audio", "gdi", "net"]
    sources = build.runtime(packs) + fixture(tmp_path)
    for out, binary in compilers(tmp_path, packs, sources):
        cmd = [binary, "--headless", "--fixed-clock", "1", "--trace", "--addons", "off",
               "--guest-args", "+map demo1", "--image", tmp_path/"image.bin",
               "--media", tmp_path/"media", "--save", out/"save"]
        for fault in ("unload", "attach", "busy", "stale"):
            run = subprocess.run([*cmd, "--fault", fault], capture_output=True, text=True, timeout=20)
            if fault in ("unload", "stale"):
                assert run.returncode == 3 and ("invalid code target" if fault == "unload" else
                                                "stale callback") in run.stderr, run.stderr
            else:
                assert run.returncode == 4 and "expected failure" in run.stderr, run.stderr
        run = subprocess.run([*cmd, "--history-test", "4,1", "--bmp", out/"last.bmp"], capture_output=True, text=True, timeout=20)
        assert run.returncode == 0 and "stage complete" in run.stderr, run.stderr
        assert "hook_count=0" in run.stderr
        assert "rewind committed frame=1" in run.stderr and "preview cancelled frame=4" in run.stderr
        expected = 2166136261
        for byte in (b"\x56\x34\x12\0"*320 + bytes(320*239*4)):
            expected = ((expected ^ byte)*16777619) & 0xffffffff
        assert run.stderr.count(f"xrgb={expected:08x}") >= 3
        assert "size=320x240" in run.stderr and "streamed 64 headers" in run.stderr
