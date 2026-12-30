/* Only called while the Scrubber is armed. Texture hashes are lazy and
 * invalidated together with the corresponding mip upload. */
#include "ffp.h"
#include <string.h>

static u32 hash_bytes(u32 hash,const u8 *p,u32 n)
{
    while (n--) hash=(hash^*p++)*16777619u;
    return hash;
}

u32 ff_pick(const FFState *s,const FFDraw *d,const D3D11_VIEWPORT *v)
{
    ScrubDrawInfo info={0};
    const u32 *r=s->rs;
    info.pass_type=d->fvf&4 ? SCRUB_HUD : r[27] ? SCRUB_ALPHA : SCRUB_OPAQUE;
    info.alpha_cut=r[27] && r[19]==5;
    info.guest_pc=d->pc; info.prim=d->prim;
    info.caller_n=d->caller_count;
    memcpy(info.caller_stack,d->callers,sizeof d->callers);
    u32 instances=d->instances ? d->instances : 1;
    info.vtx_count=s->depth_bits9 && d->indices ? d->indices*instances : d->count;
    u32 n=d->indices ? d->indices : d->count;
    info.tri_count=d->prim==4 ? n/3 : d->prim>=5 && n>2 ? n-2 : 0;
    info.tri_count*=instances;
    info.shader_vs_hash=d->fvf|(r[137]<<24);
    info.shader_ps_hash=hash_bytes(2166136261u,(const u8 *)s->stage,sizeof s->stage);
    if (d->vs) info.shader_vs_hash=d->vs->hash;
    if (d->ps) info.shader_ps_hash=d->ps->hash;
    snprintf(info.geo,sizeof info.geo,"FVF %04x",d->fvf);
    snprintf(info.vpath,sizeof info.vpath,"%s",d->fvf&4 ? "XYZRHW" : "XYZ");
    snprintf(info.rt_desc,sizeof info.rt_desc,"%ux%u",d->width,d->height);
    snprintf(info.blend,sizeof info.blend,"%u src=%u dst=%u",r[27],r[19],r[20]);
    snprintf(info.depth,sizeof info.depth,"%u write=%u func=%u",r[7],r[14],r[23]);
    snprintf(info.alpha_test,sizeof info.alpha_test,"%u %u ref=%u",r[15],r[25],r[24]);
    snprintf(info.fog,sizeof info.fog,"%u mode=%u",r[28],r[140]);
    snprintf(info.cull,sizeof info.cull,"%u",r[22]);
    memcpy(info.guest_vp,s->vp,16);
    info.viewport[0]=(int)v->TopLeftX; info.viewport[1]=(int)v->TopLeftY;
    info.viewport[2]=(int)v->Width; info.viewport[3]=(int)v->Height;
    memcpy(info.scissor,info.viewport,16);
    for (u32 k=0;k<8;++k) if (d->texture[k]) {
        ++info.tex_total;
        if (info.tex_count==4) continue;
        FFTexture *tex=d->texture[k];
        const FFImage *img=d->image[k];
        if (!tex->hash && img->pixels) {
            u32 h=2166136261u;
            for (u32 j=0;j<tex->levels;++j)
                for (u32 y=0;y<img[j].height;++y)
                    h=hash_bytes(h,img[j].pixels+(s64)y*img[j].pitch,img[j].width*(img[j].bits/8));
            tex->hash=h;
        }
        ScrubTexInfo *t=info.tex+info.tex_count++;
        t->guest_addr=d->address[k]; t->slot=k; t->mips=tex->levels;
        t->w=img->width; t->h=img->height; t->fmt=img->bits; t->hash=tex->hash;
        const char *fmt=img->bits==32 ? (img->mask[3] ? "ARGB8888" : "XRGB8888") :
            img->mask[0]==0xf800 ? "RGB565" : img->mask[3]==0xf000 ? "ARGB4444" : "ARGB1555";
        strcpy_s(t->fmt_name,sizeof t->fmt_name,fmt);
        snprintf(t->uv_smp,sizeof t->uv_smp,"%s %s",s->stage[k][13]==3 ? "clamp" : "wrap",
                 s->stage[k][16]==2 ? "linear" : "point");
    }
    return scrub_pick_add_draw(&info);
}
