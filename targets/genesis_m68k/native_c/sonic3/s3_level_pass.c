/* One pass of a level's main loop at a higher rate. The players, the camera and the picture go on in every pass. What
 * counts frames, and all the zone's own events, go on once in a frame of the console: what comes before the objects in
 * the frame's first pass, so that the players see it on their whole way, and the objects and the rest in its last.
 *
 * The planes follow the camera in every pass. The routine that scrolls them also runs the zone's events, and those keep
 * timers, counters and drawing steps of their own. So between two frames it runs as a preview: what it gives the
 * picture stays, and the rest of the memory is as it was before. */
#include <string.h>
#include "s3_guest.h"
#include "s3_rate.h"

#define LEVEL_FRAMES AT(0xFE04)
#define IS_DEMO AT(0xFFF0)
#define PADS AT(0xF604)
enum { PRESSED = 1, PAD_2 = 2, START = 0x80, STARTS = 0x8080, LEAVES_DEMO = 4, MEMORY = 65536 };
enum { CAMERA = 0xEE78, CAMERA_SIZE = 8, PLAYER = 0xB010, PLAYER_SIZE = 8 };

/* What the planes' routine gives the picture: the lines' scroll table, the planes' places and the tiles drawn so far,
 * the columns' scroll table, the tiles to send, and the scroll of the whole planes */
static const u16 picture[][2] = {
    {0xE000, 0xE380}, {0xEE80, 0xEE8C}, {0xEE94, 0xEEA4}, {0xEEEA, 0xEF3A}, {0xF100, 0xF580}, {0xF616, 0xF61A},
};
static u8 before[MEMORY], after[MEMORY];

static int has_changed(u32 at, u32 size) { return memcmp(before + at, after + at, size) != 0; }

static void preview_planes(void)
{
    memcpy(before, ram, MEMORY);
    call(0x4B48, 0x392CC);
    memcpy(after, ram, MEMORY);
    memcpy(ram, before, MEMORY);
    /* An event moves the whole act: that has to be seen in one go, so this pass keeps the planes it has. */
    if (has_changed(CAMERA, CAMERA_SIZE) || has_changed(PLAYER, PLAYER_SIZE)) return;
    for (u32 i = 0; i < sizeof picture/sizeof *picture; ++i)
        memcpy(ram + picture[i][0], after + picture[i][0], picture[i][1] - picture[i][0]);
}

/* A demo holds its buttons for a frame, and presses them once. Start on either pad leaves it at any time. */
static void play_demo(int is_first)
{
    if (is_first) call(0x4B24, 0x5874);
    if (!rw(IS_DEMO)) return;
    if (is_first) {
        S3->demo[0] = (u8)rb(PADS);
        return;
    }
    if ((rb(PADS + PRESSED) | rb(PADS + PAD_2 + PRESSED)) & START) wb(GAME_MODE, LEAVES_DEMO);
    wb(PADS, S3->demo[0]);
    wb(PADS + PRESSED, 0);
    ww(PADS + PAD_2, rw(PADS + PAD_2) & STARTS);
}

void s3_stop_pass(void)
{
    if (s3_pass) S3->phase = (S3->phase + gen_native_hz()) % gen_sim_hz();
    s3_pass = s3_shares = 0;
    gen_hurry(0);
}

void s3_begin_pass(void)
{
    gen_hurry(1);
    s3_pass = s3_shares = 1;
    int is_first = !s3_is_between();
    if (is_first) ww(LEVEL_FRAMES, rw(LEVEL_FRAMES) + 1);
    play_demo(is_first);
    if (is_first) {
        call(0x4B28, 0x332A);  /* moving colours */
        call(0x4B2E, 0x3A064); /* a zone's special events */
    }
    call(0x4B34, 0x1919E);
}

void s3_end_pass(void)
{
    int tick = is_tick();
    call(0x4B42, 0x1A478);
    if (tick) call(0x4B48, 0x392CC);
    else preview_planes();
    call(0x4B4E, 0x50DE);
    if (tick) {
        call(0x4B56, 0xF5F2);  /* rings */
        call(0x4B5C, 0x26A92); /* moving tiles */
        call(0x4B62, 0x1A0A);  /* and what waits to be unpacked */
        call(0x4B66, 0x1DB2);
    }
    call(0x4B6C, 0x594A);
    if (tick) call(0x4B70, 0x59E0);
    call(0x4B74, 0x1938E);
    call(0x4B7A, 0x19CF2);
    s3_stop_pass();
}
