#include "play_stats.h"
#include "w32_history.h"
#include "w32.h"
#include "w32_windows.h"
#include "present_cpu.h"
#include "frame_diag.h"
#include "d3d_common/ffp.h"
#include "scrub_pick_int.h"

u32 w_frames,w_nonblank;
Picture w_display;
static int gpu_frame,pending,async_identity;
static u8 *packed,entries[1024];
static u32 colors[256],picture,direct;

const u8 *w_indexed(u32 out[256])
{
    memcpy(out,colors,sizeof colors);
    return direct ? NULL : packed;
}

/* Direct frames have a zero index plane. FNV-1a over zero bytes is a
 * modular power, independent of the XRGB data that we still hash in full. */
static u32 zero_index(u32 n)
{
    u32 hash=2166136261u;
    for (u32 factor=16777619u;n;n>>=1,factor*=factor)
        if (n&1) hash*=factor;
    return hash;
}

static u32 index_check(void)
{
    u32 n=w_display.width*w_display.height;
    u32 hash=w_hash(2166136261u,entries,1024);
    for (u32 i=0;i<n/4;++i) {
        u32 word;
        memcpy(&word,packed+4*i,4);
        hash=(hash^word)*16777619u;
    }
    return w_hash(hash,packed+(n&~3u),n%4);
}

void w_async_identity(void)
{
    /* GPU presents only. Locked surfaces, CPU frames and old recordings retain
     * their pixel checks, even in a session containing async presents. */
    async_identity=w_playback ? session_marked("w32gpu1") : pending;
}

u32 w_session_picture(void)
{
    /* A live GPU recording has no synchronous pixel hash. Keep its
     * presentation identity comparable with full-readback playback. */
    if (async_identity) {
        u32 frame[]={w_display.addr,w_display.width,w_display.height,w_display.site};
        return w_hash(2166136261u,frame,sizeof frame);
    }
    return !direct && (host_fixed_clock() || w_trace) ? index_check() : picture;
}

/* Copy a direct frame and hash it as w_hash would. Its top bytes are zero,
 * which only multiplies, so that step joins the one before it. */
static u32 direct_frame(u32 *frame,const u8 *source,u32 width,u32 height,int bottom_up,u32 *varied)
{
    const u32 prime=16777619u;
    u32 hash=2166136261u,first=0,other=0;
    for (u32 y=0;y<height;++y) {
        const u8 *row=source+4ull*width*(bottom_up ? height-1-y : y);
        for (u32 x=0;x<width;++x) {
            u32 i=y*width+x,v;
            memcpy(&v,row+4*x,4);
            v&=0xffffff;
            if (!i) first=v;
            frame[i]=v;
            other|=v^first;
            hash=(hash^(v&255))*prime;
            hash=(hash^((v>>8)&255))*prime;
            hash=(hash^(v>>16))*(prime*prime);
        }
    }
    *varied=other;
    return hash;
}

static char shot[32];
static int flips;

