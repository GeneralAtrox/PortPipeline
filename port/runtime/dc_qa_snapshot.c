/* One-shot hardware export. Begin after T's handlers, before the next input poll.
 * Capture TA bytes at submission, before the backing lists can be reused. */
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include "pvr_fcap.h"
#include "dc_qa_lists.h"
#include "dc_qa_snapshot.h"
#include "dc_rewind_memory.h"
#include "qa_snapshot.h"
#include "qa_export.h"
#include "region_guard.h"
#include "sh4_context.h"
#include "aica_arm.h"
#include "tx/tx_rt.h"

enum { MAX_K = 60, BLOCK = 65536 };
int dc_snapshot_requested;
static const char *path;
static u32 base, span = 1, index, wait_pc, wait_pr;
static u16 tier = QA_SNAP_TIER_GPUPACK;
static char game[11], sha[65];
static QaSnapshot *writer;
static FILE *fifo;
static QaPad pads[MAX_K];
static QaOtherPad other[MAX_K * 4];
static struct Patch { u32 at, n; u8 bytes[5]; } *patches;
static u32 used, capacity;

int dc_snapshot_option(const char *key, const char *v)
{
    if (!strcmp(key, "--qa-snapshot-tier")) {
        if (v && !strcmp(v, "machine")) tier = QA_SNAP_TIER_MACHINE;
        else if (v && !strcmp(v, "gpupack")) tier = QA_SNAP_TIER_GPUPACK;
        else return -1;
    } else if (!strcmp(key, "--qa-snapshot-frames") || !strcmp(key, "--qa-dump-snapshot") ||
               !strcmp(key, "--qa-emit-snapshot")) {
        if (!v || !strspn(v, "0123456789")) return -1;
        char *end;
        errno = 0;
        u32 n = strtoul(v, &end, 10);
        if (errno) return -1;
        if (!strcmp(key, "--qa-snapshot-frames")) {
            if (!n || n > MAX_K || *end) return -1;
            span = n;
        } else {
            if (*end != ':' || !end[1] || path) return -1;
            base = n;
            path = end + 1;
        }
    } else return 0;
    dc_snapshot_requested = 1;
    return 2;
}

int dc_snapshot_init(const u8 *ip)
{
    if (!dc_snapshot_requested) return 1;
    if (!path || base > UINT32_MAX - span || !port_sha256_hex(ip, 256, sha)) return 0;
#ifndef PORT_QA_TX_ONLY
    if (tier == QA_SNAP_TIER_MACHINE) {
        port_log("qa-snapshot: machine requires --tx-mode only with guest stack inputs\n");
        return 0;
    }
#endif
    memcpy(game, ip + 64, 10);
    for (int i = 9; i >= 0 && game[i] == ' '; --i) game[i] = 0;
    for (const char *s = game; *s; s++)
        if (*s < 32 || *s > 126 || *s == '"' || *s == '\\') return 0;
    qa_clock_epoch();
    return game[0] != 0;
}

/* dispatch_thunks patches boot RAM only. Save its actual spans, including
 * short-jump destinations. Overlays loaded later replace those bytes. */
void dc_snapshot_patch(u32 addr, u32 n)
{
    if (!dc_snapshot_requested || tier != QA_SNAP_TIER_MACHINE) return;
    if (used == capacity) {
        capacity = capacity ? capacity * 2 : 1024;
        struct Patch *p = realloc(patches, capacity * sizeof *p);
        if (!p) port_exit("qa-snapshot: dispatch table allocation", 2);
        patches = p;
    }
    struct Patch *p = &patches[used++];
    p->at = addr - PORT_IMAGE_BASE;
    p->n = n;
    memcpy(p->bytes, (const void *)(uintptr_t)addr, n);
}

