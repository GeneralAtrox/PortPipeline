/* RenderSprites: the display lists to the sprite table, once for the picture or once for each half of a split screen. */
#include "draw_object.h"

static void hide_unused(u32 pc)
{
    u32 left = D[7] & 0x8000 ? 0 : low(D[7]) + 1;
    RUN(pc, pc + 14, left ? 20 + 26*left : 14) {
        tested(D[7], WORD);
        if (left) {
            quick(0, 0);
            for (; left; --left, A[6] += 8) ww(A[6], 0);
            setw(&D[7], 0xFFFF);
        }
    }
}

/* One half of the split screen. at: where its first list is tested */
static void draw_half(const Pass *p, u32 at)
{
    u32 pending = p->kind == BOTTOM, more; /* the byte of each list's count that this half uses up */
    do {
        u32 bytes = byte_at(at, A[5] + 1);
        RUN(at, bytes ? p->object : p->done + 6, (pending ? 12u : 16u) + (bytes ? 20u : 10u)) {
            if (!pending) wb(A[5], bytes);
            tested(bytes, BYTE);
            if (bytes) A[4] = A[5] + 2;
        }
        while (bytes) {
            draw_object(p);
            bytes = (byte_at(p->done, A[5] + pending) - 2) & 0xFF;
            RUN(p->done, bytes ? p->object : p->done + 6 + 2*pending, (pending ? 16u : 12u) + (bytes ? 10u : 12u))
                wb(A[5] + pending, alu_sub(2, rb(A[5] + pending), BYTE, 0, 0));
        }
        u32 end = p->done + 6 + 2*pending;
        more = A[5] + 0x80 < END_OF_LISTS;
        RUN(end, more ? at : end + 14, more ? 32u : 34u) {
            A[5] += 0x80;
            compared(A[5], END_OF_LISTS, LONG);
        }
    } while (more);
}

static void split_screen(void)
{
    u32 half = word_at(0x19856, SCREEN_HALF), rings;
    RUN(0x19856, 0x19872, half ? 64u : 54u) {
        D[7] = 0x4D;
        D[6] = 0;
        A[5] = DISPLAY_LISTS;
        A[3] = AT(0xEE80);
        A[6] = half ? 0xFF7890 : AT(0xF810);
        tested(half, WORD);
    }
    rings = byte_at(0x19872, AT(0xF711));
    RUN(0x19872, rings ? 0x19878u : 0x1987Eu, rings ? 20u : 22u) tested(rings, BYTE);
    if (rings) call(0x19878, 0xE8C0);
    draw_half(&passes[TOP], 0x1987E);
    hide_unused(0x19938);
    gen_sync(0x19946);
    u32 linked = rl(AT(0xAD02)) == 0xB000B04A;
    RUN(0x19946, 0x19958, linked ? 58u : 40u) {
        D[0] = rl(AT(0xAD02));
        compared(D[0], 0xB000B04A, LONG);
        if (linked) {
            D[0] = 0xB04AB000;
            wl(AT(0xAD02), D[0]);
            tested(D[0], LONG);
        }
    }
    half = word_at(0x19958, SCREEN_HALF);
    RUN(0x19958, 0x19974, half ? 64u : 54u) {
        D[7] = 0x4F;
        tested(0x4F, LONG);
        A[5] = DISPLAY_LISTS;
        A[3] = AT(0xEE68);
        A[6] = half ? 0xFF7D80 : 0xFF7B00;
        tested(half, WORD);
    }
    rings = byte_at(0x19974, AT(0xF711));
    RUN(0x19974, rings ? 0x1997Au : 0x19980u, rings ? 20u : 22u) tested(rings, BYTE);
    if (rings) call(0x1997A, 0xE930);
    draw_half(&passes[BOTTOM], 0x19980);
    hide_unused(0x19A3A);
    RUN(0x19A48, 0x19A4C, 16) wb(AT(0xEF3E), 0xFF);
    rts(0x19A4C);
}

