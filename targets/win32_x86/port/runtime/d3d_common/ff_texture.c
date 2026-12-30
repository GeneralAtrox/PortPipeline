#include "ffp.h"
#include <string.h>

static u32 channel(u32 value,u32 mask)
{
    u32 unit=mask&(~mask+1u);
    return (((value&mask)/unit)*255+(mask/unit)/2)/(mask/unit);
}

u32 ff_unpack(const FFImage *src,const u8 *pixel)
{
    u32 v=0;
    memcpy(&v,pixel,src->bits/8);
    if (src->bits==32) return src->mask[3] ? v : v|0xff000000u;
    return (src->mask[3] ? channel(v,src->mask[3])<<24 : 0xff000000u)
        |channel(v,src->mask[0])<<16|channel(v,src->mask[1])<<8|channel(v,src->mask[2]);
}

/* The same values for a run of pixels. Low-colour channels come from small
 * tables, which stay until another format is asked for. */
void ff_unpack_row(const FFImage *src,const u8 *pixels,u32 *argb,u32 count)
{
    static u32 mask[4],shift[4],top[4],table[4][256];
    if (src->bits==32 && src->mask[3]) { memcpy(argb,pixels,(size_t)count*4); return; }
    if (src->bits==8 && src->mask[0]==255 && src->mask[1]==255 && src->mask[2]==255 && !src->mask[3]) {
        for (u32 i=0;i<count;++i) argb[i]=0xff000000u|pixels[i]*0x010101u;
        return;
    }
    int low=src->bits==16;
    for (u32 i=0;i<4 && low;++i) {
        u32 unit=src->mask[i]&(~src->mask[i]+1u);
        low=!unit || src->mask[i]/unit<256;
    }
    if (!low) {
        for (u32 i=0;i<count;++i) argb[i]=ff_unpack(src,pixels+i*(src->bits/8));
        return;
    }
    if (memcmp(mask,src->mask,16)) {
        static const u32 to[]={16,8,0,24};
        memcpy(mask,src->mask,16);
        for (u32 i=0;i<4;++i) {
            u32 m=mask[i],n=0;
            while (m && !(m>>n&1)) ++n;
            shift[i]=n; top[i]=m>>n;
            for (u32 v=0;v<=top[i];++v) table[i][v]=(m ? channel(v<<n,m) : i==3 ? 255u : 0u)<<to[i];
        }
    }
    for (u32 i=0;i<count;++i) {
        u16 v;
        memcpy(&v,pixels+2*i,2);
        argb[i]=table[0][v>>shift[0]&top[0]]|table[1][v>>shift[1]&top[1]]|
            table[2][v>>shift[2]&top[2]]|table[3][v>>shift[3]&top[3]];
    }
}

void ff_pack(const FFImage *dst,u8 *pixel,u32 argb)
{
    u32 v=0;
    static const u32 shift[]={16,8,0,24};
    for (u32 i=0;i<4;++i) {
        u32 mask=dst->mask[i],unit=mask&(~mask+1u);
        if (unit) v|=((((argb>>shift[i])&255)*(mask/unit)+127)/255)*unit;
    }
    memcpy(pixel,&v,dst->bits/8);
}

static u32 mix(u32 a,u32 b,u32 x,u32 n)
{
    u32 result=0;
    for (u32 i=0;i<24;i+=8)
        result|=((((a>>i)&255)*(n-x)+((b>>i)&255)*x)/n)<<i;
    return result;
}

/* One BC1, BC2 or BC3 block as ARGB pixels. Premultiplied formats (2 and 4)
 * read like 3 and 5. */
void ff_block(const u8 *bytes,u32 bc,u32 pixels[16])
{
    FFImage rgb={.bits=16,.mask={0xf800,0x7e0,31,0}};
    const u8 *colors=bytes+(bc==1 ? 0 : 8);
    u32 c[4]={ff_unpack(&rgb,colors),ff_unpack(&rgb,colors+2)};
    int four=bc!=1 || c[0]>c[1];
    c[2]=mix(c[0],c[1],1,four ? 3 : 2)|0xff000000;
    c[3]=four ? (mix(c[0],c[1],2,3)|0xff000000) : 0;
    u64 alpha;
    memcpy(&alpha,bytes,8);
    u32 table[8]={bytes[0],bytes[1],0,0,0,0,0,255};
    u32 steps=bytes[0]>bytes[1] ? 7 : 5;
    for (u32 i=1;i<steps;++i) table[i+1]=(table[0]*(steps-i)+table[1]*i)/steps;
    for (u32 i=0;i<16;++i) {
        u32 value=c[(colors[4+i/4]>>(2*(i%4)))&3];
        u32 a=bc==1 ? value>>24 : bc<=3 ? 17*(u32)(alpha>>(4*i)&15) : table[alpha>>(16+3*i)&7];
        pixels[i]=(value&0xffffff)|(a<<24);
    }
}