static void present(u32 addr,u32 width,u32 height,u32 pitch,const u8 *indices,const u8 *p,int duplicate,int bottom_up)
{
    async_identity=pending=flips=0;
    u32 n=width*height;
    if (width!=w_display.width || height!=w_display.height) {
        w_display.width=width; w_display.height=height;
        w_display.pixels=realloc(w_display.pixels,n*4);
        packed=realloc(packed,n);
        if (!w_display.pixels || !packed) w_fail("frame allocation",width);
    } else if (!duplicate && !direct && p && !memcmp(entries,p,sizeof entries)) {
        u32 y=0;
        if (width==pitch) {
            if (!memcmp(packed,indices,n)) return;
        } else {
            while (y<height && !memcmp(packed+y*width,indices+y*pitch,width)) ++y;
            if (y==height) return;
        }
    }
    direct=!p;
    if (!p) {
        memset(packed,0,n);
        memset(entries,0,sizeof entries);
        p=entries;
    } else if (width==pitch) memcpy(packed,indices,n);
    else for (u32 y=0;y<height;++y) memcpy(packed+y*width,indices+y*pitch,width);
    if (!direct) memcpy(entries,p,sizeof entries);
    for (u32 i=0;i<256;++i) colors[i]=(u32)p[i*4]<<16 | (u32)p[i*4+1]<<8 | p[i*4+2];
    w_display.addr=addr; w_display.site=w_thread->site;
    u32 *frame=w_display.pixels,first=colors[packed[0]],varied=0;
    u32 hash=0;
    if (direct) hash=direct_frame(frame,indices,width,height,bottom_up,&varied);
    else for (u32 i=0;i<n;++i) {
        frame[i]=colors[packed[i]];
        varied|=frame[i]^first;
    }
    ++w_frames;
    if (varied) ++w_nonblank;
    if (host_fixed_clock() || w_trace) {
        picture=direct ? hash : w_hash(2166136261u,frame,n*4);
        if (!w_replaying) fprintf(stderr,"frame=%u size=%ux%u index=%08x palette=%08x xrgb=%08x nonblank=%u ms=%u audio=%08x samples=%llu\n",
                w_frames,width,height,direct ? zero_index(n) : w_hash(2166136261u,packed,n),w_hash(2166136261u,p,1024),
                picture,varied!=0 ? 1u : 0u,w_ms,w_pcm_hash,w_samples);
    } else {
        /* Compact replay check. Adjacent frames are compared byte-for-byte
         * above, and commit additionally checks every cached output pixel. */
        picture=direct ? hash : index_check();
    }
    /* An offscreen presenter can also consume frames on its own thread. */
    if (!w_replaying && (!w_headless || cpu_present_threaded())) {
        if (!host_fixed_clock()) w_frame_time();
        u64 begin=w_host_begin();
        if (gpu_frame) { present_show(); play_stats_shown(); }
        else {
            u32 screen=height*4/3; /* the part a 4:3 frame shows */
            if (g_gfx.wide_k<=1 || screen>width) screen=width;
            cpu_present_post_wide(w_pointer_frame(frame,width,height),width,height,w_frames,screen);
        }
        w_host_end(begin);
        w_mode_shape(width,height);
        if (!gpu_frame) w_present_pick();
    }
}

void w_present_gpu(u32 addr,u32 width,u32 height,const u32 *xrgb)
{
    if (!xrgb) {
        if (width!=w_display.width || height!=w_display.height) {
            w_display.pixels=realloc(w_display.pixels,(size_t)width*height*4);
            packed=realloc(packed,(size_t)width*height);
            if (!w_display.pixels || !packed) w_fail("GPU frame allocation",width);
            memset(packed,0,(size_t)width*height);
            memset(w_display.pixels,0,(size_t)width*height*4);
        }
        w_display=(Picture){w_display.pixels,width,height,addr,w_thread->site};
        async_identity=picture=0; direct=pending=flips=1;
        ++w_frames;
        if (w_headless && !w_replaying) fprintf(stderr,"frame=%u ms=%u\n",w_frames,w_ms);
        if (*shot && !w_replaying) {
            int ok=0;
            ok=w_has_d3d_common && (g_gfx.frame_w!=width || g_gfx.frame_h!=height) && ff_shot(shot);
            if (!ok && !console_capture_bmp(shot)) w_fail("scripted capture",w_frames);
            *shot=0;
        }
        if (w_headless || w_replaying) return;
        w_frame_time();
        u64 begin=w_host_begin();
        present_show();
        play_stats_shown();
        if (w_has_d3d9) ff_shape(width,height);
        else w_mode_shape(width,height);
        w_host_end(begin);
        return;
    }
    gpu_frame=1;
    present(addr,width,height,width,(const u8 *)xrgb,NULL,1,0);
    gpu_frame=0;
}

void w_present_indexed(u32 addr,u32 width,u32 height,u32 pitch,const u8 *indices,const u8 *p)
{
    present(addr,width,height,pitch,indices,p,0,0);
}

void w_present_dib(u32 addr,u32 width,u32 height,const u8 *pixels,const u8 *palette)
{
    present(addr,width,height,width,pixels,palette,1,0);
}

/* GL produces bottom-up BGRA. Fuse row inversion, XRGB masking and F6
 * hashing instead of staging a second full-size top-down CPU frame. */
void w_present_bottom_up(u32 addr,u32 width,u32 height,const u32 *pixels)
{
    present(addr,width,height,width,(const u8 *)pixels,NULL,1,1);
}

int w_gpu_pending(void) { return pending; }

