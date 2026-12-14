/* Renegade Ops, XBLA 58410ABE, XDK 20764.6. */
#ifndef XB_GAME_H
#define XB_GAME_H
#define XB_GAME_NAME "Renegade Ops"
#define XB_TITLE_ID 0x58410abeu
#define XB_SECTIONS {0, 0, 0}
#define XB_TLS_RAW 0x82f26c00u
#define XB_TLS_SIZE 52u
#define XB_CACHE_TRANSLATED 1
#define XB_XMA_WINDOW 1
/* WriteAndUnlockContexts publishes the XMA HAL context. */
#define XB_XMA_SUBMIT 0x829890b0u
/* FMOD carries a second driver with its own context submission path. */
#define XB_XMA_SUBMIT_FMOD 0x829c7f78u
#define XB_RS_ROWS 0x82a60f48u
#define XB_SS_ROWS 0x82a61408u
/* 8291ce40 and 829202d4 index pointers by 0xc7e + target and 0xc98 + stage.
 * SetViewport at 8291d1a8 stores the six floats from +0x32c8. */
#define XB_SET_SURFACES 0x8291dba8u
#define XB_SET_RENDER_TARGET 0x8291d540u
#define XB_SET_DEPTH_STENCIL 0x8291d8d0u
/* The display resolve reads a second header over the same base-zero tiles. */
#define XB_EDRAM_DEFAULT 1
/* The display resolve flattens the HUD and scene into one anamorphic 1024x720 frame. */
#define XB_COMPOSITE_ASPECT (16.0f / 9.0f)
#define XB_GAMMA_REINTERPRET 1
#define XB_SHADOW_PACK_VS 0xfc91ca99u
#define XB_GUEST_VERTEX_DECL 1
#define XB_QUERY_BUFFER_SPACE 0x82925230u
#define XB_DEV_COMMAND_BUFFER 0x3650u
#define XB_RECORD_DEVICE_FLAG 0x2b3cu
#define XB_DEV_RT_SLOTS 0x31f8u
#define XB_DEV_TEXTURE_SLOTS 0x3260u
#define XB_DEV_VIEWPORT 0x32c8u
#define XB_D3D_DEVICE_HOLDER 0x820006d0u
#define XB_COMMAND_LISTENER 0x8216afd0u
#define XB_CONTENT_FREE_BYTES 0x40000000u
#define XB_UNMOUNTED_RELATIVE 1
#define XB_TITLE_SERVER_ENUM 0x821805c0u
/* Guest XEX modules at their preferred addresses. Each exports ordinals 1 and 2. */
#define XB_GUEST_MODULES \
    {"FragmentBundle_F.dll",  0x98000000u, 0x19000u, 0x9800f5f8u, 0x980176c8u}, \
    {"GuiFragments_F.dll",    0x87040000u, 0xb0000u, 0x870535d0u, 0x8705a000u}, \
    {"EffectFragments_F.dll", 0x87240000u, 0x90000u, 0x87251ab0u, 0x87255a00u}, \
    {"Pf2DFragments_F.dll",   0x87640000u, 0x80000u, 0x87651e50u, 0x87656400u}
#define XB_LIB_CALLS \
    {0x82922c00u, 0x82143720u}, /* D3DDevice_ClearF */ \
    {0x82919368u, 0x82746938u}, /* ?KickOff@CDevice@D3D@@QAAPAKXZ */ \
    {0x82924d60u, 0x82743190u}, /* D3DDevice_BeginCommandBuffer */ \
    {0x82925ec8u, 0x82743650u}, /* D3DDevice_EndCommandBuffer */ \
    {0x829262e8u, 0x82743a40u}, /* D3DDevice_RunCommandBuffer */ \
    {0x829194a8u, 0x82746e58u}, /* D3DDevice_IsFencePending */ \
    {0x82919618u, 0x82708b68u}, /* D3DDevice_BlockUntilIdle */ \
    {0x82919690u, 0x82746ed0u}, /* D3DDevice_InsertCallback */ \
    {0x829196e8u, 0x821d4cc0u}, /* D3DDevice_SetRingBufferParameters */ \
    {0x82919f00u, 0x821c65e8u}, /* D3DDevice_AddRef */ \
    {0x82919f28u, 0x8274f368u}, /* D3DDevice_Release */ \
    {0x8291a1d0u, 0x821c6920u}, /* D3DDevice_UnsetAll */ \
    {0x8291a500u, 0x821c6c50u}, /* Direct3D_CreateDevice */ \
    {0x8291cb88u, 0x8274e4e0u}, /* D3DDevice_SetScissorRect */ \
    {0x8291cc80u, 0x821c9428u}, /* D3DDevice_SetStreamSource */ \
    {0x8291cda0u, 0x821c9548u}, /* D3DDevice_SetIndices */ \
    {0x8291d410u, 0x821c9bf0u}, /* D3DDevice_SetViewport */ \
    {0x8291d540u, 0x821ca348u}, /* D3DDevice_SetRenderTarget */ \
    {0x8291d8d0u, 0x821ca070u}, /* D3DDevice_SetDepthStencilSurface */ \
    {0x8291ff48u, 0x821cc0c8u}, /* D3DDevice_CreateTexture */ \
    {0x82920068u, 0x821cc1e8u}, /* D3DDevice_CreateSurface */ \
    {0x82920d18u, 0x821ccea0u}, /* D3DDevice_SetVertexShaderConstantFN */ \
    {0x82920df0u, 0x821ccf78u}, /* D3DDevice_SetPixelShaderConstantFN */ \
    {0x82921010u, 0x821cd088u}, /* D3DDevice_SetPixelShader */ \
    {0x82921218u, 0x821cd248u}, /* D3DDevice_SetVertexShader */ \
    {0x82921430u, 0x821cd418u}, /* D3DDevice_SetVertexDeclaration */ \
    {0x829216b8u, 0x82758c98u}, /* D3DDevice_SetShaderGPRAllocation */ \
    {0x82922d38u, 0x82765b00u}, /* D3DDevice_Clear */ \
    {0x82923d70u, 0x821ce2f0u}, /* D3DDevice_Swap */ \
    {0x82926ac8u, 0x82761d90u}, /* D3DDevice_SetPredication */ \
    {0x82926c38u, 0x821d00a8u}, /* D3DDevice_BeginTiling */ \
    {0x829272a0u, 0x821d0708u}, /* D3DDevice_EndTiling */ \
    {0x82927dc0u, 0x821d74c0u}, /* D3DVertexBuffer_Unlock */ \
    {0x829290b8u, 0x821d8300u}, /* D3DVertexBuffer_Lock */ \
    {0x829291a8u, 0x821d0e58u}, /* D3DDevice_BeginVertices */ \
    {0x82929668u, 0x821d18f0u}, /* D3DDevice_DrawVertices */ \
    {0x82929a80u, 0x829fcfc0u}, /* D3DDevice_DrawIndexedVertices */ \
    {0x8292a0d0u, 0x826fecc0u}, /* D3DDevice_SetScreenExtentQueryMode */ \
    {0x8292e428u, 0x821d24b0u}, /* D3DDevice_Resolve */
#endif
