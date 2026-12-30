#pragma once
/* Shared by the command list replay and D3D11's immediate context. */
#define XB_BATCH_DRAWS 8u
typedef struct {
    u64 id[XB_BATCH_DRAWS];
    u32 size[2], stride, count;
    u8 data[XB_BATCH_DRAWS * 8192u];
} XbCbUpload;
u64 xb_cb_draw_id(void);
void xb_cb_stage(XbCbUpload *batch, u32 vertex_bytes, u32 pixel_bytes);
