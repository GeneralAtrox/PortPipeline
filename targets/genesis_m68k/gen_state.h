/* A frame boundary has no live instruction, scanline or DMA call stack.
   Keep the battery-backed save separate. Only its bus control is volatile. */
#undef port_log
#include "save_state.h"
#include "session.h"
#include "port_addon.h"

typedef struct { u32 mask; GenWideState current, pending; } GenAddonState;

static const char *gen_identity(void)
{
    static char id[64];
    snprintf(id, sizeof id, "genesis-1-%08x-%02x", EXPECTED, REGION);
    return id;
}

typedef struct { const char *tag; void *data; u32 bytes; } GenBlock;
#define PART(name) {#name, &name, sizeof name}
static const GenBlock blocks[] = {
    PART(m68k), PART(ram), PART(vram), PART(cram), PART(vsram), PART(regs), PART(io),
    PART(address), PART(mode), PART(pending), {"addrhi", &address_hi, sizeof address_hi},
    PART(frame), PART(line), PART(fill), PART(virq), PART(vint_due), PART(hirq), PART(hcount),
    {"hint", &hint_enabled, sizeof hint_enabled}, {"sampled", &sampled_hint, sizeof sampled_hint},
    {"start", &line_start, sizeof line_start}, {"cycles", &line_cycles, sizeof line_cycles},
    {"phase", &remainder, sizeof remainder}, PART(fifo_due), {"next", &fifo_next, sizeof fifo_next},
    {"source", &dma_source, sizeof dma_source}, {"words", &dma_words, sizeof dma_words},
    {"half", &half_word, sizeof half_word}, {"savebus", &save_control, sizeof save_control},
    PART(ee), PART(cart_ram), {"pixels", pixels, 224 * sizeof pixels[0]}
};
#undef PART
#define BLOCKS_COUNT (sizeof blocks / sizeof blocks[0])

static int gen_save(SaveStateOut *out)
{
    u32 n = gen_audio_state(board, NULL, 0, 0);
    u8 *data = malloc(n);
    s64 mix[4];
    gen_audio_mix_state(board, mix, 0);
    int ok = data && gen_audio_state(board, data, n, 0) &&
             save_state_block(out, "chips", 1, data, n) &&
             save_state_block(out, "mix", 2, mix, sizeof mix);
    free(data);
    for (unsigned i = 0; ok && i < BLOCKS_COUNT; ++i)
        ok = save_state_block(out, blocks[i].tag, 1, blocks[i].data, blocks[i].bytes);
    if (ok && double_res)
        ok = save_state_block(out, "weave", 1, pixels[224], 224 * sizeof pixels[0]);
    if (ok && bank_mask) ok = save_state_block(out, "mapped", 1, rom, length);
    if (ok && port_addons_active_mask()) {
        GenAddonState state = {port_addons_active_mask(), gen_wide, gen_pending};
        ok = save_state_block(out, "addons", 1, &state, sizeof state) &&
             save_state_block(out, "view", 1, &gen_view, sizeof gen_view);
    }
    return ok;
}

static int gen_load(const SaveStateIn *in)
{
    /* A recording owns its input cursor. Loading another tick without
       moving it would silently feed the guest a different pad timeline. */
    if (session_replaying() && save_state_vblank(in) != frame + 1) {
        port_log("state: replay can only restore its current tick\n");
        return 0;
    }
    const u8 *parts[BLOCKS_COUNT], *mapped = NULL;
    u32 n;
    for (unsigned i = 0; i < BLOCKS_COUNT; ++i) {
        parts[i] = save_state_find(in, blocks[i].tag, 1, &n);
        if (!parts[i] || n != blocks[i].bytes) return 0;
    }
    const u8 *weave = save_state_find(in, "weave", 1, &n);
    if (weave && n != 224 * sizeof pixels[0]) return 0;
    if (bank_mask) {
        mapped = save_state_find(in, "mapped", 1, &n);
        if (!mapped || n != length) return 0;
    }
    GenAddonState state = {0};
    const u8 *addons = save_state_find(in, "addons", 1, &n);
    if (addons) {
        if (n != sizeof state) return 0;
        memcpy(&state, addons, n);
        if (state.current.width > GEN_MAX_W || state.pending.width > GEN_MAX_W ||
            state.current.sat_extra_n > 48 || state.pending.sat_extra_n > 48) return 0;
    }
    GenWideView view = {0};
    const u8 *v = save_state_find(in, "view", 1, &n);
    if (v) {
        if (n != sizeof view) return 0;
        memcpy(&view, v, n);
        if (view.cover > 24 || view.wait > 3 || view.closing > 1) return 0;
    }
    s64 mix[4];
    const u8 *m = save_state_find(in, "mix", 2, &n);
    int legacy = !m;
    if (legacy) m = save_state_find(in, "mix", 1, &n);
    if (!m || n != sizeof mix) return 0;
    memcpy(mix, m, n);
    const u8 *chips = save_state_find(in, "chips", 1, &n);
    if (!chips || !gen_audio_state(board, (void *)chips, n, 1)) return 0;
    if (legacy) gen_audio_load_legacy_mix(board, mix);
    else gen_audio_mix_state(board, mix, 1);
    for (unsigned i = 0; i < BLOCKS_COUNT; ++i)
        memcpy(blocks[i].data, parts[i], blocks[i].bytes);
    double_res = weave != NULL;
    if (weave) memcpy(pixels[224], weave, 224 * sizeof pixels[0]);
    if (mapped) memcpy(rom, mapped, length);
    port_addons_reset();
    if (state.mask && state.mask == port_addons_active_mask()) {
        gen_view = view;
        gen_wide = state.current;
        gen_pending = state.pending;
    }
    update_rom_limit();
    return 1;
}

unsigned genesis_restored(void) { return frame + 1; }
static const SaveStateProvider gen_provider = {gen_identity, gen_save, gen_load};
