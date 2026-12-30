#include "n64_gbi.h"
#include "present.h"
#include "frame_capture.h"
#include "console.h"

u32 draws;
void gbi_present(void) {
    fcap_poll_frame(m.vi+1);
    rdp_draw(&frame);
    if (!port_speed_skip_present()) present_show();
    draws++;
}

/* The frame target read back, handed to use as RGBA rows. */
static int read_frame(int (*use)(const char *,u32,u32,const u8 *,u32),const char *path) {
    ID3D11Texture2D *stage=NULL;
    ID3D11DeviceContext *ctx=g_gfx.ctx;
    D3D11_TEXTURE2D_DESC d;
    ID3D11Texture2D_GetDesc(g_gfx.frame,&d);
    d.Usage=D3D11_USAGE_STAGING;
    d.BindFlags=d.MiscFlags=0;
    d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    if (FAILED(ID3D11Device_CreateTexture2D(g_gfx.dev,&d,NULL,&stage))) return 0;
    ID3D11Resource *res=(ID3D11Resource *)stage;
    ID3D11DeviceContext_CopyResource(ctx,res,(ID3D11Resource *)g_gfx.frame);
    D3D11_MAPPED_SUBRESOURCE map;
    int ok=0;
    if (SUCCEEDED(ID3D11DeviceContext_Map(ctx,res,0,D3D11_MAP_READ,0,&map))) {
        ok=use(path,d.Width,d.Height,map.pData,map.RowPitch);
        ID3D11DeviceContext_Unmap(ctx,res,0);
    }
    ID3D11Texture2D_Release(stage);
    return ok;
}

static int write_png(const char *path,u32 w,u32 h,const u8 *rgba,u32 pitch) {
    return fcap_write_png(path,w,h,rgba,pitch);
}
static int write_final(const char *path,u32 w,u32 h,const u8 *rgba,u32 pitch) {
    (void)path;
    return fcap_final_rgba(w,h,rgba,pitch);
}
int screenshot(const char *path) { return read_frame(write_png,path); }

/* The game's draws are recorded when the frame is drawn, a blank after the RSP task that made them, so the display list
 * is read from memory then. Only its top level is kept: the lists it calls are in ram.bin. */
u32 task_at,task_size;
void fcap_begin(const Frame *f,int kept) {
    const u8 *list=task_size?span(task_at,task_size):NULL;
    int stored=list && fcap_blob("gbi_task.bin",list,task_size);
    fcap_rec("\"k\":\"task\",\"address\":\"%08x\",\"bytes\":%u,\"ucode\":%d,\"blob\":\"%s\"",task_at,task_size,f3dex,
             stored?"gbi_task.bin":"");
    fcap_rec("\"k\":\"clear\",\"flags\":\"%s\",\"image\":\"%08x\",\"restored\":%d,\"vertices\":%u,\"texels\":%u",
             kept?"depth":"colour+depth",f->image,kept,f->count,f->used);
}
void fcap_draw(const Frame *f,u32 i,u32 end,u32 mode,const RECT *clip) {
    const Vertex *v=f->v+i;
    float lo[4]={INFINITY,INFINITY,INFINITY,INFINITY},hi[4]={-INFINITY,-INFINITY,-INFINITY,-INFINITY};
    u32 bad=0,textures=0;
    for (u32 k=i;k<end;k++) {
        const float *p=f->v[k].p;
        float q[4]={p[0]/p[3],p[1]/p[3],p[2]/p[3],p[3]};
        textures+=k==i || f->v[k].base!=f->v[k-1].base;
        if (!isfinite(q[0]) || !isfinite(q[1]) || !isfinite(q[2]) || !isfinite(q[3])) { bad++; continue; }
        for (int c=0;c<4;c++) { lo[c]=fminf(lo[c],q[c]); hi[c]=fmaxf(hi[c],q[c]); }
    }
    if (bad==end-i) for (int c=0;c<4;c++) lo[c]=hi[c]=0;
    fcap_rec("\"k\":\"draw\",\"prim\":%u,\"mode\":%u,\"clip\":[%ld,%ld,%ld,%ld],\"depth\":{\"test\":%d,\"write\":%d,\"mask\":%d,\"clamp\":%d},"
             "\"blend\":%d,\"combiner\":[\"%08x\",\"%08x\"],\"colour\":\"%08x\",\"prim_colour\":\"%08x\",\"env_colour\":\"%08x\","
             "\"tex\":{\"base\":%u,\"w\":%u,\"h\":%u,\"wrap\":%u,\"runs\":%u},\"source\":\"%08x\",\"ndc\":[[%.4g,%.4g,%.4g],[%.4g,%.4g,%.4g]],"
             "\"w\":[%.4g,%.4g],\"non_finite\":%u",
             (end-i)/3,mode,clip->left,clip->top,clip->right,clip->bottom,(mode&1)!=0,(mode&2)!=0,(mode&DEPTH_MASK)!=0,(mode&DEPTH_CLAMP)!=0,
             (mode&16)!=0,v->cc0,v->cc1,v->color,v->prim,v->env,v->base,v->w,v->h,v->wrap,textures,f->source[i]?f->source[i]-1:0,
             lo[0],lo[1],lo[2],hi[0],hi[1],hi[2],lo[3],hi[3],bad);
}
void fcap_present(void) {
    fcap_rec("\"k\":\"present\",\"size\":[%u,%u],\"vi\":{\"control\":\"%08x\",\"origin\":\"%08x\",\"width\":%u}",
             g_gfx.frame_w,g_gfx.frame_h,m.vi_reg[0],m.vi_reg[1],m.vi_reg[2]);
    read_frame(write_final,NULL);
}

void capture_task(const char *path,u32 data,u32 size) {
    FILE *f=fopen(path,"wb");
    u32 hdr[]={0x31494247,data,size,m.ram_size,(u32)f3dex};
    if (f) {
        fwrite(hdr,1,sizeof(hdr),f);
        fwrite(ram,1,m.ram_size,f);
        fwrite(m.vi_reg,sizeof(u32),1,f);
        fclose(f);
    }
}
int replay_task(const char *path) {
    FILE *f=fopen(path,"rb");
    u32 hdr[5];
    if (!f) return 0;
    int ok=fread(hdr,1,sizeof(hdr),f)==sizeof(hdr) && hdr[0]==0x31494247 &&
        hdr[3]<=MAX_RAM && fread(ram,1,hdr[3],f)==hdr[3];
    /* Original GBI1 captures ended after RDRAM and used raw RDP output. */
    if (ok && fread(m.vi_reg,sizeof(u32),1,f)!=1) m.vi_reg[0]=0;
    fclose(f);
    if (!ok) return 0;
    m.ram_size=hdr[3];
    if (hdr[4]>2) return 0;
    f3dex=(int)hdr[4];
    gbi(hdr[1],hdr[2]);
    gbi_end_vi();
    return frame.count!=0;
}