static int ram(void)
{
    u32 size, start = PORT_IMAGE_BASE - GUEST_RAM_BASE;
    const u8 *boot = port_boot_image(&size);
    if (!boot || start >= GUEST_RAM_SIZE || size > GUEST_RAM_SIZE - start) return 0;
    u8 *copy = malloc(GUEST_RAM_SIZE);
    if (!copy) return 0;
    memcpy(copy, (const void *)GUEST_RAM_BASE, GUEST_RAM_SIZE);
    int ok = 1;
    for (u32 i = 0; i < used; i++) {
        struct Patch *p = &patches[i];
        if (p->at >= size || size - p->at < p->n) { ok = 0; break; }
        u8 *dst = copy + start + p->at;
        if (!memcmp(dst, p->bytes, p->n)) memcpy(dst, boot + p->at, p->n);
    }
    ok = ok && qa_snapshot_add(writer, "RAM0", 0, copy, GUEST_RAM_SIZE);
    free(copy);
    return ok;
}

static int add(const char *tag, const void *data, u32 n)
{
    return qa_snapshot_add(writer, tag, (u16)index, data, n);
}

static int video(const PvrState *r, const u8 *vram)
{
    /* GPUPACK carries the same 0x005f0000 register bank that starts machine
     * MMIO. Sample it with the first submission (or the held vblank), keeping
     * FB_R_CTRL at 0x8044 and SPG_CONTROL at 0x80d0 out of the DCTA v2 ABI. */
    if (tier == QA_SNAP_TIER_GPUPACK) {
        static u32 regs[BLOCK / 4];
        memcpy(regs, (const void *)guest_hw_regs(), BLOCK);
        /* HLE Kamui may set only the clock bit, or leave timing entirely
         * blank. Match Flycast's progressive RGB565 defaults in the copy.
         * Keep programmed modes, including genuine half-rate scanout. */
        if (!(regs[0x8044/4] & ~0x00800000u) && !regs[0x805c/4] &&
            !regs[0x80d0/4] && !regs[0x80d8/4]) {
            regs[0x8044/4] = 0x00800005u;
            regs[0x805c/4] = (1u << 20) | (479u << 10) | 319u;
            if (!regs[0x804c/4]) regs[0x804c/4] = 160u;
            regs[0x80d8/4] = (524u << 16) | 857u;
            if (!regs[0x80e8/4]) regs[0x80e8/4] = 0x108u;
            if (!regs[0x80ec/4]) regs[0x80ec/4] = 0xa8u;
            if (!regs[0x80f0/4]) regs[0x80f0/4] = 0x00280028u;
            if (!regs[0x80f4/4]) regs[0x80f4/4] = 1024u;
        }
        if (!add("MMIO", regs, BLOCK)) return 0;
    }
    return add("VRAM", vram, PVRX_VRAM_SIZE) && add("GPU0", r, sizeof *r);
}

/* The helper advances the AICA after restoring these bytes. Preserve its
 * input before the mix task, without splitting an open FIFO chunk. */
static u8 audio[AICA_REG_SIZE + AICA_VOICES * 36], *wave;
static int mixed;

static void voices(void)
{
    memcpy(audio, g_aica_regs, AICA_REG_SIZE);
    dc_snapshot_envelopes(audio + AICA_REG_SIZE);
}

void dc_snapshot_before_mix(void)
{
    if (!writer || !pvr_snapshot_render || mixed) return;
    if (!wave) wave = malloc(AICA_RAM_SIZE);
    u8 *src = aica_ram();
    if (!wave || !src) port_exit("qa-snapshot: no sound memory", 2);
    memcpy(wave, src, AICA_RAM_SIZE);
    voices();
    mixed = 1;
}

static int sound(void)
{
    if (!mixed) voices();
    const u8 *src = mixed ? wave : aica_ram();
    mixed = 0;
    return add("ARAM", src, AICA_RAM_SIZE) && add("AUD0", audio, sizeof audio);
}

