"""Real offscreen WGL via the PE32 ABI. Private media supplies names only.
Nearest existing: test_w32_stage exercises the GDI software presenter.
"""
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys

import pytest
from test_w32_port import HERE, TOOLS, Writer, build, compilers, image

pytestmark = pytest.mark.skipif(sys.platform != "win32", reason="Windows OpenGL required")

CONDITIONAL = {"glColorTableEXT", "glPointParametersfEXT", "wglSwapIntervalEXT"}


def registry():
    root = build.RUNTIME/"gl"
    names = re.findall(r"GL_CALL\((\w+),", (root/"gl11.inc").read_text())
    assert len(set(names)) == len(names) == 336
    names += re.findall(r"API\(opengl32, (w?gl\w+),", (root/"api.inc").read_text())
    names += re.findall(r"GL_EXT\((\w+),", (root/"extensions.inc").read_text())
    assert len(set(names)) == len(names)
    return set(names)


def test_gl_plan(tmp_path):
    assert build.select_packs([dict(dll="OPENGL32.DLL", name="glClear")]) == ["gl"]
    assert build.select_packs([], "opengl32") == ["gl"]
    assert build.select_packs([dict(dll="gdi32.dll", name="SwapBuffers")]) == ["gdi"]
    assert "gl" not in build.select_packs([dict(dll="KERNEL32.dll", name="GetProcAddress")])
    for names in ("ddraw,audio,input", "ddraw,audio,gdi,net", "d3d7,gdi,avi,audio,input",
                  "ddraw,wr3fix,cdaud,dplayx", "d3d9,ddraw,gdi,net,audio,input",
                  "d3dx9,gdi,net,input,audio", "d3d7,input,audio,gdi,net", "ddraw,d3dx9,audio,gdi,net"):
        assert all(p.parent.name != "gl" for p in build.runtime([names]))
        assert "gl/" not in build.registration([names])
    assert CONDITIONAL <= registry()
    if not os.getenv("W32_Q2TEST"):
        return
    media = Path(os.environ["W32_Q2TEST"])
    cmd = [sys.executable, TOOLS/"gen_win32_x86.py", media/"q2test.exe", "--plan-only",
           "--out", tmp_path/"unused", "--dll", media/"ref_soft.dll", "--dll", media/"gamex86.dll",
           "--packs", "ddraw,dsound"]
    soft = ["ddraw", "audio", "gdi", "net"]
    assert json.loads(subprocess.check_output(cmd))["packs"] == soft
    selected = cmd+["--dll", media/"ref_gl.dll", "--packs", "opengl32"]
    assert json.loads(subprocess.check_output(selected))["packs"] == soft+["gl"]
    assert not (tmp_path/"unused").exists()


def lookup_checks():
    names = registry()
    checks = []
    if os.getenv("W32_Q2TEST"):
        import pefile
        path = Path(os.environ["W32_Q2TEST"])/"ref_gl.dll"
        raw = path.read_bytes()
        names = {s.decode() for s in re.findall(rb"\b(w?gl[A-Z]\w+)\0", raw)}
        assert len(names-CONDITIONAL) == 357 and CONDITIONAL <= names <= registry()
        with pefile.PE(data=raw) as pe:
            for dll in pe.DIRECTORY_ENTRY_IMPORT:
                for row in dll.imports:
                    checks.append('CHECK(w_export(w_module("%s"),"%s"));' %
                                  (dll.dll.decode(), row.name.decode()))
    checks += ['CHECK(CALL(GetProcAddress,lib,w_string("%s"))==(0x90000000u|A_%s));' % (name, name)
               for name in sorted(names)]
    return "\n".join(checks)


