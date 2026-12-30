#ifndef W32_DX7_H
#define W32_DX7_H
#include "w32_packs.h"
#include "w32_history.h"
#include "d3d_common/ffp.h"

enum { DX_DD1=10, DX_DD2, DX_DD7, DX_SURFACE, DX_CLIP, DX_D3D, DX_DEVICE, DX_VB, DX_BLOCK };
enum { DX_PRIMARY=512, DX_TEXTURE=4096, DX_Z=0x20000, DX_MIP=0x400000 };
#define DX_INVALID 0x80070057u
#define DX_NO 0x80004002u
#define DX_VIDEO_MEMORY (96u<<20)
#define DX_LOST 0x887601c2u
#define DX_FAIL 0x80004005u
#define DX_OOM 0x8007000eu
#define DX_NO_VIDEO_MEMORY 0x8876017cu
#define DX_IN_BLOCK 0x887602fdu     /* D3DERR_INBEGINSTATEBLOCK */
#define DX_NOT_IN_BLOCK 0x887602feu /* D3DERR_NOTINBEGINSTATEBLOCK */
extern const u32 dx_ids[][4];
enum { ID_DD,ID_DD2,ID_DD7,ID_S3,ID_S4,ID_S7,ID_CLIP,ID_D3D,ID_DEVICE,ID_VB,ID_HAL,ID_TNL };
typedef struct {
    FFState ff;
    u32 device,target,texture[2],scene,depth,bpp,clip[8],recording;
} DXContext;
extern DXContext dx;
extern FFTexture dx_cache[W_OBJECTS];
u32 dx_alloc(u32 n);
void dx_free(u32 addr);
void dx_ref(u32 *field,u32 type,u32 va);
WMethod dx_surface,dx_device,dx_vb;
void dx_drop_surface(WObject *s);
void dx_drop_device(WObject *o);
void dx_drop_block(WObject *o);
void dx_drop_blocks(void);
void dx_store(void *field,const void *value,u32 size);
void dx_texture(u32 k,u32 va);
u32 dx_blocks(u32 slot,u32 a);
u32 dx_create_surface(const u32 *a);
u32 dx_video_free(void);
u32 dx_create_vb(const u32 *a);
extern u32 dx_dirty;
void dx_surface_close(void);
u32 dx_draw(u32 slot,const u32 *a);
u32 dx_caps(u32 p,int tnl);
u32 dx_formats(u32 callback,u32 context,int z);
void dx_format(u32 p,const WState_d3d7 *s,int z);
u8 *dx_pixels(WObject *o,int write);
FFImage dx_image(WObject *s);
int dx_bind(FFDraw *draw,u32 k,WObject *s,FFImage *chain);
u32 dx_present(WObject *s);
u32 dx_blit(WObject *s,const u32 *a);
int dx_readback(WObject *s);
int dx_copy_to_target(WObject *s,const u32 src[4],const u32 dst[4]);
#endif
