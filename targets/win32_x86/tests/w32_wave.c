/* Headless WARP and generated register continuations, synthetic guest only. */
#include "w32_fixture.h"
#include "w32_calls.h"
#include "w32_fast.h"
#include "w32_threads.h"
#include "d3d9/dx9.h"

extern FFTexture n_cache[W_OBJECTS];
static u32 phase;

void xb_fn_00101040(XbCpu *c)
{
    /* Observe the parked fiber and change a register before it resumes. */
    XbCpu *main_cpu=&threads[0].cpu;
    if (!phase) {
        CHECK(main_cpu->eax==610 && main_cpu->ecx==1);
        main_cpu->eax=700;
    } else {
        CHECK(main_cpu->eax==42 && w_backs==1);
        main_cpu->eax=43;
        wr32(0x102000,1);
    }
    CHECK(w_callback(0x101900,NULL,0,0)==42);
    ++phase;
    w_abi(c,0,1);
}

static void fibers(void)
{
    CHECK(w_callback(0x101100,NULL,0,0)==1220);
    if (host_fixed_clock()) {
        CHECK(CALL(CreateThread,0,0,0x101040,0,0,0));
        w_backs=2047;
        CHECK(w_callback(0x101100,NULL,0,0)==1310 && phase==1);
        CHECK(CALL(CreateThread,0,0,0x101040,0,0,0));
        w_backs=0;
        CHECK(w_callback(0x101500,NULL,0,0)==43 && phase==2);
    }
}

static void shaders(u32 d,u32 out)
{
    u32 tokens[]={0xffff0101,81,0xa00f0000,0,0,0,0x3f800000,1,0x800f0000,0xa0e40000,65535};
    u32 p=w_alloc(sizeof tokens);
    memcpy(w_ptr(p,sizeof tokens,1),tokens,sizeof tokens);
    FFProgram *programs[160];
    u32 va[160];
    for (u32 i=0;i<160;++i) {
        wr32(p+12,0x3f000000+i*32768);
        CHECK(!METHOD(d,106,p,out));
        va[i]=rd32(out);
        WObject *o=n_obj(va[i]);
        CHECK(o==w_object(va[i],N_PS) && !w_lookup_object(va[i]+1));
        programs[i]=n_program(o);
        CHECK(programs[i] && programs[i]->ps);
        for (u32 j=0;j<i;++j) CHECK(programs[i]!=programs[j]);
    }
    CHECK(!w_lookup_object(UINT32_MAX) && !w_lookup_object(0));
    for (u32 i=0;i<160;++i) {
        CHECK(n_program(n_obj(va[i]))==programs[i]);
        CHECK(!ZERO(va[i],2) && !w_lookup_object(va[i]));
    }
}

static void dynamic_texture(u32 d,u32 p)
{
    CHECK(!METHOD(d,23,4,4,1,0x200,21,0,p,0));
    u32 va=rd32(p);
    WObject *o=n_obj(va);
    FFTexture *tex=n_cache+(o-w_objects);
    ID3D11ShaderResourceView *last=NULL;
    for (u32 i=0;i<3;++i) {
        CHECK(!METHOD(va,19,0,p,0,0));
        wr32(rd32(p+4),0xff000011+i);
        CHECK(!METHOD(va,20,0));
        FFImage image;
        CHECK(n_upload(o,tex,&image));
        CHECK(tex->srv && (!last || last==tex->srv));
        if (!last) { last=tex->srv; ID3D11ShaderResourceView_AddRef(last); }
    }
    FF_DROP(last);
    CHECK(!ZERO(va,2));
}

static void stretch(u32 d,u32 p)
{
    CHECK(!METHOD(d,23,4,4,1,1,21,0,p,0));
    u32 t=rd32(p);
    CHECK(!METHOD(t,18,0,p));
    u32 from=rd32(p);
    CHECK(!METHOD(d,23,8,8,1,1,21,0,p,0));
    u32 u=rd32(p);
    CHECK(!METHOD(u,18,0,p));
    u32 to=rd32(p);
    CHECK(!METHOD(d,35,from,0,0xff000000));
    wr32(p,0); wr32(p+4,0); wr32(p+8,2); wr32(p+12,4);
    CHECK(!METHOD(d,35,from,p,0xffffffff));
    CHECK(!METHOD(d,34,from,0,to,0,2));
    if (!host_fixed_clock() && !w_trace) CHECK(!rd32(n_obj(t)->data) && !rd32(n_obj(u)->data));
    CHECK(!METHOD(u,19,0,p,0,16));
    u32 addr=rd32(p+4);
    CHECK(rd32(addr)==0xffffffff && rd32(addr+12)==0xffbfbfbf && rd32(addr+16)==0xff404040);
    CHECK(!METHOD(u,20,0));
    CHECK(!ZERO(from,2) && !ZERO(to,2) && !ZERO(t,2) && !ZERO(u,2));
}

/* A nonzero index minimum and signed base must cancel. Exercise both
 * index widths, stream range checks and a fixed-function stream layout. */