ENTRY = r"""
#include "w32_fixture.h"
#include "w32_calls.h"
#include "w32_history.h"
#include "present_cpu.h"
#include <windows.h>
#include <GL/gl.h>

static u32 bits(float f) { u32 v; memcpy(&v,&f,4); return v; }

/* Microsoft's generic GL 1.1 rasterizer rounds 255*255/256 to 254.
 * Accept that endpoint only. Rewind still checks every byte exactly. */
static int color(u32 pixel,u32 expected)
{
    return !(pixel&~expected&0xffffffu) && (pixel&0xfefefeu)==(expected&0xfefefeu);
}

static void quad(u32 begin,float z)
{
    static const float xy[]={-0.5f,-0.5f,0.5f,-0.5f,0.5f,0.5f,-0.5f,0.5f};
    invoke(begin,ARGS(GL_QUADS),1,0);
    for (u32 i=0;i<8;i+=2) {
        CALL(glTexCoord2f,bits(xy[i]+0.5f),bits(xy[i+1]+0.5f));
        CALL(glVertex3f,bits(xy[i]),bits(xy[i+1]),bits(z));
    }
    CALL(glEnd,0);
}

void xb_fn_00101000(XbCpu *c)
{
    w_width=64; w_height=48;
    if (host_arg("--present-check") && !w_replaying) {
        CHECK(w_headless && cpu_present_open() && cpu_present_thread_start(1));
    }
    u32 lib=CALL(LoadLibraryA,w_string("opengl32.dll"));
    CHECK(lib && lib==w_module("OPENGL32"));
    #include "checks.inc"
    #include "names.inc"
    u32 begin=CALL(GetProcAddress,lib,w_string("glBegin"));
    CHECK(!CALL(wglGetProcAddress,w_string("glBegin")));
    u32 dc=CALL(GetDC,0),p=w_alloc(256);
    CHECK(dc && !CALL(wglCreateContext,dc));
    wr16(p,40); wr16(p+2,1);
    CHECK(CALL(ChoosePixelFormat,dc,p)==1 && CALL(wglChoosePixelFormat,dc,p)==1);
    CHECK(CALL(DescribePixelFormat,dc,1,40,p)==1 && rd8(p+23)>=16);
    CHECK(CALL(SetPixelFormat,dc,1,p)==1 && CALL(wglGetPixelFormat,dc)==1);
    CHECK(!CALL(wglSetPixelFormat,dc,1,p));
    u32 rc=CALL(wglCreateContext,dc),rc2=CALL(wglCreateContext,dc);
    CHECK(rc && rc2 && rc!=rc2 && CALL(wglShareLists,rc,rc2));
    CHECK(CALL(wglMakeCurrent,dc,rc) && CALL(wglGetCurrentContext,0)==rc);
    CHECK(CALL(wglGetCurrentDC,0)==dc && !CALL(wglGetProcAddress,w_string("glMissing")));
    CHECK(CALL(wglGetProcAddress,w_string("glBegin"))==begin);
    CHECK(CALL(wglGetProcAddress,w_string("wglSwapIntervalEXT"))==(0x90000000u|A_wglSwapIntervalEXT));
    CHECK(CALL(wglSwapIntervalEXT,1) && CALL(wglGetSwapIntervalEXT,0)==1);
    CHECK(CALL(wglSwapIntervalEXT,0));
    u32 vendor=CALL(glGetString,GL_VENDOR);
    CHECK(vendor && *w_str(vendor) && CALL(glGetString,GL_VENDOR)==vendor);
    fprintf(stderr,"WGL renderer=%s\n",w_str(CALL(glGetString,GL_RENDERER)));
    CALL(glDrawBuffer,GL_BACK);
    CALL(glReadBuffer,GL_BACK);
    CALL(glGetBooleanv,GL_DOUBLEBUFFER,p);
    CHECK(rd8(p)==1);
    CALL(glGetIntegerv,GL_DRAW_BUFFER,p);
    CHECK(rd32(p)==GL_BACK);
    CALL(glViewport,0,0,64,48);
    CALL(glGetIntegerv,GL_VIEWPORT,p);
    CHECK(rd32(p+8)==64 && rd32(p+12)==48);
    CALL(glMatrixMode,GL_PROJECTION);
    CALL(glLoadIdentity,0);
    CALL(glOrtho,0,0xbff00000,0,0x3ff00000,0,0xbff00000,0,0x3ff00000,0,0xbff00000,0,0x3ff00000);
    CALL(glMatrixMode,GL_MODELVIEW);
    CALL(glGetFloatv,GL_MODELVIEW_MATRIX,p);
    CHECK(rd32(p)==bits(1) && rd32(p+60)==bits(1));
    CALL(glLoadMatrixf,p);
    CALL(glGenTextures,1,p);
    u32 texture=rd32(p);
    CHECK(texture);
    CALL(glBindTexture,GL_TEXTURE_2D,texture);
    CALL(glTexParameteri,GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
    CALL(glTexParameteri,GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
    wr32(p,0xff0000ff); wr32(p+4,0xff00ff00); wr32(p+8,0xffff0000); wr32(p+12,0xffffffff);
    CALL(glTexImage2D,GL_TEXTURE_2D,0,GL_RGBA,2,2,0,GL_RGBA,GL_UNSIGNED_BYTE,p);
    CALL(glGetLevelParameteriv,GL_TEXTURE_2D,0,GL_TEXTURE_WIDTH,p);
    CHECK(rd32(p)==2);
    CHECK(CALL(wglMakeCurrent,dc,rc2) && CALL(glIsTexture,texture));
    CHECK(CALL(wglMakeCurrent,dc,rc) && CALL(wglDeleteContext,rc2));
    CALL(glEnable,GL_DEPTH_TEST);
    CALL(glDepthFunc,GL_LESS);
    CHECK(!CALL(glGetError,0));
    CALL(glEnable,0xffffffffu);
    CHECK(CALL(glGetError,0)==GL_INVALID_ENUM && !CALL(glGetError,0));
    for (u32 frame=1;frame<=5;++frame) {
        CALL(glClearColor,0,0,bits(frame%2 ? 1.0f : 0.0f),bits(1));
        invoke(w_imports(1)->slot,ARGS(GL_COLOR_BUFFER_BIT|GL_DEPTH_BUFFER_BIT),1,1);
        CALL(glEnable,GL_TEXTURE_2D);
        CALL(glColor3f,bits(1),bits(1),bits(1));
        quad(begin,0.5f);
        CALL(glDisable,GL_TEXTURE_2D);
        CALL(glColor3ub,255,0,255);
        quad(begin,-0.5f);
        CALL(glReadPixels,20,16,1,1,GL_RGBA,GL_UNSIGNED_BYTE,p);
        CHECK(color(rd32(p),255));
        CHECK(!CALL(glGetError,0));
        CHECK(frame%2 ? CALL(wglSwapBuffers,dc) : CALL(SwapBuffers,dc));
        if (!w_replaying) fprintf(stderr,"GL returned=%08x\n",w_picture());
        CHECK(w_frames==frame && w_display.width==64 && w_display.height==48);
        CHECK(w_display.pixels[0]==(frame%2 ? 255u : 0u));
        CHECK(color(w_display.pixels[31*64+20],0xff0000) && color(w_display.pixels[31*64+44],0x00ff00));
        CHECK(color(w_display.pixels[16*64+20],0x0000ff) && color(w_display.pixels[16*64+44],0xffffff));
    }
    const float verts[]={-1,-1,1,-1,0,1};
    memcpy(w_ptr(p,sizeof verts,1),verts,sizeof verts);
    CALL(glVertexPointer,2,GL_FLOAT,0,p);
    CALL(glEnableClientState,GL_VERTEX_ARRAY);
    CALL(glGetPointerv,GL_VERTEX_ARRAY_POINTER,p+64);
    CHECK(rd32(p+64)==p);
    CALL(glClear,GL_COLOR_BUFFER_BIT|GL_DEPTH_BUFFER_BIT);
    CALL(glDrawArrays,GL_TRIANGLES,0,3);
    CALL(glReadPixels,32,24,1,1,GL_RGB,GL_UNSIGNED_BYTE,p+64);
    CHECK(color(rd32(p+64),0xff00ff));
    CALL(glClear,GL_COLOR_BUFFER_BIT|GL_DEPTH_BUFFER_BIT);
    wr32(p+32,0x020100);
    CALL(glDrawElements,GL_TRIANGLES,3,GL_UNSIGNED_BYTE,p+32);
    CALL(glReadPixels,32,24,1,1,GL_RGB,GL_UNSIGNED_BYTE,p+64);
    CHECK(color(rd32(p+64),0xff00ff) && !CALL(glGetError,0));
    CALL(glPixelStorei,GL_PACK_ALIGNMENT,8);
    CALL(glPixelStorei,GL_PACK_ROW_LENGTH,3);
    CALL(glPixelStorei,GL_PACK_SKIP_ROWS,1);
    CALL(glPixelStorei,GL_PACK_SKIP_PIXELS,1);
    memset(w_ptr(p+96,64,1),0xcd,64);
    CALL(glReadPixels,32,24,1,2,GL_RGB,GL_UNSIGNED_BYTE,p+96);
    CHECK(rd32(p+96)==0xcdcdcdcdu && color(rd32(p+115),0xff00ff) && color(rd32(p+131),0xff00ff) && rd8(p+118)==0xcd && rd8(p+134)==0xcd);
    CHECK(CALL(wglMakeCurrent,0,0) && !CALL(wglGetCurrentContext,0));
    CHECK(CALL(wglDeleteContext,rc) && !CALL(wglMakeCurrent,dc,rc));
    CHECK(CALL(ReleaseDC,0,dc));
    if (cpu_present_threaded()) { Sleep(100); cpu_present_report(); }
    fprintf(stderr,"GL fixture complete\n");
    w_abi(c,0,0);
}
"""


