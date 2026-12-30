#ifndef DX9_H
#define DX9_H
#include "w32_packs.h"
#include "base.h"
#include "w32_history.h"
#include "d3d_common/ffp.h"

enum { N_API=40,N_DEVICE,N_SWAP,N_SURF,N_VOLUME,N_TEX,N_VTEX,N_CUBE,N_VB,N_IB,N_DECL,N_VS,N_PS,N_QUERY,N_BLOCK };
#define BAD 0x8876086cu
#define UNSUP 0x8876086au
#define OOM 0x8007000eu
typedef struct { u32 vb,offset,stride,freq; } Stream9;
typedef struct {
    FFState ff;
    float transform[8][16],world[3][16]; /* WORLD0 lives in ff.matrix[0]. */
    FFRegisters regs[2];
    u32 api,device,back,target,depth,scene,params[14],fvf,decl,vs,ps,ib;
    Stream9 streams[16];
    u32 sampler[16][14],tex[16],software,gamma[384],swap;
    u32 scissor[4],planes[6][4],recording,active_queries;
} Device9;
extern Device9 nine;
typedef WState_d3d9 Image9;
WObject *n_obj(u32 va);
u32 n_query(WObject *o,const u32 *a);
u32 n_get(u32 va,u32 out);
void n_set(u32 *slot,u32 va);
void n_defaults(u32 width,u32 height);
WMethod n_resource,n_device,n_block_method;
void n_drop_block(WObject *o);
u32 n_blocks(u32 slot,u32 kind,u32 out);
float *n_transform(u32 state);
void n_store(void *field,const void *value,u32 size);
void n_bind(u32 *field,u32 va);
u32 n_issue(WObject *o,u32 slot,const u32 *a);
void n_drop_query(WObject *o);
void n_query_state(Snapshot *s);
void n_queries_close(void);
typedef struct NQueries NQueries;
NQueries *n_queries_share(size_t *bytes);
void n_queries_restore(const NQueries *set);
void n_queries_drop(NQueries *set);
int n_measure(void);
void n_measure_end(void);
int n_raster(const FFState *s,const FFDraw *draw,u32 id);
void n_scene_tags(FFDraw *draw,u32 sampled);
void n_tags_mirror(WObject *src,WObject *dst,const u32 *r,const u32 *q);
int n_tags_through(const FFDraw *draw,u32 sampled);
void n_tags_clear(WObject *o);
void n_tags_close(void);
void n_tags_end(void);
void n_tags_drop(WObject *o);
void n_blit_tags(WObject *src,const u32 *r,const u32 *q,int overlay);
void n_drop(WObject *o);
u32 n_allocate(u32 type,u32 size,u32 out);
u32 n_image(u32 type,u32 w,u32 h,u32 d,u32 levels,u32 usage,u32 format,u32 pool,u32 out);
u32 n_create(u32 slot,const u32 *a);
u32 n_sub(WObject *o,u32 level,u32 face,Image9 *s);
u32 n_bc(u32 format);
int n_format(u32 type,u32 usage,u32 format);
u32 n_fill(u32 va,u32 rect,u32 color);
u32 n_process(const u32 *a);
ID3D11ComputeShader *n_compile_process(const char *text);
ID3D11ComputeShader *n_compute(WObject *shader);
u32 n_dispatch(const void *inputs,const FFVertex *vertices,u32 count,WObject *dst,u32 index,u32 flags);
enum { N_AUTOMIP=0x400 };
DXGI_FORMAT n_color_format(u32 format);
u32 n_pitch(u32 format,u32 w);
u32 n_slice(Image9 s);
int n_expand(FFImage *img,Image9 m,u32 p,u32 bc);
int n_gpu_dirty(WObject *o);
int n_resident_texture(WObject *o,FFTexture *tex);
int n_upload(WObject *o,FFTexture *texture,FFImage *images);
void n_pack(const FFImage *dst,u8 *p,u32 argb);
FFImage n_pixels(Image9 s,u32 data,int write);
u32 n_copy(WObject *src,u32 sr,WObject *dst,u32 dr,int stretch);
int n_blit(WObject *src,ID3D11ShaderResourceView *view,WObject *dst,
           ID3D11RenderTargetView *rt,const u32 *r,const u32 *q,u32 filter,u32 color);
void n_blit_close(void);
void n_cursor_state(Snapshot *s);
void n_cursor_reset(void);
void n_cursor_apply(void);
u32 n_present(void);
int n_target(void);
int n_sync(WObject *o,int present);
void n_clear(u32 flags,u32 color,float z,u32 stencil);
void n_discard(WObject *o);
void n_purge(void);
void n_state_targets(Snapshot *s);
void n_draw_close(void);
u32 n_draw(u32 slot,const u32 *a);
u32 n_shader(u32 type,u32 ptr,u32 out);
FFProgram *n_program(WObject *o);
const u32 *n_semantics(const FFProgram *program);
u32 n_sampled(const FFProgram *program);
u32 n_fixed_sampled(void);
#define N_RASTER \
    "cbuffer Raster9:register(b2){float4 scissor9,tag9;float4 planes9[6];};\n"
#define N_CLIP \
    "void clip9(float4 p,out float4 a,out float2 b){" \
    "a=float4(dot(p,planes9[0]),dot(p,planes9[1]),dot(p,planes9[2]),dot(p,planes9[3]));" \
    "b=float2(dot(p,planes9[4]),dot(p,planes9[5]));}\n"
#define N_VISIBILITY \
    N_RASTER \
    "void scissorTest(float4 p){if(any(p.xy<scissor9.xy)||any(p.xy>=scissor9.zw))discard;}\n" \
    "float n_visibility(Pixel i,uint table){" \
    "if(!table)return saturate(i.visibility);float z=i.p.z,t=z*asfloat(fog.w);" \
    "return table==1?exp(-t):table==2?exp(-t*t):saturate((depthFog.w-z)/(depthFog.w-depthFog.z));}\n"
FFProgram *n_fixed(FFRegisters *regs);
FFProgram *n_fixed_vertex(void);
void n_fixed_close(void);
void n_forget(void);
u32 n_caps(u32 out);
u32 n_mode(u32 index,u32 fmt,u32 out);
u32 n_reset(u32 params);
#endif