/* MMIO: Holly, CCN, guest_mem.c's nine P4 windows, two UTLB arrays, SQ. */
static int mmio(void)
{
    extern u8 port_sq_hw[64];
    FILE *f = qa_snapshot_begin(writer, "MMIO", 0);
    const void *hw = (const void *)guest_hw_regs();
    if (!f || !hw || fwrite(hw, BLOCK, 1, f) != 1 ||
        fwrite((const void *)GUEST_P4_CCN, BLOCK, 1, f) != 1) return 0;
    for (u32 i = 0; i < DC_P4_BLOCKS; i++) {
        void *p = dc_p4_block(i);
        if (!p || fwrite(p, BLOCK, 1, f) != 1) return 0;
    }
    for (u32 i = 0; i < 2; i++) {
        void *p = dc_utlb_array(i);
        if (!p || fwrite(p, 0x4000, 1, f) != 1) return 0;
    }
    return fwrite(port_sq_hw, sizeof port_sq_hw, 1, f) == 1;
}

void dc_snapshot_spin(u32 pc, u32 pr)
{
    wait_pc = pc;
    wait_pr = pr;
    port_wait_vblank();
    wait_pc = wait_pr = 0;
}

static int machine(void)
{
    extern u32 port_sh4_fpul;
    struct {
        u32 r[16], pc, pr, sr, gbr, vbr, mach, macl, fpul, fpscr;
        u32 fr[16], xf[16], bank[8], ssr, spc, sgr, dbr;
    } cpu = {0};
    u32 arm[17], disc = 1; /* GD_STAT_PAUSE */
    Sh4Context c;
    sh4_context_save(&c);
    memcpy(cpu.r, c.lo, sizeof c.lo);
    memcpy(cpu.r + 4, c.ro, sizeof c.ro);
    memcpy(cpu.r + 8, c.gs, sizeof c.gs);
#ifdef PORT_QA_TX_ONLY
    cpu.r[15] = *port_tx_floor();
#endif
    cpu.pc = base ? wait_pc : PORT_ENTRY_ADDR;
    cpu.pr = wait_pr;
    if (port_in_vblank_task() || guest_fold(cpu.pc) - GUEST_RAM_BASE >= GUEST_RAM_SIZE ||
        guest_fold(cpu.r[15]) - GUEST_RAM_BASE >= GUEST_RAM_SIZE) {
        port_log("qa-snapshot: no translated guest wait at vblank %u\n", base);
        return 0;
    }
    cpu.sr = (c.sr & ~1u) | (c.t & 1u);
    cpu.gbr = c.gbr;
    cpu.vbr = sh4_stc_vbr();
    cpu.fpul = port_sh4_fpul;
    cpu.fpscr = c.fpscr;
    memcpy(cpu.fr, c.fr, sizeof c.fr);
    memcpy(cpu.xf, c.xf, sizeof c.xf);
    dc_snapshot_arm(arm);
    port_vram_sync();
    return add("CPU0", &cpu, sizeof cpu) && add("CPU1", arm, sizeof arm) &&
           ram() && video(&g_pvr, pvr_vram()) && mmio() && sound() && add("DISC", &disc, sizeof disc);
}

static void poll_pads(void)
{
    for (u32 i = 0; i < 4; i++) {
        HostPad p;
        QaOtherPad *o = &other[index * 4 + i];
        o->connected = (u8)port_pad_player((int)i, &p);
        o->player = (u8)i;
        o->pad = (QaPad){index, index + 1, p.buttons, p.l, p.r, p.x, p.y};
        host_pad_right_stick(i, &o->rx, &o->ry);
        if (!i) pads[index] = o->pad;
    }
}

static int inputs(u32 n)
{
    FILE *f = qa_snapshot_begin(writer, "PADS", 0);
    u32 header[] = {0, n * sizeof(QaPad)}, tail[] = {0, 0, 0, n, n, n * 4 * sizeof(QaOtherPad)};
    return f && fwrite("PORTREC1", 8, 1, f) == 1 && fwrite(header, sizeof header, 1, f) == 1 &&
           fwrite(pads, sizeof *pads, n, f) == n && fwrite(tail, sizeof tail, 1, f) == 1 &&
           fwrite(other, sizeof *other, n * 4, f) == n * 4;
}

/* A paused helper has no previous display when the first sampled VI is
 * held. Retain the preceding submission until a fresh one supersedes it. */
static Submission last;
static u8 *last_vram;

