/* Synthetic PE32 entry, no graphics or device imports. */
#include "w32_fixture.h"
#include "base.h"

void xb_fn_00101000(XbCpu *c)
{
    const char *pack=host_arg("--expect");
    CHECK(pack);
    CHECK(!!w_export(w_module("ddraw"),"DirectDrawCreate")==!strcmp(pack,"ddraw"));
    CHECK(!!w_export(w_module("DSOUND.dll"),"DirectSoundCreate")==!strcmp(pack,"audio"));
    CHECK(!!w_export(w_module("DINPUT"),"DirectInputCreateA")==!strcmp(pack,"input"));
    CHECK(!!w_export(w_module("gdi32"),"BitBlt")==!strcmp(pack,"gdi"));
    CHECK(!!w_export(w_module("wsock32"),"bind")==!strcmp(pack,"net"));
    CHECK(w_export(w_module("winmm"),"timeGetTime"));
    CHECK(w_export(w_module("user32"),"PeekMessageA"));
    CHECK(w_imports_count==1);
    c->esp-=4;
    wr32(c->esp,W_END);
    xb_import(c,w_imports(0)->slot,17);
    CHECK(c->eax==1);
    u32 msg=w_alloc(28);
    w_apply(0,4,1);
    CHECK(w_message(A_GetKeyState,ARGS('A')));
    CHECK(w_message(A_PeekMessageA,ARGS(msg,0,0,0,1)) && rd32(msg+4)==0x100 && rd32(msg+8)=='A');
    w_apply(1,0,5);
    CHECK(w_message(A_PeekMessageA,ARGS(msg,0,0,0,1)) && rd32(msg+4)==0x200 && rd32(msg+20)==325);
    w_focus(0);
    CHECK(!w_message(A_GetKeyState,ARGS('A')));
    w_advance(2);
    CHECK(!w_samples && w_pcm_hash==2166136261u);
    w_abi(c,0,0);
}
