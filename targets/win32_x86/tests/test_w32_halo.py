"""Small PE fixtures for the Halo bundle path. No title build or execution."""
import struct

import pytest
from test_mapping import module, OPT
from test_w32_port import build
from w32_bundle import package, prepare
from w32_tables import units


def test_halo_layout(tmp_path):
    base = 0x10000000
    raw = module()
    struct.pack_into("<I", raw, OPT+28, base)
    struct.pack_into("<I", raw, 513, base+0x1020)
    nested = tmp_path/"controls/Controls.dll"
    nested.parent.mkdir()
    nested.write_bytes(raw)
    # The EXE owns a writable TLS index and an RVA delay descriptor.
    struct.pack_into("<I", raw, OPT+224+40+36, 0xc0000040)
    struct.pack_into("<II", raw, OPT+168, 0x2100, 24)
    struct.pack_into("<6I", raw, 0x500, base+0x2118, base+0x2120, base+0x2120, 0, 0, 0)
    struct.pack_into("<II", raw, OPT+200, 0x2140, 64)
    struct.pack_into("<5I", raw, 0x540, 1, 0x21c0, 0x2180, 0x2190, 0x21a0)
    struct.pack_into("<I", raw, 0x5a0, 0x21b0)
    raw[0x5b2:0x5b6] = b"Run\0"
    raw[0x5c0:0x5c9] = b"d3d9.dll\0"
    exe = tmp_path/"main.exe"
    exe.write_bytes(raw)
    res = tmp_path/"setupenu.dll"
    struct.pack_into("<I", raw, OPT+16, 0)
    struct.pack_into("<I", raw, OPT+224+36, 0x40000040)
    raw[OPT+96:OPT+224] = bytes(128)
    struct.pack_into("<II", raw, OPT+112, 0x1000, 32)
    struct.pack_into("<II", raw, OPT+136, 0x2000, 8)
    struct.pack_into("<II", raw, 0x400, 0, 8)
    res.write_bytes(raw)
    work, mods, rows = prepare([exe, nested, res], tmp_path/"ws")
    assert [m["base"] for m in mods] == [base, 0x11000000, 0x12000000]
    assert not work[2].starts and not mods[2]["entry"]
    assert struct.unpack_from("<I", work[1].buf, 4097) == (0x11001020,)
    assert mods[0]["tls"]["fields"][:3] == [base+0x2118, base+0x2120, base+0x2120]
    assert rows[1]["delay"] and rows[1]["hmod"] == base+0x2180
    assert build.select_packs(rows, "ddraw,audio,input,gdi,net") == [
        "ddraw", "audio", "input", "gdi", "net", "d3d_common", "d3d9"]
    blobs = [w.buf for w in work]
    assert b"controls/Controls.dll\0" in package(mods, rows, blobs)[0]
    mods[1]["media"] = "../Controls.dll"
    with pytest.raises(ValueError, match="bad module name"):
        package(mods, rows, blobs)
    struct.pack_into("<II", raw, OPT+104, 0x2080, 40)
    res.write_bytes(raw)
    with pytest.raises(ValueError, match="resource-only"):
        prepare([exe, res], tmp_path/"bad")


@pytest.mark.parametrize("kind", ["seh", "cxx"])
def test_large_exception_owner(kind):
    body = f"xb_{kind}_body_00101000"
    src = ['#include "xb_rt.h"', f"static void {body}(XbCpu *, u32);",
           f"const int xb_{kind}_owner_00101000 = 0;",
           f"void xb_fn_00101000(XbCpu *c) {{ {body}(c, 0x00101000u); }}",
           f"static void {body}(XbCpu *c, u32 entry)", "{", "    XB_ENTER(c);",
           "    switch (entry) {", "    case 0x101000u: goto L_00101000;",
           "    case 0x101200u: goto L_00101200;", "    default: xb_trap(c, entry, 6u); return;",
           "    }", "L_00101000:", *(["    eax++;"]*512), "L_00101200:",
           "    esp += 4u; goto xb_out;", "xb_out:", "    XB_SAVE(c);", "}"]
    parts = list(units(0x101000, "\n".join(src)))
    assert len(parts) == 5 and max(map(len, parts)) <= 400
    assert "case 0x101200u: pc = 513u; break;" in "\n".join(parts[-1])
    assert "    case 513u: goto step_512;" in parts[3]


def test_wasapi_startup_excluded_before_first_submit():
    mix = (build.RUNTIME/"audio/w32_mix.c").read_text().split("void w_audio(u32 ms)", 1)[1]
    sequence = ["w_headless || w_replaying || w_playback", "if (!attempted)",
                "begin=w_host_begin()", "output=audio_out_open(hz)", "w_host_end(begin)", "audio_out_put("]
    assert [mix.index(s) for s in sequence] == sorted(mix.index(s) for s in sequence)
    clock = (build.RUNTIME/"core/w32_clock.c").read_text()
    assert "host_fixed_clock() || w_replaying ? 0" in clock
    pause = clock.split("void w_host_end(u64 begin)", 1)[1].split("\n}", 1)[0]
    assert "begin>100000" in pause and "w_clock_resume();" in pause
