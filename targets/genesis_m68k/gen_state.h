/* A frame boundary has no live instruction, scanline or DMA call stack.
   Keep the battery-backed save separate. Only its bus control is volatile. */
#undef port_log
#include "save_state.h"
#include "session.h"
#include "port_addon.h"

typedef struct { u32 mask; GenWideState current, pending; } GenAddonState;

/* Who drew the margins in a state: the active add-ons, or the top bit for a native package's own widescreen. */
static u32 wide_owner(void)
{
    u32 mask = port_addons_active_mask();
    return mask || !gen_wide_enabled() ? mask : 0x80000000u;
}

static const char *gen_identity(void)
{
    static char id[64];
    snprintf(id, sizeof id, "genesis-1-%08x-%02x", EXPECTED, REGION);
    if (gen_sim_hz() != gen_native_hz())
        snprintf(id, sizeof id, "genesis-1-%08x-%02x-%u", EXPECTED, REGION, gen_sim_hz());
    return id;
}

typedef struct { const char *tag; void *data; u32 bytes; } GenBlock;
#define PART(name) {#name, &name, sizeof name}
static const GenBlock blocks[] = {
    PART(m68k), PART(ram), PART(vram), PART(cram), PART(vsram), PART(regs), PART(io),
    PART(address), PART(mode), PART(pending), {"addrhi", &address_hi, sizeof address_hi},
    /* frame also saves the subtick, fractional Q16 and next audio clock phase. */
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

static int gen_state_save(SaveStateOut *out)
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
    if (ok && wide_owner()) {
        GenAddonState state = {wide_owner(), gen_wide, gen_pending};
        ok = save_state_block(out, "addons", 1, &state, sizeof state) &&
             save_state_block(out, "view", 1, &gen_view, sizeof gen_view);
        /* A fast pass can finish the next list before this field ends.
           Leave the native-rate state layout unchanged. */
        if (ok && gen_sim_hz() > gen_native_hz())
            ok = save_state_block(out, "nextview", 1, &gen_next_view, sizeof gen_next_view);
        const u8 *keep = gen_wide_keep ? gen_wide_keep->save(&n) : NULL;
        if (ok && keep) ok = save_state_block(out, "margin", gen_wide_keep->version, keep, n);
    }
#ifdef GEN_NATIVE_C
    if (ok && gen_sim_hz() != gen_native_hz()) ok = save_state_block(out, "package", 1, gen_package, sizeof gen_package);
    if (ok && native_active) ok = save_state_block(out, "nativec", 1, native_guest, sizeof native_guest);
#endif
    return ok;
}

static int gen_state_load(const SaveStateIn *in)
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
    GenWideLatch next = {0};
    const u8 *latch = save_state_find(in, "nextview", 1, &n);
    if (latch) {
        if (n != sizeof next) return 0;
        memcpy(&next, latch, n);
        if (next.strips > 0xffffff || next.stream > 1 || next.hud > 80) return 0;
    }
#ifdef GEN_NATIVE_C
    const u8 *guest = save_state_find(in, "nativec", 1, &n);
    if (guest && n != sizeof native_guest) return 0;
    const u8 *package = save_state_find(in, "package", 1, &n);
    if (package && n != sizeof gen_package) return 0;
#endif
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
#ifdef GEN_NATIVE_C
    if (package) memcpy(gen_package, package, sizeof gen_package);
    else memset(gen_package, 0, sizeof gen_package);
    native_restored(guest);
#endif
    if (state.mask && state.mask == wide_owner()) {
        gen_view = view;
        gen_next_view = next;
        gen_wide = state.current;
        gen_pending = state.pending;
        const u8 *keep = gen_wide_keep ? save_state_find(in, "margin", gen_wide_keep->version, &n) : NULL;
        if (keep && !gen_wide_keep->load(keep, n)) port_log("state: a bad margin block is left out\n");
    }
    update_rom_limit();
    return 1;
}

unsigned genesis_restored(void) { return frame + 1; }
static const SaveStateProvider gen_provider = {gen_identity, gen_state_save, gen_state_load};