def test_gl_offscreen(tmp_path, compilers):
    ws = image(tmp_path, [("opengl32.dll", "glClear"), ("gdi32.dll", "SwapBuffers")])
    packs = build.select_packs(ws.info["imports"])
    assert packs == ["gdi", "gl"]
    writer = Writer(tmp_path/"src")
    writer.tables(ws, [ws.info["entry"]], Path("sample.exe"))
    (tmp_path/"entry.c").write_text(ENTRY)
    checks = lookup_checks().splitlines()
    (tmp_path/"checks.inc").write_text("\n".join(checks[:300]))
    (tmp_path/"names.inc").write_text("\n".join(checks[300:]))
    for name in ("w32_fixture.h", "w32_calls.h"):
        shutil.copy2(HERE/name, tmp_path)
    sources = build.runtime(packs)+[tmp_path/"entry.c", *(tmp_path/"src"/n for n in writer.hashes)]
    media = tmp_path/"media"
    media.mkdir()
    shutil.copy2(tmp_path/"image.bin", media/"sample.exe")
    hashes = set()
    for out, binary in compilers(tmp_path, packs, sources, graphics=True):
        run = subprocess.run([binary, "--headless", "--fixed-clock", "1", "--addons", "off",
                              "--history-test", "4,1", "--image", tmp_path/"image.bin",
                              "--media", media, "--save", out/"save"], capture_output=True, text=True, timeout=45)
        assert run.returncode == 0 and "GL fixture complete" in run.stderr, run.stderr
        assert "hook_count=0" in run.stderr and "preview cancelled frame=4" in run.stderr
        assert "rewind committed frame=1" in run.stderr
        frames = re.findall(r"frame=\d+ size=64x48 .*?xrgb=(\w+)", run.stderr)
        assert len(frames) == 8 and frames[1:4] == frames[4:7] and frames[0] != frames[1], run.stderr
        assert set(frames) == {"49eec5c5", "719fddc5"}
        hashes.add(tuple(frames))
        print(out.name, run.stderr)
        for flags in (["--wall-clock", "--warp", "--present-check", "on"], ["--wall-clock", "--trace-route"]):
            live = subprocess.run([binary, "--headless", *flags, "--addons", "off",
                                   "--history-test", "4,1", "--image", tmp_path/"image.bin",
                                   "--media", media, "--save", out/"live"], capture_output=True, text=True, timeout=45)
            assert live.returncode == 0 and "headless wall clock" in live.stderr, live.stderr
            assert "rewind committed frame=1" in live.stderr and "pcm=811c9dc5" in live.stderr
            # The first frame-4 swap parks before returning. The committed
            # frame-1 swap returns in its place. Check both sides of the seek.
            returned = re.findall(r"GL returned=(\w+)", live.stderr)
            assert returned == re.findall(r"GL returned=(\w+)", run.stderr) == frames[:3]+frames[:1]+frames[4:], live.stderr
            if "--present-check" in flags:
                assert re.search(r"[1-9]\d* of them new frames \(8 posted\), 0 torn, 0 not the newest", live.stdout), live.stdout
                print(out.name, live.stdout)
            print(out.name, flags, frames)
    assert len(hashes) == 1


