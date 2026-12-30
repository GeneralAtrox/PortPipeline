/* D3D8 state blocks record the supported device state a title sets between
 * Begin and End, or capture all supported state in the requested category.
 *
 * LTCG titles inline SetTextureStageState: the store goes to D3D's texture-state table and sets a byte of the
 * state-block flags, which D3D::ClearStateBlockFlags zeroes and EndStateBlock reads, even when the value is
 * unchanged. Recording reads those bytes, so a state set to the value it already had is still part of the block
 * (Deathrow's highlighted menu button left its colour operation on the next icons when it was not). */
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include "xbp_d3d.h"
#include "base.h"

#define INVALID_CALL 0x8876086Cu
#define OUT_OF_MEMORY 0x8007000Eu

typedef struct BlockState {
    XbpD3d device;
    f32x constants[192][4];
} BlockState;

typedef struct StateBlock {
    BlockState values;
    u8 mask[sizeof(BlockState)];
    u32 token;
    struct StateBlock *next;
} StateBlock;

static StateBlock *s_blocks;
static u8 s_record_mask[sizeof(BlockState)];
static u32 s_token;
static int s_recording;
static u32 s_flags, s_flag_bytes, s_tss_flags, s_flags_found;

static u32 le32(const u8 *p) { return (u32)p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24; }

#ifndef XBP_GPU_REPLAY
/* ClearStateBlockFlags zeroes the flags: mov ecx, dwords; mov edi, base; rep stosd */
static void find_flag_array(void)
{
    for (u32 i = 0; i < xbp_fn_count; i++) {
        const XbpFn *f = &xbp_fn_table[i];
        const u8 *p = f->name && !strcmp(f->name, "D3D::ClearStateBlockFlags") ? xbp_ram(f->addr, 48u) : NULL;
        for (u32 k = 0; p && k + 12u <= 48u; k++)
            if (p[k] == 0xB9 && p[k + 5] == 0xBF && p[k + 10] == 0xF3 && p[k + 11] == 0xAB && le32(p + k + 1) < 0x400u) {
                s_flags = le32(p + k + 6), s_flag_bytes = le32(p + k + 1) * 4u;
                return;
            }
    }
}

/* The flag of texture state (stage, state) is s_tss_flags + stage + 4 * state. Inline setters store a flag byte
 * next to the table entry it names, by stage register (mov byte [ecx+F], 1 ... shl ecx, 7; mov [ecx+T], v) or at
 * fixed addresses (mov byte [F], 1; mov [T], r). Each pair votes for a start; the most common wins. */
static void find_tss_flags(void)
{
    u32 slot = g_xd.tss_guest, n = xbp_image_size, best = 0, votes = 0;
    const u8 *code = xbp_ram(xbp_image_base, n);
    u32 cand[64], count[64], used = 0;
    if (!code || !slot || !s_flags) return;
    for (u32 i = 0; i + 7u <= n && used < 64u; i++) {
        int indexed = code[i] == 0xC6 && code[i + 1] == 0x81, fixed = code[i] == 0xC6 && code[i + 1] == 0x05;
        u32 f = (indexed || fixed) && code[i + 6] == 1u ? le32(code + i + 2) : 0, start = 0;
        if (!f || f < s_flags || f >= s_flags + s_flag_bytes) continue;
        for (u32 j = i + 7u; j + 6u <= n && j < i + 40u && !start; j++) {
            u32 modrm = code[j + 1], t = le32(code + j + 2), at = t - slot;
            int store = (code[j] == 0xC7 || code[j] == 0x89) && (indexed ? (modrm & 0xC0u) == 0x80u : (modrm & 0xC7u) == 0x05u);
            if (!store || t < slot || at >= (indexed ? 0x80u : 0x200u) || (at & 3u)) continue;
            start = indexed ? f - at : f - (at >> 7) - ((at >> 2) & 31u) * 4u;
        }
        if (!start || start < s_flags || start + 128u > s_flags + s_flag_bytes) continue;
        u32 k = 0;
        while (k < used && cand[k] != start) k++;
        if (k == used) cand[used] = start, count[used++] = 0;
        count[k]++;
    }
    for (u32 k = 0; k < used; k++)
        if (count[k] > votes) best = cand[k], votes = count[k];
    if (votes >= 2u) s_tss_flags = best;
}
#endif

static void find_flags(void)
{
    if (s_flags_found) return;
    s_flags_found = 1;
#ifndef XBP_GPU_REPLAY /* a pack carries no code: blocks record what the calls set */
    find_flag_array();
    find_tss_flags();
#endif
    port_log("d3d state blocks: flags %08x (%u bytes), texture states from %08x\n", s_flags, s_flag_bytes, s_tss_flags);
}

