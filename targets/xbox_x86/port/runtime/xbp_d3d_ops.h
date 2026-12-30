/* Resolve non-table SDK calls to an opcode once at XBE load. */
#ifndef XBP_D3D_OPS_H
#define XBP_D3D_OPS_H
#define XBP_D3D_OPS(X) \
    X(OP_D3DDevice_SetRenderState_CullMode, "D3DDevice_SetRenderState_CullMode", xbp_d3d_state_call) \
    X(OP_D3DDevice_SetRenderState_FrontFace, "D3DDevice_SetRenderState_FrontFace", xbp_d3d_state_call) \
    X(OP_D3DDevice_SetRenderState_ZEnable, "D3DDevice_SetRenderState_ZEnable", xbp_d3d_state_call) \
    X(OP_D3DDevice_SetRenderState_FillMode, "D3DDevice_SetRenderState_FillMode", xbp_d3d_state_call) \
    X(OP_D3DDevice_SetRenderState_TextureFactor, "D3DDevice_SetRenderState_TextureFactor", xbp_d3d_state_call) \
    X(OP_D3DDevice_SetRenderState_StencilEnable, "D3DDevice_SetRenderState_StencilEnable", xbp_d3d_state_call) \
    X(OP_D3DDevice_SetRenderState_StencilFail, "D3DDevice_SetRenderState_StencilFail", xbp_d3d_state_call) \
    X(OP_D3DDevice_SetRenderState_LineWidth, "D3DDevice_SetRenderState_LineWidth", xbp_d3d_state_call) \
    X(OP_D3DDevice_SetRenderState_ZBias, "D3DDevice_SetRenderState_ZBias", xbp_d3d_state_call) \
    X(OP_D3DDevice_SetTextureState_TexCoordIndex, "D3DDevice_SetTextureState_TexCoordIndex", xbp_d3d_state_call) \
    X(OP_D3DDevice_SetTextureState_BumpEnv, "D3DDevice_SetTextureState_BumpEnv", xbp_d3d_state_call) \
    X(OP_D3DDevice_SetRenderState_FogColor, "D3DDevice_SetRenderState_FogColor", xbp_d3d_state_call) \
    X(OP_D3DDevice_SetRenderState_FogEnable, "D3DDevice_SetRenderState_FogEnable", xbp_d3d_state_call) \
    X(OP_D3DDevice_MakeSpace, "D3DDevice_MakeSpace", xbp_push_call) \
    X(OP_D3D_MakeRequestedSpace, "D3D_MakeRequestedSpace", xbp_push_call) \
    X(OP_D3D_NS_MakeRequestedSpace, "D3D::MakeRequestedSpace", xbp_push_call) \
    X(OP_Direct3D_SetPushBufferSize, "Direct3D_SetPushBufferSize", xbp_push_call) \
    X(OP_D3DDevice_InsertFence, "D3DDevice_InsertFence", xbp_push_call) \
    X(OP_D3DDevice_KickPushBuffer, "D3DDevice_KickPushBuffer", xbp_push_call) \
    X(OP_D3DDevice_IsFencePending, "D3DDevice_IsFencePending", xbp_push_call) \
    X(OP_D3DDevice_BlockOnFence, "D3DDevice_BlockOnFence", xbp_push_call) \
    X(OP_CDevice_KickOff, "CDevice_KickOff", xbp_push_call) \
    X(OP_D3D_NS_CDevice_NS_KickOff, "D3D::CDevice::KickOff", xbp_push_call) \
    X(OP_D3DDevice_KickOff, "D3DDevice_KickOff", xbp_push_call) \
    X(OP_D3DDevice_BlockUntilIdle, "D3DDevice_BlockUntilIdle", xbp_push_call) \
    X(OP_D3DDevice_IsBusy, "D3DDevice_IsBusy", xbp_push_call) \
    X(OP_D3DResource_IsBusy, "D3DResource_IsBusy", xbp_push_call) \
    X(OP_D3D_NS_BlockOnResource, "D3D::BlockOnResource", xbp_push_call) \
    X(OP_D3D_BlockOnResource, "D3D_BlockOnResource", xbp_push_call) \
    X(OP_D3DDevice_BeginVisibilityTest, "D3DDevice_BeginVisibilityTest", xbp_query_call) \
    X(OP_D3DDevice_EndVisibilityTest, "D3DDevice_EndVisibilityTest", xbp_query_call) \
    X(OP_D3DDevice_GetVisibilityTestResult, "D3DDevice_GetVisibilityTestResult", xbp_query_call) \
    X(OP_D3D_NS_ClearStateBlockFlags, "D3D::ClearStateBlockFlags", xbp_block_call) \
    X(OP_D3DDevice_BeginStateBlock, "D3DDevice_BeginStateBlock", xbp_block_call) \
    X(OP_D3DDevice_EndStateBlock, "D3DDevice_EndStateBlock", xbp_block_call) \
    X(OP_D3DDevice_CreateStateBlock, "D3DDevice_CreateStateBlock", xbp_block_call) \
    X(OP_D3DDevice_ApplyStateBlock, "D3DDevice_ApplyStateBlock", xbp_block_call) \
    X(OP_D3DDevice_CaptureStateBlock, "D3DDevice_CaptureStateBlock", xbp_block_call) \
    X(OP_D3DDevice_DeleteStateBlock, "D3DDevice_DeleteStateBlock", xbp_block_call) \
    X(OP_D3DDevice_EnableOverlay, "D3DDevice_EnableOverlay", xbp_overlay_call) \
    X(OP_D3DDevice_UpdateOverlay, "D3DDevice_UpdateOverlay", xbp_overlay_call) \
    X(OP_D3DDevice_GetOverlayUpdateStatus, "D3DDevice_GetOverlayUpdateStatus", xbp_overlay_call)
#define XBP_ENUM(id, name, handler) id,
typedef enum { OP_UNKNOWN, OP_IGNORED, XBP_D3D_OPS(XBP_ENUM) } XbpOp;
#undef XBP_ENUM
#endif