void w_resolve_display(void)
{
    if (w_has_d3d_common && pending) {
        if (!ff_read(w_display.pixels,w_display.width,w_display.height,0))
            w_fail("GPU capture",w_frames);
        pending=0;
        if (w_headless && !w_nonblank)
            for (u32 i=1;i<w_display.width*w_display.height;++i)
                if (w_display.pixels[i]!=w_display.pixels[0]) { ++w_nonblank; break; }
    }
}

static Picture *shown(void)
{
    if (w_selected) return &w_cached;
    w_resolve_display();
    return &w_display;
}

void console_view(PortView *v)
{
    if (!w_headless) cpu_present_view(v);
    else {
        u32 w=shown()->width,h=shown()->height;
        PortView headless={w,h,w,h,1,0,0};
        *v=headless;
    }
}

int console_capture_rgb(u8 *rgb,u32 w,u32 h)
{
    Picture *f=shown();
    if (!rgb || !f->pixels || !w || !h) return 0;
    for (u32 y=0;y<h;++y) for (u32 x=0;x<w;++x) {
        u32 c=f->pixels[(u64)y*f->height/h*f->width+(u64)x*f->width/w];
        *rgb++=(u8)(c>>16); *rgb++=(u8)(c>>8); *rgb++=(u8)c;
    }
    return 1;
}

static u32 rgba(u32 c)
{
    return 0xff000000u|((c&255)<<16)|(c&65280)|(c>>16);
}

int console_capture_bmp(const char *path)
{
    Picture *f=shown();
    if (!f->pixels) return 0;
    u32 n=f->width*f->height,*pixels=malloc(n*4);
    if (!pixels) return 0;
    for (u32 i=0;i<n;++i) pixels[i]=rgba(f->pixels[i]);
    int ok=frame_write_bmp(path,pixels,f->width,f->height);
    free(pixels);
    return ok;
}

void w_shot(const char *path)
{
    if (flips) strcpy_s(shot,sizeof shot,path);
    else if (!console_capture_bmp(path)) w_fail("scripted capture",w_ms);
}

void w_state_video(Snapshot *s)
{
    SAVE(pending); SAVE(async_identity);
    SAVE(w_frames);
    SAVE(w_nonblank);
    SAVE(picture); SAVE(direct);
    SAVE(w_display.width);
    SAVE(w_display.height);
    SAVE(w_display.addr);
    SAVE(w_display.site);
    SAVE(entries);
    SAVE(colors);
    u32 n=w_display.width*w_display.height;
    if (s->load) {
        free(w_display.pixels); free(packed);
        w_display.pixels=n ? malloc(n*4) : NULL;
        packed=n ? malloc(n) : NULL;
        if (n && (!w_display.pixels || !packed)) w_fail("restore video",n);
    }
    if (n) {
        if (!s->pages) {
            w_bytes(s,packed,n);
            w_bytes(s,w_display.pixels,n*4);
        } else {
            if (!direct) w_bytes(s,packed,n);
            else if (s->load) memset(packed,0,n);
            if (s->load && !pending) {
                Image *image=w_lookup(w_frames);
                if (!image) w_fail("checkpoint image",w_frames);
                w_expand(image);
                memcpy(w_display.pixels,w_cached.pixels,n*4);
            }
        }
    }
}

u32 w_picture(void) { return picture; }

/* A composited primary has just one opaque writer, everywhere. Build the
 * read-only half of ScrubPick directly. The normal GPU path compiles a
 * compute shader, allocates 16K draw entries and reads back a histogram
 * on every step. Here the count and bounds are already known. All resources
 * belong to scrub_pick_close, including those on a partial failure. */
