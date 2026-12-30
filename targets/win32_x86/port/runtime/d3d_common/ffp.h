/* Shared fixed-function host contract. All pointers are validated host spans.
 * Legacy DWORD state selectors are shared between frontends. */
#ifndef W32_FFP_H
#define W32_FFP_H
#include "scrub_pick.h"

typedef struct { float p[4],n[3]; u32 diffuse,specular; float uv[4]; } FFVertex;
typedef struct {
    u32 type;
    float diffuse[4],specular[4],ambient[4],position[3],direction[3];
    float range,falloff,attenuation[3],theta,phi;
} FFLight;
typedef struct {
    float matrix[3][16],material[17];
    FFLight lights[8];
    u32 enabled[8],rs[256],stage[8][33];
    u32 vp[4];
    float min_z,max_z;
    u32 depth_bits9; /* D3D9 depth-bias units, zero on older frontends. */
} FFState;

typedef struct {
    u32 width,height,bits,mask[4],generation;
    s32 pitch;
    const u8 *pixels;
} FFImage;
typedef struct {
    ID3D11ShaderResourceView *srv;
    u32 generation[14],levels,hash,width,height,depth,faces;
} FFTexture;
typedef struct {
    ID3D11VertexShader *vs;
    ID3D11PixelShader *ps,*pick;
    ID3D11InputLayout *layout;
    ID3DBlob *signature;
    u32 hash;
} FFProgram;
typedef struct {
    /* One entry per shader register. Slot 16 supplies missing attributes. */
    struct { u32 slot,offset,format; } input[16];
    u32 stride[16],divisor[16];
} FFLayout;
typedef struct {
    FFLayout key;
    const void *data[16];
    u32 bytes[16];
} FFGeometry;
typedef struct { float c[256][4]; s32 i[16][4]; u32 b[16][4]; float bump[8][4]; } FFRegisters;
typedef struct {
    const FFProgram *vs,*ps;
    const FFRegisters *regs;
    const void *inputs;
    u32 offscreen;
    u32 width,height,prim,fvf,count,indices,pc,caller_count,callers[8],address[8];
    const FFVertex *vertices;
    const u16 *index;
    const FFGeometry *geometry;
    u32 index_bytes,instances;
    u32 stride7,dirty7,fan7; /* packed D3D7 stream, changed state, fan input count */
    int base_vertex;
    FFTexture *texture[8];
    const FFImage *image[8];
} FFDraw;

int ff_program(FFProgram *p,const char *text,int vertex,int picking);
void ff_forget(FFProgram *p);
u32 ff_unpack(const FFImage *src,const u8 *pixel);
void ff_unpack_row(const FFImage *src,const u8 *pixels,u32 *argb,u32 count);
void ff_pack(const FFImage *dst,u8 *pixel,u32 argb);
void ff_block(const u8 *bytes,u32 bc,u32 pixels[16]);
int ff_upload_layers(FFTexture *tex,const FFImage *images,u32 levels,u32 depth,int cube);
int ff_upload(FFTexture *tex,const FFImage *images,u32 n);
void ff_texture_close(void);
void ff_release(FFTexture *tex);
int ff_begin(u32 frame,u32 depth);
int ff_begin_draw(u32 frame,u32 depth);
void ff_flush(void);
void ff_clear(u32 flags,u32 color,float z,u32 stencil);
int ff_draw(const FFState *s,const FFDraw *d);
u32 ff_readbacks(void);
int ff_read(u32 *xrgb,u32 w,u32 h,int present);
int ff_shot(const char *path);
void ff_shape(u32 width,u32 height);
void ff_unbind(void);
void ff_close(void);
void ff_frame_close(void);
int ff_park(int restore);
void ff_defaults(FFState *s,u32 width,u32 height);
void ff_normal_matrix(const float *m,float out[16]);
ID3D11SamplerState *ff_sampler(const D3D11_SAMPLER_DESC *desc);
void ff_sampler_limits(D3D11_SAMPLER_DESC *d,u32 color,u32 mip,u32 anisotropy,int anisotropic);
enum {
    FF_RASTER=1, FF_DEPTH=2, FF_BLEND=4, FF_SAMPLER0=8, FF_SAMPLER1=16,
    FF_CONSTANTS=32, FF_VIEWPORT=64, FF_ALL=127
};
int ff_bind(const FFState *s,u32 dirty);
void ff_states_close(void);
u32 ff_pick(const FFState *s,const FFDraw *d,const D3D11_VIEWPORT *v);
#define FF_DROP(x) do { if (x) { (x)->lpVtbl->Release(x); (x)=NULL; } } while (0)
#endif
