/* YmirHelpers' compact machine chunks. Nearest existing: sat_state.c
 * saves native call frames. A paused SH-2 instead resumes at the pending
 * guest call target with its arguments already in registers. */
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include "sat_qa_snapshot.h"
#include "sat_game.h"
#include "sat_slave_state.h"
#include "sat_sys.h"
#include "sat_vdp.h"
#include "sat_gpu.h"
#include "sat_scsp.h"
#include "sat_m68k.h"
#include "sat_cd.h"
#include "qa_snapshot.h"

const char *sat_snapshot_path;
static u32 base;
static int armed;

int sat_snapshot_option(const char *key, const char *value)
{
    if (strcmp(key, "--qa-emit-snapshot")) return 0;
    if (sat_snapshot_path || !value || *value < '0' || *value > '9') return -1;
    char *end;
    errno = 0;
    base = strtoul(value, &end, 10);
    if (errno || *end != ':' || !end[1]) return -1;
    sat_snapshot_path = end + 1;
    return 2;
}

#pragma pack(push, 1)
typedef struct {
    u8 slave;
    u32 clock, entry, mirror;
    QaScu scu;
    QaSmpc smpc;
} Machine;
typedef struct {
    u8 regs[4096];
    u32 d[8], a[8], other_sp, pc;
    u16 sr, prefetch[2];
    u8 level, enabled;
} Sound;
#pragma pack(pop)
typedef char CompactMmioSize[sizeof(Machine) + sizeof(QaSmpcTail) + sizeof(QaCd) == 480423 ? 1 : -1];
typedef char CompactAudioSize[sizeof(Sound) == 4176 ? 1 : -1];

static int video(QaSnapshot *w)
{
    FILE *f = qa_snapshot_begin(w, "VRAM", 0);
    u32 vdp[2];
    u8 regs[20] = {0};
    if (!f) return 0;
    sat_v1g_state(0);
    sat_snapshot_prefix(sat_vdp_state, vdp, sizeof vdp);
    memcpy(regs, sat_v1_reg, 12); /* omit ENDR and the reserved word */
    regs[13] = vdp[1] ? 3 : 1;
    return fwrite(sat_v1_vram, sizeof sat_v1_vram, 1, f) &&
           fwrite(sat_v1_fb, sizeof sat_v1_fb, 1, f) &&
           fwrite(sat_v2_vram, sizeof sat_v2_vram, 1, f) &&
           fwrite(sat_v2_cram, sizeof sat_v2_cram, 1, f) &&
           fwrite(regs, sizeof regs, 1, f) && fwrite(sat_v2_reg, 0x120, 1, f) &&
           fputc(sat_v1_display_fb() == sat_v1_fb[1], f) != EOF;
}

static int sound(QaSnapshot *w)
{
    Sound s = {0};
    int running;
    sat_snapshot_prefix(sat_scsp_state, &running, sizeof running);
    memcpy(s.regs, sat_scsp_regs, sizeof s.regs);
#ifdef SAT_SOUND_CPU
    for (u32 i = 0x400; i < 0x430; i += 2) {
        u32 v = sat_snd_rd(0x100000u + i, 2);
        s.regs[i] = (u8)(v >> 8), s.regs[i+1] = (u8)v;
    }
    memcpy(s.d, m68k.d, sizeof s.d);
    memcpy(s.a, m68k.a, sizeof s.a);
    s.other_sp = m68k.other_sp, s.sr = m68k.sr, s.level = m68k.ipl;
    s.enabled = !!running;
    /* FullPrefetch queues the next instruction at [1] and advances PC twice. */
    s.pc = m68k.pc + 4;
    s.prefetch[1] = (u16)sat_snd_rd(m68k.pc & 0xffffff, 2);
    s.prefetch[0] = (u16)sat_snd_rd((m68k.pc + 2) & 0xffffff, 2);
#else
    memset(s.regs + 0x800, 0, 0x400); /* no DSP program in the HLE path */
#endif
    return qa_snapshot_add(w, "ARAM", 0, sat_sound_ram_bytes, sizeof sat_sound_ram_bytes) &&
           qa_snapshot_add(w, "AUD0", 0, &s, sizeof s);
}