@pytest.mark.parametrize("pack", ["gdi", "gl"])
def test_gl_link_isolation(tmp_path, compilers, pack):
    import pefile
    ws = image(tmp_path)
    writer = Writer(tmp_path/"src")
    writer.tables(ws, [ws.info["entry"]], Path("sample.exe"))
    (tmp_path/"entry.c").write_text(r"""
#include "w32_fixture.h"
#include "w32_calls.h"
void xb_fn_00101000(XbCpu *c)
{
    u32 dc=CALL(GetDC,0),p=w_alloc(40);
    wr16(p,40); wr16(p+2,1);
    CHECK(CALL(ChoosePixelFormat,dc,p)==1 && CALL(SetPixelFormat,dc,1,p));
    CHECK(CALL(GetPixelFormat,dc)==1 && !CALL(SwapBuffers,dc));
    CHECK(w_export(w_module("gdi32"),"SwapBuffers"));
#ifdef W32_TEST_GL
    CHECK(w_export(w_module("opengl32"),"glBegin"));
    CHECK(!w_export(w_module("gdi32"),"BitBlt"));
#else
    CHECK(!w_module("opengl32"));
    CHECK(w_export(w_module("gdi32"),"BitBlt"));
#endif
    w_abi(c,0,0);
}
""")
    for name in ("w32_fixture.h", "w32_calls.h"):
        shutil.copy2(HERE/name, tmp_path)
    src = build.runtime([pack])+[tmp_path/"entry.c", *(tmp_path/"src"/n for n in writer.hashes)]
    for out, binary in compilers(tmp_path, [pack], src, matrix=False):
        with pefile.PE(str(binary), fast_load=True) as pe:
            pe.parse_data_directories(directories=[pefile.DIRECTORY_ENTRY["IMAGE_DIRECTORY_ENTRY_IMPORT"]])
            assert any(d.dll.lower() == b"opengl32.dll" for d in pe.DIRECTORY_ENTRY_IMPORT) == (pack == "gl")
        (out/"media").mkdir()
        shutil.copy2(tmp_path/"image.bin", out/"media/sample.exe")
        shutil.copy2(tmp_path/"image.bin", out)
        run = subprocess.run([binary, "--headless", "--addons", "off"], cwd=out,
                             capture_output=True, text=True, timeout=30)
        assert run.returncode == 4 and "W32 exit=0 frames=0" in run.stderr, run.stderr
