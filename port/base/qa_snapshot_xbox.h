/* QASNAP01 payloads of an Original Xbox GPU pack: console 3 (QA_CON_XBOX), tier 2 (QA_SNAP_TIER_GPUPACK), no compression,
 * header flags 0. XemuHelpers (hw/xbox/qa/snapshot_loader.c) reads the same bytes. Every word is little-endian.
 *   META (sub_version 1): UTF-8 JSON, schema "phangrade.qa_snapshot.v1", console "xbox", tier 2, base_vblank,
 *        frame_span, game_id, rtc_seed, ram_byte_order "little".
 *   GPU0 (sub_version 1): one QaXboxGpu0.
 *   RAM0 (sub_version 1): u32 block_count, then per block u32 phys_addr (0..0x03FFFFFF), u32 byte_len and the bytes,
 *        padded with zeros to 4. Loaded into the 64 MB UMA before the first record.
 *   FIFO (sub_version 1): QaXboxFifoCmd records. NV097: Kelvin method a (byte offset, below 0x2000) with parameter b.
 *        RAM_PATCH: b bytes at UMA a, which follow the record, padded with zeros to 4. FRAME_END: frame a (from 0) is
 *        complete; b is the colour surface it shows.
 * Nearest existing: qa_snapshot.h is the container; dc_qa_snapshot.c fills it for the Dreamcast. */
#ifndef QA_SNAPSHOT_XBOX_H
#define QA_SNAPSHOT_XBOX_H
#include <stdint.h>

#define QA_XB_UMA_SIZE 0x04000000u
enum { QA_XB_OP_NV097 = 0, QA_XB_OP_RAM_PATCH = 1, QA_XB_OP_FRAME_END = 2 };

#pragma pack(push, 1)
typedef struct QaXboxGpu0 {
    uint32_t width, height;
    uint32_t color_format;            /* NV097_SET_SURFACE_FORMAT_COLOR_*: 3 R5G6B5, 4/5 X8R8G8B8, 8 A8R8G8B8 */
    uint32_t zeta_format;             /* NV097_SET_SURFACE_FORMAT_ZETA_*: 1 Z16, 2 Z24S8 */
    uint32_t color_phys, color_pitch; /* UMA byte address, bytes per row */
    uint32_t zeta_phys, zeta_pitch;
    uint32_t clear_color;             /* ARGB8888 */
    uint32_t clear_depth;             /* 24-bit Z << 8 | stencil */
    uint32_t method_count;            /* QA_XB_OP_NV097 records in FIFO */
    uint32_t frame_count;             /* QA_XB_OP_FRAME_END records in FIFO, the header's frame_span */
    uint32_t reserved[4];
} QaXboxGpu0;

typedef struct QaXboxFifoCmd {
    uint32_t op, a, b;
} QaXboxFifoCmd;
#pragma pack(pop)

typedef char QaXboxGpu0Size[sizeof(QaXboxGpu0) == 64 ? 1 : -1];
typedef char QaXboxFifoCmdSize[sizeof(QaXboxFifoCmd) == 12 ? 1 : -1];
#endif