static void geometry(u32 d,u32 p,u32 v)
{
    CHECK(!METHOD(d,26,96,0,0,0,p,0));
    u32 vb=rd32(p);
    CHECK(!METHOD(vb,11,0,96,p,0));
    memcpy(w_ptr(rd32(p),96,1),w_ptr(v,96,0),96);
    CHECK(!ZERO(vb,12) && !METHOD(d,100,0,vb,0,24));
    CHECK(!METHOD(d,81,5,0,2) && METHOD(d,81,5,1,2));
    for (u32 width=2;width<=4;width+=2) {
        CHECK(!METHOD(d,27,width*5,0,width==2 ? 101 : 102,0,p,0));
        u32 ib=rd32(p);
        CHECK(!METHOD(ib,11,0,width*5,p,0));
        for (u32 k=1;k<=4;++k) {
            if (width==2) wr16(rd32(p)+k*width,k);
            else wr32(rd32(p)+k*width,k);
        }
        CHECK(!ZERO(ib,12) && !METHOD(d,104,ib));
        CHECK(METHOD(d,82,5,UINT32_MAX,1,3,1,2));
        CHECK(!METHOD(d,43,0,0,1,0xff000000,0,0));
        CHECK(!METHOD(d,82,5,UINT32_MAX,1,4,1,2));
        CHECK(!METHOD(d,104,0) && !ZERO(ib,2));
    }
    CHECK(!METHOD(d,100,0,0,0,0) && !ZERO(vb,2));
}

static void resident(u32 d,u32 back,u32 p)
{
    CHECK(!METHOD(d,23,4,4,1,1,21,0,p,0));
    u32 tex=rd32(p),data=n_obj(tex)->data;
    CHECK(!METHOD(tex,18,0,p));
    u32 view=rd32(p);
    CHECK(!METHOD(d,37,0,view) && !METHOD(d,43,0,0,1,0xff3377aa,0,0));
    CHECK(!METHOD(d,37,0,back) && !ZERO(view,2));
    CHECK(!METHOD(d,65,0,tex) && !METHOD(d,57,22,1));
    CHECK(!METHOD(d,89,0x104) && !METHOD(d,67,0,1,2));
    float quad[][6]={{-1,-1,.5f,1,0,0},{321,-1,.5f,1,0,0},
        {-1,481,.5f,1,0,0},{321,481,.5f,1,0,0}};
    u32 v=w_alloc(sizeof quad);
    memcpy(w_ptr(v,sizeof quad,1),quad,sizeof quad);
    CHECK(!ZERO(d,41) && !METHOD(d,43,0,0,1,0xff000000,0,0));
    CHECK(!METHOD(d,83,5,2,v,24));
    geometry(d,p,v);
    CHECK(!ZERO(d,42));
    int capture=host_fixed_clock() || w_trace;
    /* A capture needs the backbuffer at Present. Offscreen RAM stays
     * untouched in every clock mode until the first explicit lock. */
    CHECK(!rd32(data) && n_gpu_dirty(n_obj(tex)));
    CHECK(!METHOD(tex,19,0,p,0,16) && rd32(rd32(p+4))==0xff3377aa && !METHOD(tex,20,0));
    u32 addr=n_obj(back)->data;
    wr32(addr,0xdeadbeef);
    CHECK(!METHOD(d,17,0,0,0,0));
    if (host_arg("--history-test") && !w_gpu_pending()) CHECK(w_display.pixels[0]==0x3377aa);
    else CHECK(w_gpu_pending()==!capture);
    CHECK(rd32(addr)==(capture ? 0x3377aau : 0xdeadbeefu));
    CHECK(!METHOD(back,13,p,0,16) && rd32(addr)==0x3377aa);
    CHECK(!METHOD(d,17,0,0,0,0) && !w_gpu_pending());
    CHECK(!ZERO(back,14));
    CHECK(w_display.pixels[0]==0x3377aa && !w_display.pixels[639]);
    CHECK(w_picture()==w_hash(2166136261u,w_display.pixels,640*480*4));
    fprintf(stderr,"wave hash=%08x\n",w_picture());
}

void xb_fn_00101000(XbCpu *c)
{
    if (!w_trace) fibers();
    u32 api=CALL(Direct3DCreate9,31),p=w_alloc(64);
    u32 pp[]={640,480,22,1,0,0,1,0,1,0,0,0,0,0};
    memcpy(w_ptr(p,sizeof pp,1),pp,sizeof pp);
    c->fcw=0x27f;
    u32 preserve=host_fixed_clock() ? 2u : 0u;
    CHECK(!METHOD(api,16,0,1,0,64|preserve,p,p+56));
    CHECK(c->fcw==(preserve ? 0x27fu : 0x7fu));
    u32 d=rd32(p+56);
    CHECK(!METHOD(d,38,0,p));
    u32 back=rd32(p);
    shaders(d,p);
    dynamic_texture(d,p);
    stretch(d,p);
    resident(d,back,p);
    CHECK(g_gfx.warp && g_gfx.headless && !g_gfx.swap);
    w_abi(c,0,0);
}