static int save(u32 target, const TcArgs *args, u32 site, u32 sp)
{
    Machine m = {0};
    QaSmpcTail tail = {0};
    u8 report[64];
    QaSnapHeader h = {0};
    u32 cpu[2][23] = {0};
    SatSlaveWait wait;
    char meta[512];
    sat_scsp_sync();
    for (int i = 0; i < 2; ++i) {
        SatCpu *c = &g_cpu[i];
        memcpy(cpu[i], c->r, sizeof c->r);
        cpu[i][15] = c->sp;
        cpu[i][20] = c->sr, cpu[i][21] = c->gbr, cpu[i][22] = 0x06000000u + 0x400u * (u32)i;
    }
    sat_snapshot_prefix(sat_interp_state, &cpu[0][22], 4);
    if (args) {
        memcpy(cpu[0], args->rlo, 16);
        memcpy(cpu[0]+4, args->r, 16);
    }
    cpu[0][15] = sp ? sp : (g_cpu[0].sp ? g_cpu[0].sp : 0x060ffc00u) - 32u;
    cpu[0][16] = target, cpu[0][17] = site;
    m.slave = !!g_cpu[1].alive;
    m.clock = sat_v2_reg[1] & 1;
    cpu[1][16] = m.entry = sat_peek32(0x06000250u);
    m.mirror = sat_peek32(0x0600026cu);
    if (sat_slave_capture(&wait)) {
        if (sat_slave_worker_wait()) {
            cpu[1][1] = wait.x.R[1], cpu[1][15] = wait.x.R[15];
            cpu[1][17] = g_cpu[1].site[2];
        } else {
            memcpy(cpu[1], wait.x.R, sizeof wait.x.R);
            cpu[1][17] = wait.x.pr, cpu[1][18] = wait.x.macl, cpu[1][19] = wait.x.mach;
        }
        cpu[1][16] = wait.pc;
    }
    sat_snapshot_scu(&m.scu);
    sat_snapshot_smpc(&m.smpc, report, &tail);
    if (m.smpc.length > sizeof report || tail.offset > m.smpc.length) return 0;
    h.console_id = QA_CON_SAT, h.tier = QA_SNAP_TIER_MACHINE;
    h.base_vblank = base, h.rtc_unix_sec = tail.rtc;
    h.flags = QA_SNAP_BIG_ENDIAN_RAM, h.chunk_count = 9;
    int n = snprintf(meta, sizeof meta, "{\"schema\":\"phangrade.qa_snapshot.v1\",\"console\":\"saturn_sh2\","
        "\"tier\":1,\"base_vblank\":%u,\"rtc_seed\":%llu,\"ram_byte_order\":\"big\","
        "\"ignore_ram_ranges\":[[\"0x06000200\",\"0x060003ff\"]],\"safe_point\":\"%s\"}",
        base, tail.rtc, args ? "tc_call" : "entry");
    QaCd *cd = calloc(1, sizeof *cd);
    if (!cd) return 0;
    sat_snapshot_cd(cd);
    QaSnapshot *w = qa_snapshot_open(sat_snapshot_path, h);
    int ok = w && qa_snapshot_add(w, "META", 0, meta, (u32)n) &&
        qa_snapshot_add(w, "CPU0", 0, cpu[0], sizeof cpu[0]) &&
        qa_snapshot_add(w, "CPU1", 0, cpu[1], sizeof cpu[1]) &&
        qa_snapshot_add(w, "RAM0", 0, sat_ram_l(), SAT_WRAM_SIZE) &&
        qa_snapshot_add(w, "RAM1", 1, sat_ram_h(), SAT_WRAM_SIZE) && video(w) && sound(w);
    FILE *io = ok ? qa_snapshot_begin(w, "MMIO", 0) : NULL;
    ok = io && fwrite(&m, sizeof m, 1, io) &&
         fwrite(report, 1, (size_t)m.smpc.length, io) == m.smpc.length &&
         fwrite(&tail, sizeof tail, 1, io) && fwrite(cd, sizeof *cd, 1, io);
    free(cd);
    if (ok) return qa_snapshot_finish(w);
    qa_snapshot_abort(w);
    return 0;
}

void sat_snapshot_call(u32 target, const TcArgs *a, u32 site, u32 sp)
{
    if (!armed || sat_vblank_count() != base) return;
    if (a && (sat_call_unsafe(1, site, sp) || !sat_fallback_ok(target) || xfer_active())) return;
    armed = 0;
    if (!save(target, a, site, sp)) port_exit("Saturn snapshot failed", 2);
    port_log("qa: wrote Saturn snapshot at %u to %s\n", base, sat_snapshot_path);
    sat_snapshot_path = NULL;
}

void sat_snapshot_poll(u32 vb)
{
    if (vb > base) port_exit("no safe Saturn call at requested vblank", 2);
    if (vb != base) return;
    armed = 1;
    if (!vb) sat_snapshot_call(SAT_ENTRY_FN, NULL, 0, SAT_ENTRY_SP);
    else sat_snapshot_request();
}