static void remember(const PvrPass *passes, u32 count)
{
    if (!count) return;
    release_lists(&last);
    if (!last_vram) last_vram = malloc(PVRX_VRAM_SIZE);
    if (!last_vram || !pack_lists(&last, passes, count, base + 1u))
        port_exit("qa-snapshot: cannot retain display submission", 2);
    memcpy(last_vram, pvr_vram(), PVRX_VRAM_SIZE);
}

static void render(const PvrPass *passes, u32 count)
{
    int held = !index && !passes && last.header.pass_count;
    if (!held) {
        release_lists(&last);
        if (!pack_lists(&last, passes, count, base + index + 1))
            port_exit("qa-snapshot: invalid DCTA stream", 2);
    }
    if (!fifo && video(&last.header.regs, held ? last_vram : pvr_vram()))
        fifo = qa_snapshot_begin(writer, "FIFO", (u16)index);
    if (!fifo || !pvr_pack_stream(fifo, &last.header, last.passes))
        port_exit("qa-snapshot: unwritable DCTA stream", 2);
    release_lists(&last);
    free(last_vram);
    last_vram = NULL;
}

static int begin(void)
{
    int full = tier == QA_SNAP_TIER_MACHINE;
    QaSnapHeader h = {0};
    h.console_id = QA_CON_DC;
    h.tier = tier;
    h.base_vblank = base;
    h.frame_span = full ? 0 : span;
    h.rtc_unix_sec = 946684800ull + *host_virt_ptr() / VIRT_HZ;
    h.flags = full ? QA_SNAP_PRISTINE_CODE : 0;
    h.chunk_count = full ? 11 : 2 + 6 * span;
    writer = qa_snapshot_open(path, h);
    char meta[640];
    int n = snprintf(meta, sizeof meta, "{\"schema\":\"phangrade.qa_snapshot.v1\","
        "\"console\":\"dreamcast_sh4\",\"tier\":%u,\"base_vblank\":%u,\"game_id\":\"%s\","
        "\"disc_header_sha256\":\"%s\",\"rtc_seed\":%llu,\"ram_byte_order\":\"little\","
        "\"ignore_ram_ranges\":[],\"safe_point\":\"%s\"}", (unsigned)tier, base, game, sha,
        h.rtc_unix_sec, full && base ? "tc_spin" : "vblank_top");
    return n > 0 && n < (int)sizeof meta && add("META", meta, (u32)n);
}

void dc_snapshot_vblank(u32 vb)
{
    if (vb < base) {
        if (tier == QA_SNAP_TIER_GPUPACK) pvr_snapshot_render = remember;
        return;
    }
    if (vb == base) {
        if (!begin()) port_exit("qa-snapshot: cannot begin", 2);
        if (tier == QA_SNAP_TIER_GPUPACK) {
            pvr_snapshot_render = render;
            return;
        }
        poll_pads();
        if (!machine() || !inputs(1)) port_exit("qa-snapshot: machine capture failed", 2);
    } else {
        if (vb != base + index + 1) port_exit("qa-snapshot: discontinuous vblank", 2);
        if (!fifo) {
            port_vram_sync();
            render(NULL, 0); /* display held across a vblank */
        }
        fifo = NULL;
        poll_pads();
        if (!sound()) port_exit("qa-snapshot: sound capture failed", 2);
        if (++index < span) return;
        pvr_snapshot_render = NULL;
        if (!inputs(span)) port_exit("qa-snapshot: input capture failed", 2);
    }
    int ok = qa_snapshot_finish(writer);
    writer = NULL;
    if (!ok) port_exit("qa-snapshot: failed to publish", 2);
    dc_snapshot_requested = 0;
    free(wave);
    free(patches);
    port_log("qa-snapshot: wrote %s at vblank %u\n", path, base);
}

int dc_snapshot_done(void)
{
    if (!dc_snapshot_requested) return 1;
    release_lists(&last);
    free(last_vram);
    qa_snapshot_abort(writer);
    port_log("qa-snapshot: incomplete capture at vblank %u\n", base);
    return 0;
}