static int planes(u32 id)
{
    /* Constant over the viewport. A small grid retains an interior for
     * the selection outline. Pixel colour still comes from the full snap. */
    enum { W=80,H=60 };
    u32 data[W*H];
    g_sp.cw=W; g_sp.ch=H;
    for (u32 i=0;i<W*H;++i) data[i]=id|0x00ff0000u;
    for (u32 k=0;k<SP_TARGETS;++k) {
        u32 slices=k==SP_STACK ? SCRUB_STACK : k==SP_DEPTH ? SP_DEPTHS : 1;
        DXGI_FORMAT fmt=k==SP_DEPTH ? DXGI_FORMAT_R32_FLOAT : DXGI_FORMAT_R32_UINT;
        D3D11_TEXTURE2D_DESC d={W,H,1,slices,fmt,{1,0},D3D11_USAGE_IMMUTABLE,D3D11_BIND_SHADER_RESOURCE,0,0};
        D3D11_SUBRESOURCE_DATA init[SP_DEPTHS];
        for (u32 i=0;i<slices;++i) init[i]=(D3D11_SUBRESOURCE_DATA){data,W*4,0};
        if (FAILED(ID3D11Device_CreateTexture2D(g_gfx.dev,&d,init,&g_sp.tex[k])) ||
            FAILED(ID3D11Device_CreateShaderResourceView(g_gfx.dev,(ID3D11Resource *)g_sp.tex[k],NULL,&g_sp.srv[k])))
            return 0;
        if (k==SP_OPAQUE) memset(data,0,sizeof data);
    }
    return 1;
}

static int snapshot(const Picture *f)
{
    u32 w=g_gfx.frame_w,h=g_gfx.frame_h;
    GfxTex *snap=&g_sp.snap;
    D3D11_TEXTURE2D_DESC d={w,h,1,1,DXGI_FORMAT_R8G8B8A8_UNORM,{1,0},
                            D3D11_USAGE_DYNAMIC,D3D11_BIND_SHADER_RESOURCE,D3D11_CPU_ACCESS_WRITE,0};
    D3D11_MAPPED_SUBRESOURCE m;
    u32 *scratch=malloc((size_t)w*8);
    if (!scratch) return 0;
    if (FAILED(ID3D11Device_CreateTexture2D(g_gfx.dev,&d,NULL,&snap->tex)) ||
        FAILED(ID3D11Device_CreateShaderResourceView(g_gfx.dev,(ID3D11Resource *)snap->tex,NULL,&snap->srv)) ||
        FAILED(ID3D11DeviceContext_Map(g_gfx.ctx,(ID3D11Resource *)snap->tex,0,D3D11_MAP_WRITE_DISCARD,0,&m))) {
        free(scratch);
        return 0;
    }
    snap->w=w; snap->h=h;
    u32 *columns=scratch+w;
    for (u32 x=0;x<w;++x) columns[x]=(u32)((u64)x*f->width/w);
    u32 prev=UINT32_MAX;
    for (u32 y=0;y<h;++y) {
        u32 row=(u32)((u64)y*f->height/h);
        if (row!=prev)
            for (u32 x=0;x<w;++x) scratch[x]=rgba(f->pixels[row*f->width+columns[x]]);
        memcpy((u8 *)m.pData+(size_t)y*m.RowPitch,scratch,w*4);
        prev=row;
    }
    ID3D11DeviceContext_Unmap(g_gfx.ctx,(ID3D11Resource *)snap->tex,0);
    free(scratch);
    return 1;
}

void w_present_pick(void)
{
    Picture *f=shown();
    if (!f->pixels || !g_gfx.frame) return;
    if (!g_scrub_arm_next) { scrub_pick_begin_frame(0,0); return; }
    gfx_lock();
    scrub_pick_close();
    g_sp.armed=1;
    g_sp.vw=g_gfx.frame_w; g_sp.vh=g_gfx.frame_h;
    g_sp.info=malloc(sizeof *g_sp.info);
    ScrubDrawInfo info={0};
    info.pixel_count=f->width*f->height;
    info.bbox[2]=g_sp.vw-1; info.bbox[3]=g_sp.vh-1;
    info.pass_type=SCRUB_OPAQUE;
    info.guest_pc=f->site;
    info.tex_count=info.tex_total=1;
    info.tex[0].guest_addr=f->addr;
    info.tex[0].w=f->width; info.tex[0].h=f->height;
    info.guest_vp[2]=(int)f->width; info.guest_vp[3]=(int)f->height;
    strcpy_s(info.tex[0].fmt_name,sizeof info.tex[0].fmt_name,direct ? "XRGB" : "P8");
    strcpy_s(info.geo,sizeof info.geo,"CPU framebuffer");
    strcpy_s(info.rt_desc,sizeof info.rt_desc,"CPU framebuffer");
    if (!g_sp.info || !planes(scrub_pick_add_draw(&info)) || !snapshot(f))
        scrub_pick_fail("CPU framebuffer snapshot");
    else { g_sp.armed=0; g_sp.have=1; }
    gfx_unlock();
}