static void draw_lists(void)
{
    const Pass *p = &passes[ONE];
    u32 more;
    do {
        observe(0x193B8);
        u32 bytes = rw(A[5]);
        RUN(0x193B8, bytes ? p->object : 0x19454u, bytes ? 28u : 18u) {
            tested(bytes, WORD);
            if (bytes) A[4] = A[5] + 2;
        }
        while (bytes) {
            draw_object(p);
            bytes = low(word_at(p->done, A[5]) - 2);
            RUN(p->done, bytes ? p->object : 0x19454u, bytes ? 22u : 24u) ww(A[5], alu_sub(2, rw(A[5]), WORD, 0, 0));
        }
        u32 first = A[5] == DISPLAY_LISTS, zone = word_at(0x19454, ZONE_ACT);
        RUN(0x19454, first && zone == 0x900 ? 0x19464u : 0x1946Au, !first ? 24u : zone == 0x900 ? 46u : 48u) {
            compared(A[5], DISPLAY_LISTS, LONG);
            if (first) compared(zone, 0x900, WORD);
        }
        if (first && zone == 0x900) call(0x19464, 0x1AF14);
        more = A[5] + 0x80 < END_OF_LISTS;
        RUN(0x1946A, more ? 0x193B8u : 0x19478u, more ? 32u : 34u) {
            A[5] += 0x80;
            compared(A[5], END_OF_LISTS, LONG);
        }
    } while (more);
}

/* A sprite at X 0 hides the ones behind it on its lines. The first at X $7C0 is made one. */
static void place_mask(void)
{
    if (!word_at(0x19490, AT(0xEF3A))) {
        RUN(0x19490, 0x194B8, 22) tested(0, WORD);
        return;
    }
    if (!gen_run(0x19490, 0x194B8, 2300)) return;
    ww(AT(0xEF3A), 0);
    A[0] = AT(0xF7FC);
    setw(&D[0], 0x7C0);
    D[1] = 0x4F;
    gen_native_charge(56);
    int found;
    do {
        A[0] += 8;
        compared(0x7C0, rw(A[0]), WORD);
        found = rw(A[0]) == 0x7C0;
        if (!found) setw(&D[1], D[1] - 1);
        gen_native_charge(found ? 28u : low(D[1]) == 0xFFFF ? 30u : 26u);
    } while (!found && low(D[1]) != 0xFFFF);
    gen_native_charge(found ? 40u : 10u);
    if (!found) return;
    ww(A[0] + 2, 1);
    ww(A[0] + 10, 0);
    tested(0, WORD);
}

void RenderSprites(void)
{
    observe(0x1938E);
    u32 two = rw(TWO_PLAYER);
    if (two) {
        RUN(0x1938E, 0x19856, 22) tested(two, WORD);
        split_screen();
        return;
    }
    u32 rings = rb(AT(0xF711));
    RUN(0x1938E, rings ? 0x193ACu : 0x193B8u, rings ? 76u : 78u) {
        D[7] = 0x4F;
        D[6] = 0;
        A[5] = DISPLAY_LISTS;
        A[3] = AT(0xEE80);
        A[6] = AT(0xF800);
        tested(rings, BYTE);
    }
    if (rings) {
        call(0x193AC, 0xE8C8);
        observe(0x193B2);
        call(0x193B2, 0xF816);
    }
    draw_lists();
    observe(0x19478);
    u32 left = D[7] & 0x8000 ? 0 : low(D[7]) + 1;
    RUN(0x19478, 0x19490, (left ? 20 + 26*left : 14) + 24) {
        setw(&D[6], D[7]);
        if (left) {
            D[0] = 0;
            for (; left; --left, A[6] += 8) ww(A[6], 0);
            setw(&D[7], 0xFFFF);
        }
        setw(&D[6], alu_sub(low(D[6] - 0x4F), 0, WORD, 0, 0));
        wb(AT(0xF62C), D[6]);
        tested(D[6], BYTE);
    }
    place_mask();
    rts(0x194B8);
}
