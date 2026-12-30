/* Guest-thread cartridge extensions. PCs are byte offsets into the verified ROM. */
#pragma once
#include "gen_cpu.h"

#define GEN_MAX_W 560
typedef struct {
    u32 strips;
    u16 still;
    u8 cover, closing, wait, stream, hud;
} GenWideView;
extern GenWideView gen_view;
/* Prepared with gen_pending, published at the next display-list swap. */
typedef struct {
    u32 strips;
    u8 stream, hud;
} GenWideLatch;
extern GenWideLatch gen_next_view;
extern u32 (*gen_side_tile)(int plane, int x, int y, u32 original);
typedef struct {
    s16 left;
    u16 y, flags, tile; /* VDP format, including the Y bias */
} GenWideSprite;
typedef struct {
    u16 width;
    s16 shift_a, shift_b;
    u8 sat_valid, vsram_wrap[2], sat_extra_n;
    s16 sat_x[80];
    GenWideSprite sat_extra[48];
} GenWideState;

/* The producer may build next field's attributes while the VDP scans this one. */
extern GenWideState gen_wide, gen_pending;
/* Optional latched, column-major patterns for margin sprites. NULL uses VRAM. */
extern const u8 *gen_extra_art[48];
/* Optional margin producer for the latched field, including the first after a load. */
extern void (*gen_wide_prepare)(const u8 *vsram);
/* Optional: what the margin producer itself carries from field to field, as one block of a state. save gives NULL when
   there is nothing, and the state is then as without it. load comes after the producer's reset, with gen_wide back. It
   checks the whole block first, and returns 0 with nothing changed if it is wrong. No pointers in the block. */
typedef struct {
    u32 version;
    const u8 *(*save)(u32 *bytes);
    int (*load)(const u8 *data, u32 bytes);
} GenWideKeep;
extern const GenWideKeep *gen_wide_keep;
/* The first 2*side bytes hold the margins. A sprite culled by its centre
   can still overlap the field by half a 32-dot piece. The two fixed tails
   hold those pixels (zero transparent, bit 7 priority, low six bits colour). */
#define GEN_OVERLAP 16
#define GEN_BORDER_END (GEN_MAX_W-320)
typedef u8 GenBorderRow[GEN_BORDER_END + 2*GEN_OVERLAP];
extern int (*gen_border)(GenBorderRow *rows, const u8 *vsram);
extern int gen_border_side;
extern u8 ram[], rom[], vram[], regs[];
typedef int (*GenHook)(u32 pc); /* return nonzero only if the instruction was replaced */
void gen_hook_cart(u32 hash, u32 bytes);
#ifdef GEN_NO_HOOKS /* no add-on is linked: no table, no test before an instruction, nothing to register with */
#define gen_hook_count 0u
#else
extern u32 gen_hook_count;
extern u8 *gen_pc_hooked;
#endif
u32 gen_rom_hash(void);
int gen_hook_add(const void *owner, const u32 *pcs, unsigned n, GenHook enter);
void gen_hook_remove(const void *owner);
int gen_hook_enter(u32 pc);
int gen_wide_enabled(void);