/* The texture states the title flagged while recording */
static void mark_flagged(void)
{
    const u8 *flags, *table;
    find_flags();
    if (!s_tss_flags || (flags = xbp_ram(s_tss_flags, 128u)) == NULL || (table = xbp_ram(g_xd.tss_guest, sizeof g_xd.tss)) == NULL) return;
    for (u32 stage = 0; stage < 4u; stage++) {
        u32 op = le32(table + stage * 128u + 12u * 4u);
        if (!op || op > 26u) continue; /* the stage xbp_d3d_tss_sync leaves alone */
        for (u32 state = 0; state < 32u; state++)
            if (flags[stage + 4u * state])
                memset(s_record_mask + offsetof(BlockState, device.tss[stage][state]), 1, sizeof g_xd.tss[0][0]);
    }
}

/* Recording starts the flags from zero and its end puts back what the title had set before, so guest memory is
 * what it was when the kit ignored the flags and states and replays made before still verify. */
static u8 *s_kept;
static int s_cleared;
static void clear_flags(void)
{
    u8 *flags;
    find_flags();
    if (s_cleared || !s_flag_bytes || (flags = xbp_ram(s_flags, s_flag_bytes)) == NULL) return;
    if (!s_kept && (s_kept = (u8 *)malloc(s_flag_bytes)) == NULL) return;
    memcpy(s_kept, flags, s_flag_bytes);
    xbp_dirty(flags, s_flag_bytes); memset(flags, 0, s_flag_bytes);
    s_cleared = 1;
}

static void restore_flags(void)
{
    u8 *flags = s_cleared ? xbp_ram(s_flags, s_flag_bytes) : NULL;
    if (flags) xbp_dirty(flags, s_flag_bytes);
    for (u32 i = 0; flags && i < s_flag_bytes; i++) flags[i] |= s_kept[i];
    s_cleared = 0;
}

void xbp_block_sync_recording(void)
{
    /* LTCG inlines BeginStateBlock, including its CDevice recording bit. */
    if (!s_recording && g_xd.device && (rd32(g_xd.device + 8u) & 0x20u)) {
        memset(s_record_mask, 0, sizeof s_record_mask);
        s_recording = 1;
    }
}

void xbp_block_mark(const void *field, size_t size)
{
    if (s_recording) {
        size_t offset = (size_t)((const u8 *)field - (const u8 *)&g_xd);
        memset(s_record_mask + offset, 1, size);
    }
}

void xbp_block_mark_constant(u32 at)
{
    if (s_recording)
        memset(s_record_mask + offsetof(BlockState, constants) + at * sizeof g_xbp_vc[0], 1, sizeof g_xbp_vc[0]);
}

#define MARK(mask, member) memset((mask) + offsetof(BlockState, device.member), 1, sizeof g_xd.member)

static void select_state(u8 *mask, u32 type)
{
    if (type != 3u) {
        MARK(mask, tex); MARK(mask, pal); MARK(mask, tss); MARK(mask, tfactor); MARK(mask, pshader); MARK(mask, fog);
        MARK(mask, ps_const); MARK(mask, ps_written); MARK(mask, switched);
        MARK(mask, table_fog);
        MARK(mask, zenable); MARK(mask, fill); MARK(mask, stencil); MARK(mask, simple);
    }
    if (type != 2u) {
        MARK(mask, stream); MARK(mask, stride); MARK(mask, ib); MARK(mask, base_vertex);
        MARK(mask, xf); MARK(mask, vp); MARK(mask, vshader); MARK(mask, cull); MARK(mask, front);
        MARK(mask, constant_mode); MARK(mask, material); MARK(mask, lights); MARK(mask, lights_on); MARK(mask, ambient);
        MARK(mask, color_vertex); MARK(mask, diffuse_source); MARK(mask, ambient_source); MARK(mask, emissive_source);
        MARK(mask, point); MARK(mask, lighting); MARK(mask, lights_high); MARK(mask, more_lights);
        memset(mask + offsetof(BlockState, constants), 1, sizeof g_xbp_vc);
    }
}

static void copy_masked(void *dest, const void *src, const u8 *mask, size_t size)
{
    u8 *d = dest;
    const u8 *s = src;
    for (size_t i = 0; i < size; i++)
        if (mask[i]) xbp_dirty(d + i, 1), d[i] = s[i];
}

