/* Shared-start lockstep repair. A checkpoint contains the guest memory
 * image and content IDs for its parked processors and devices. Identical
 * components are reused in place. Different native continuations cannot
 * be reconstructed from x86 registers alone and must fail closed. */
#include <compressapi.h>
#include "xbp_d3d.h"
#pragma comment(lib, "cabinet.lib")

void xbp_net_jumps(RwState *s);
void xbp_net_calls(RwState *s);
void xbp_net_queries(RwState *s);
void xbp_net_blocks(RwState *s);
void xbp_net_gpu(RwState *s);

enum { NET_IMAGE = 2 * XBP_RAM_SIZE + RW_MMIO_SIZE, NET_LIMIT = 64 << 20 };
typedef struct XboxCheckpoint {
    u32 version, frame;
    u8 cpu[32], kernel[32], video[32], audio[32], surfaces[32], memory[32];
} XboxCheckpoint;

static int identify_part(RwState *s, u8 sha[32])
{
    int ok = !s->failed && s->pos <= UINT32_MAX && digest(s->data, (u32)s->pos, sha);
    s->pos = 0;
    return ok;
}

/* A draw that only other seats see goes before its target and textures are looked at. What those steps skip is counted
 * for the log alone, and is the one part of the device that a camera per seat may change. */
static void identify_device(RwState *s)
{
    u32 rt = g_xd.skipped_rt, fmt = g_xd.skipped_fmt;
    if (xbp_local.seat_view) g_xd.skipped_rt = g_xd.skipped_fmt = 0;
    rw_device(s);
    g_xd.skipped_rt = rt, g_xd.skipped_fmt = fmt;
}

static int identify_machine(XboxCheckpoint *c)
{
    RwState store = {0}, *s = &store;
    c->version = 1;
    c->frame = xbp_frame_number();
    if (!xbp_deterministic_clock || rw_hdd_busy()) return 0;
    RW(*host_virt_ptr());
#ifdef RW_FIBERS
    xbp_net_threads(s);
#endif
    xbp_net_jumps(s);
    xbp_net_calls(s);
    rw_cpu(s);
    int ok = identify_part(s, c->cpu);
    rw_memory(s); rw_sync(s); rw_kernel(s); rw_apc(s); rw_disc(s); rw_io(s); rw_hle(s);
    ok &= identify_part(s, c->kernel);
    identify_device(s); rw_res(s); rw_state(s); rw_push(s); rw_vertices(s);
    rw_overlay(s); rw_draw(s); rw_shaders(s);
    for (u32 i = 0; i < g_xbp_nvsh; ++i)
        if (g_xbp_vsh[i]) RW(*g_xbp_vsh[i]);
    xbp_net_blocks(s); xbp_net_queries(s);
    ok &= identify_part(s, c->video);
    rw_audio(s);
    ok &= identify_part(s, c->audio);
    RW(c->frame);
    if (c->frame) xbp_net_gpu(s);
    ok &= identify_part(s, c->surfaces);
    free(s->data);
    return ok;
}

static int pack_state(void *ctx, u8 **data, u32 *bytes)
{
    (void)ctx;
    XboxCheckpoint h = {0};
    if (!identify_machine(&h)) return 0;
    u8 *image = malloc(NET_IMAGE), *out = malloc(NET_LIMIT);
    COMPRESSOR_HANDLE codec;
    SIZE_T size = 0;
    int ok = 0;
    if (image && out && CreateCompressor(COMPRESS_ALGORITHM_XPRESS_HUFF, NULL, &codec)) {
        memcpy(image, xbp_mem, XBP_RAM_SIZE);
        memcpy(image + XBP_RAM_SIZE, xbp_vm, XBP_RAM_SIZE);
        memcpy(image + 2 * XBP_RAM_SIZE, xbp_mmio, RW_MMIO_SIZE);
        ok = digest(image, NET_IMAGE, h.memory) &&
             Compress(codec, image, NET_IMAGE, out + sizeof h, NET_LIMIT - sizeof h, &size);
        CloseCompressor(codec);
    }
    free(image);
    if (!ok) { free(out); return 0; }
    memcpy(out, &h, sizeof h);
    *data = out;
    *bytes = (u32)(sizeof h + size);
    port_log("xbox online: checkpoint frame %u, %u bytes\n", h.frame, *bytes);
    return 1;
}

static int unpack_state(void *ctx, const u8 *data, u32 bytes)
{
    (void)ctx;
    XboxCheckpoint h, local = {0};
    if (bytes <= sizeof h || bytes > NET_LIMIT || !identify_machine(&local)) return 0;
    memcpy(&h, data, sizeof h);
    if (memcmp(&h, &local, offsetof(XboxCheckpoint, memory))) {
        port_log("xbox online: incompatible checkpoint %u vs %u, mismatches cpu %d kernel %d video %d audio %d targets %d\n",
                 h.frame, local.frame, !!memcmp(h.cpu, local.cpu, 32), !!memcmp(h.kernel, local.kernel, 32),
                 !!memcmp(h.video, local.video, 32), !!memcmp(h.audio, local.audio, 32), !!memcmp(h.surfaces, local.surfaces, 32));
        return 0;
    }
    u8 *image = malloc(NET_IMAGE);
    DECOMPRESSOR_HANDLE codec;
    SIZE_T size = 0;
    int ok = 0;
    if (image && CreateDecompressor(COMPRESS_ALGORITHM_XPRESS_HUFF, NULL, &codec)) {
        ok = Decompress(codec, data + sizeof h, bytes - sizeof h, image, NET_IMAGE, &size) &&
             size == NET_IMAGE && digest(image, NET_IMAGE, local.memory) && !memcmp(local.memory, h.memory, 32);
        CloseDecompressor(codec);
    }
    if (ok) {
        xbp_dirty(xbp_mem, 2u * XBP_RAM_SIZE); memcpy(xbp_mem, image, XBP_RAM_SIZE);
        memcpy(xbp_vm, image + XBP_RAM_SIZE, XBP_RAM_SIZE);
        memcpy(xbp_mmio, image + 2 * XBP_RAM_SIZE, RW_MMIO_SIZE);
        rw_texture_clear();
        port_log("xbox online: applied checkpoint at frame %u\n", h.frame);
    }
    free(image);
    return ok;
}