void ff_release(FFTexture *tex)
{
    FF_DROP(tex->srv);
    memset(tex,0,sizeof *tex);
}

/* UpdateSubresource consumes its source immediately. Reuse the conversion
 * span, including for lpSurface textures that can change on every draw. */
static u32 *row;
static size_t capacity;

void ff_texture_close(void)
{
    free(row); row=NULL; capacity=0;
}

/* One image as BGRA rows. A 32-bit source with alpha needs no copy. */
static const u8 *convert(const FFImage *s,u32 rows,u32 *out,u32 *pitch)
{
    if (s->bits==32 && s->pitch>0 && s->mask[0]==0xff0000 && s->mask[1]==0xff00 &&
        s->mask[2]==0xff && s->mask[3]==0xff000000) { *pitch=(u32)s->pitch; return s->pixels; }
    for (u32 y=0;y<rows;++y)
        ff_unpack_row(s,s->pixels+(s64)y*s->pitch,out+(size_t)y*s->width,s->width);
    *pitch=s->width*4;
    return (const u8 *)out;
}

int ff_upload_layers(FFTexture *tex,const FFImage *images,u32 n,u32 depth,int cube)
{
    if (!n || n>14) return 0;
    u32 i=0;
    u32 faces=cube ? 6u : 1u;
    int reuse=tex->srv && n==tex->levels && tex->width==images->width &&
        tex->height==images->height && tex->depth==depth && tex->faces==faces;
    if (reuse) {
        while (i<n && tex->generation[i]==images[i].generation) ++i;
        if (i==n) return 1;
    }
    u32 w=images->width,h=images->height;
    ID3D11Resource *resource;
    if (reuse) {
        /* Previously queued triangles must sample the previous contents. */
        ff_flush();
        ID3D11ShaderResourceView_GetResource(tex->srv,&resource);
    }
    else if (depth) {
        D3D11_TEXTURE3D_DESC d={w,h,depth,n,DXGI_FORMAT_B8G8R8A8_UNORM,
            D3D11_USAGE_DEFAULT,D3D11_BIND_SHADER_RESOURCE,0,0};
        ID3D11Texture3D *volume=NULL;
        if (FAILED(ID3D11Device_CreateTexture3D(g_gfx.dev,&d,NULL,&volume))) return 0;
        resource=(ID3D11Resource *)volume;
    } else {
        D3D11_TEXTURE2D_DESC d={w,h,n,cube ? 6u : 1u,DXGI_FORMAT_B8G8R8A8_UNORM,
            {1,0},D3D11_USAGE_DEFAULT,D3D11_BIND_SHADER_RESOURCE,0,cube ? D3D11_RESOURCE_MISC_TEXTURECUBE : 0};
        ID3D11Texture2D *surface=NULL;
        if (FAILED(ID3D11Device_CreateTexture2D(g_gfx.dev,&d,NULL,&surface))) return 0;
        resource=(ID3D11Resource *)surface;
    }
    size_t bytes=(size_t)w*h*(depth ? depth : 1)*4;
    if (bytes>capacity) {
        u32 *more=realloc(row,bytes);
        if (!more) { FF_DROP(resource); return 0; }
        row=more; capacity=bytes;
    }
    for (i=0;i<n*(cube ? 6u : 1u);++i) {
        const FFImage *s=images+i;
        u32 slices=depth ? depth>>i : 1;
        if (!slices) slices=1;
        if (reuse && !depth && !cube && tex->generation[i]==s->generation) continue;
        u32 pitch;
        const u8 *data=convert(s,s->height*slices,row,&pitch);
        ID3D11DeviceContext_UpdateSubresource(g_gfx.ctx,resource,i,NULL,data,pitch,pitch*s->height);
    }
    HRESULT hr=S_OK;
    if (!reuse) {
        ff_release(tex);
        hr=ID3D11Device_CreateShaderResourceView(g_gfx.dev,resource,NULL,&tex->srv);
    }
    FF_DROP(resource);
    if (FAILED(hr)) return 0;
    tex->levels=n; tex->hash=0;
    tex->width=w; tex->height=h; tex->depth=depth; tex->faces=faces;
    for (i=0;i<n;++i) tex->generation[i]=images[i].generation;
    return 1;
}

int ff_upload(FFTexture *tex,const FFImage *images,u32 n)
{
    return ff_upload_layers(tex,images,n,0,0);
}