static void transfer(StateBlock *block, int apply)
{
    const u8 *constants = block->mask + offsetof(BlockState, constants);
    xbp_d3d_tss_sync();
    if (apply) {
        copy_masked(&g_xd, &block->values.device, block->mask, sizeof g_xd);
        xbp_restore_transforms();
        xbp_restore_light_states(block->mask + offsetof(BlockState, device));
        if (g_xd.tss_guest) {
            u8 *table = xbp_ram(g_xd.tss_guest, sizeof g_xd.tss);
            if (table) copy_masked(table, g_xd.tss, block->mask + offsetof(BlockState, device.tss), sizeof g_xd.tss);
        }
        copy_masked(g_xbp_vc, block->values.constants, constants, sizeof g_xbp_vc);
        if (block->mask[offsetof(BlockState, device.ib)]) xbp_d3d_sync_indices();
    } else {
        copy_masked(&block->values.device, &g_xd, block->mask, sizeof g_xd);
        copy_masked(block->values.constants, g_xbp_vc, constants, sizeof g_xbp_vc);
    }
}

static u32 create(u32 type, u32 out)
{
    StateBlock *block;
    if (!out || !xbp_ram(out, 4u)) return INVALID_CALL;
    block = (StateBlock *)calloc(1, sizeof *block);
    if (!block) return OUT_OF_MEMORY;
    if (type) select_state(block->mask, type);
    else memcpy(block->mask, s_record_mask, sizeof block->mask);
    transfer(block, 0);
    block->token = ++s_token;
    block->next = s_blocks;
    s_blocks = block;
    wr32(out, block->token);
    return 0;
}

int xbp_block_call(XbpOp op, XbCpu *c, u32 *ret)
{
    StateBlock **at;
    u32 token;
    int apply, capture, remove;
    if (op == OP_D3D_NS_ClearStateBlockFlags) {
        memset(s_record_mask, 0, sizeof s_record_mask);
        clear_flags();
        return *ret = 0, 1;
    }
    if (op == OP_D3DDevice_BeginStateBlock) {
        if (s_recording) return *ret = INVALID_CALL, 1;
        memset(s_record_mask, 0, sizeof s_record_mask);
        clear_flags();
        s_recording = 1;
        if (g_xd.device) wr32(g_xd.device + 8u, rd32(g_xd.device + 8u) | 0x20u);
        return *ret = 0, 1;
    }
    if (op == OP_D3DDevice_EndStateBlock) {
        if (g_xd.device) wr32(g_xd.device + 8u, rd32(g_xd.device + 8u) & ~0x20u);
        xbp_d3d_tss_sync();
        if (s_recording) mark_flagged();
        restore_flags();
        s_recording = 0;
        *ret = create(0, D3A(0));
        memset(s_record_mask, 0, sizeof s_record_mask);
        return 1;
    }
    if (op == OP_D3DDevice_CreateStateBlock) {
        u32 type = D3A(0);
        return *ret = type >= 1u && type <= 3u && !s_recording ? create(type, D3A(1)) : INVALID_CALL, 1;
    }
    apply = op == OP_D3DDevice_ApplyStateBlock;
    capture = op == OP_D3DDevice_CaptureStateBlock;
    remove = op == OP_D3DDevice_DeleteStateBlock;
    if (!apply && !capture && !remove) return -1;
    token = D3A(0);
    at = &s_blocks;
    while (*at && (*at)->token != token) at = &(*at)->next;
    if (!*at || s_recording) return *ret = INVALID_CALL, 1;
    if (remove) {
        StateBlock *block = *at;
        *at = block->next;
        free(block);
    } else transfer(*at, apply);
    return *ret = 0, 1;
}

#ifndef XBP_GPU_REPLAY
#include "xbp_rewind_internal.h"
static StateBlock *saved[RW_TOTAL];

void xbp_net_blocks(RwState *s)
{
    RW(s_record_mask); RW(s_token); RW(s_recording);
    for (StateBlock *b = s_blocks; b; b = b->next) {
        RW(b->values); RW(b->mask); RW(b->token);
    }
}

static void discard_blocks(StateBlock **head)
{
    while (*head) {
        StateBlock *b = *head;
        *head = b->next;
        free(b);
    }
}

void rw_blocks_drop(unsigned slot) { discard_blocks(&saved[slot]); }

void rw_blocks(RwState *s)
{
    StateBlock **out = s->load ? &s_blocks : &saved[s->slot];
    StateBlock *in = s->load ? saved[s->slot] : s_blocks;
    RW(s_record_mask); RW(s_token); RW(s_recording);
    discard_blocks(out);
    for (; in; in = in->next) {
        if (!s->load) s->extra += sizeof *in;
        *out = (StateBlock *)malloc(sizeof *in);
        if (!*out) { s->failed = 1; return; }
        **out = *in;
        out = &(*out)->next;
        *out = NULL;
    }
}
#endif
