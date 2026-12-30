/* Guest ABI for the relocated Ninja and Kamui routines. */
#pragma once
#include "dc_native.h"

/* The guest function's r0. */
static __inline u32 call0(u32 function) { return dc_native_call(function, 0, 0, 0, 0); }
static __inline u32 call1(u32 function, u32 a) { return dc_native_call(function, a, 0, 0, 0); }
static __inline u32 call2(u32 function, u32 a, u32 b) { return dc_native_call(function, a, b, 0, 0); }
static __inline u32 call3(u32 function, u32 a, u32 b, u32 c) { return dc_native_call(function, a, b, c, 0); }
static __inline u32 call4(u32 function, u32 a, u32 b, u32 c, u32 d) { return dc_native_call(function, a, b, c, d); }

static __inline void increment(u32 address) { wr32(address, rd32(address) + 1u); }

/* hardware registers */
#define SB_SBREV 0xa05f689cu
#define SB_ISTNRM 0xa05f6900u
#define PVR_SOFTRESET 0xa05f8008u
#define PVR_FB_R_CTRL 0xa05f8044u
#define PVR_FB_W_CTRL 0xa05f8048u
#define PVR_FB_W_LINESTRIDE 0xa05f804cu
#define PVR_FB_X_CLIP 0xa05f8068u
#define PVR_FB_Y_CLIP 0xa05f806cu
#define PVR_VO_CONTROL 0xa05f80e8u
#define PVR_SPG_STATUS 0xa05f810cu
#define ISTNRM_VBLANK_IN 0x8u

#define KM_RENDER_WAIT (AT_KM_STATISTICS + 0x00u)
#define KM_TRANSFER_WAIT (AT_KM_STATISTICS + 0x04u)
#define KM_RENDER_TIMEOUTS (AT_KM_STATISTICS + 0x08u)
#define KM_TRANSFER_TIMEOUTS (AT_KM_STATISTICS + 0x0cu)
#define KM_RESET_WAIT (AT_KM_STATISTICS + 0x18u)
#define KM_FRAME_STATE(frame) (KM_FRAME_BASE + (frame) * 4u)
