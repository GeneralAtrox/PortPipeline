/* Native phangrade.emu_export.v1, little-endian hosts. One guest thread owns
 * each capture. Never advertise a partial run as complete, even on ExitProcess.
 * Nearest existing: frame_capture.c has no guest clock, RAM or PCM timeline. */
#include <errno.h>
#include <stdlib.h>
#include "qa_export.h"
#include "frame_capture.h"
#include "region_guard.h"
#include "scene_host.h"

int qa_export_on, qa_audio_on;
static struct {
    const char *dir;
    u32 base, warmup;
    u64 rtc;
    u32 limit, every, pass, frame, draw, errors, pages, rate, console;
    int audio, draws, deltas, requested;
    const u8 *ram;
    char id[260], sha[65];
    u64 *hash, frames, offset;
    QaRamDelta *delta;
    FILE *log, *bin, *wav, *events;
    u8 *pcm;
    size_t used, capacity;
} q;

int qa_export_option(const char *key, const char *value)
{
    u32 *field = NULL;
    if (strncmp(key, "--qa-", 5)) return 0;
    if (!strcmp(key, "--qa-export")) {
        if (!value || !*value || value[0] == '-' || strlen(value) > 200) return -1;
        q.dir = value;
        qa_export_on = 1;
        return 2;
    }
    if (!strcmp(key, "--qa-ram-deltas")) q.deltas = 1;
    else if (!strcmp(key, "--qa-audio")) q.audio = 1;
    else if (!strcmp(key, "--qa-draws")) q.draws = 1;
    else if (!strcmp(key, "--qa-start-vblank")) field = &q.base;
    else if (!strcmp(key, "--qa-png-every")) field = &q.every;
    else if (!strcmp(key, "--qa-pass-dump-frame")) field = &q.pass;
    else if (!strcmp(key, "--qa-vblanks") || !strcmp(key, "--qa-max-frames")) field = &q.limit;
    else return 0;
    q.requested = 1;
    if (!field) return 1;
    if (!value || !*value || value[strspn(value, "0123456789")]) return -1;
    errno = 0;
    *field = strtoul(value, NULL, 10);
    return errno || (!*field && field != &q.every && field != &q.base) ? -1 : 2;
}

static FILE *output(const char *name)
{
    char path[260];
    snprintf(path, sizeof path, "%s\\%s", q.dir, name);
    return port_fopen(path, "wb");
}

static int close_file(FILE *file)
{
    if (!file) return 1;
    int ok = !ferror(file);
    return !fclose(file) && ok;
}

static int meta(int complete)
{
    FILE *f = output("meta.json");
    int gc = q.console == QA_GC, dc = q.console == QA_DC;
    if (!f) return 0;
    /* Compare guest clocks. The port's AI scheduler and WAV use nominal
     * 32/48 kHz. Flipper divides 108 MHz by 3372/2248 (Dolphin AudioInterface). */
    u32 rate = gc && q.frames ? 108000000u / (q.rate == 32000 ? 3372u : 2248u) : q.rate;
    fprintf(f, "{\"schema\":\"" QA_EXPORT_SCHEMA "\",\"helper_name\":\"PortPipeline\","
            "\"console\":\"%s\",\"complete\":%s,\"dropped_events\":%u,\"media\":{\"game_id\":\"%s\"",
            gc ? "gamecube_ppc" : dc ? "dreamcast_sh4" : "xbox_x86", complete ? "true" : "false", q.errors, q.id);
    if (dc) fprintf(f, ",\"disc_header_sha256\":\"%s\"", q.sha);
    fprintf(f, "},\"determinism\":{\"rtc_seed\":%llu},\"clocks\":{", q.rtc);
    if (gc || dc)
        fprintf(f, "\"cpu_hz\":%u,\"vblank_hz\":59.94005994,\"nominal_samples_per_vblank\":%.3f,",
                gc ? 486000000u : 200000000u, rate * 1001.0 / 60000.0);
    else fputs("\"vblank_hz\":60,", f);
    fprintf(f, "\"audio_sample_rate_hz\":%u},\"memory_regions\":[{\"region_id\":0,\"name\":\"%s\","
            "\"guest_phys_base\":\"%s\",\"guest_virt_base\":\"%s\",\"size_bytes\":%u,"
            "\"page_size_bytes\":4096,\"page_count\":%u,\"ram_byte_order\":\"%s\"}],"
            "\"exports_enabled\":[\"meta\",\"ram4k\"%s%s%s%s],\"vblanks_simulated\":%u,"
            "\"vblanks_digested\":[1,%u],\"audio_total_frames\":%llu,\"wav_rate_hz\":%u,\"vblanks_captured\":[",
            rate, gc ? "mem1" : dc ? "main_ram" : "uma", dc ? "0x0c000000" : "0x00000000",
            dc ? "0x8c000000" : "0x80000000", q.pages * QA_PAGE_BYTES, q.pages, gc ? "big" : "little",
            q.every ? ",\"frames\"" : "", q.draws ? ",\"draws\"" : "", q.audio ? ",\"audio\"" : "",
            q.pass ? ",\"passes\"" : "", q.frame, q.frame, q.frames, q.rate);
    for (u64 i = q.every; i && i <= q.frame; i += q.every)
        fprintf(f, "%s%llu", i == q.every ? "" : ",", i);
    fprintf(f, "],\"snapshot_base_vblank\":%u}\n", q.base);
    return close_file(f);
}

static void draw(const char *members)
{
    if (!members) { q.errors++; return; }
    if (q.events && fprintf(q.events, "{\"vblank\":%u,\"n\":%u,%s}\n", q.frame + 1, q.draw, members) < 0)
        q.errors++;
    if (q.pass == q.frame + 1 && !qa_gpu_draw()) q.errors++;
    q.draw++;
}

static void arm_draws(void)
{
    int passes = q.pass == q.frame + 1;
    fcap_draw_sink = q.draws || passes ? draw : NULL;
    fcap_list_sink = passes && q.console == QA_DC ? qa_gpu_list : NULL;
}

int qa_export_begin(unsigned console, const char *id, const u8 *ram, u32 bytes, const u8 *ip)
{
    char path[260];
    if (!qa_export_on) return !q.requested;
    if (!ram || !bytes || bytes % QA_PAGE_BYTES || (q.limit && q.pass > q.limit)) return 0;
    q.console = console;
    q.rtc = 946684800;
    q.ram = ram;
    q.pages = bytes / QA_PAGE_BYTES;
    q.rate = console == QA_GC ? 32000 : console == QA_DC ? 44100 : 48000;
    if (console == QA_XBOX && id) { /* XemuHelpers uses the DVD basename. */
        for (const char *p = id; *p; ++p) if (*p == '/' || *p == '\\') id = p + 1;
    }
    if (ip) {
        if (!port_sha256_hex(ip, 256, q.sha)) return 0;
        memcpy(q.id, ip + 64, 10);
        for (int i = 9; i >= 0 && q.id[i] == ' '; --i) q.id[i] = 0;
    } else if (id && strlen(id) < sizeof q.id) strcpy_s(q.id, sizeof q.id, id);
    if (!q.id[0]) return 0;
    for (const unsigned char *p = (const unsigned char *)q.id; *p; p++)
        if (*p < 32 || *p > 126 || *p == '"' || *p == '\\') return 0;
    /* A stale PNG or optional stream in a reused bundle would skew the inventory. */
    const char *names[] = {"meta.json", "frames", "passes", "audio.wav", "draws.jsonl", "ram4k_pages.bin", "vblank_digests.jsonl"};
    for (unsigned i = 0; i < sizeof names / sizeof names[0]; i++) {
        snprintf(path, sizeof path, "%s\\%s", q.dir, names[i]);
        if (port_file_attributes(path) != (unsigned long)-1) {
            port_log("qa-export: use a fresh directory, found %s\n", path);
            return 0;
        }
    }
    if (!scene_make_dir(q.dir) || !meta(0)) return 0;
    snprintf(path, sizeof path, "%s\\frames", q.dir);
    if (q.every && !scene_make_dir(path)) return 0;
    q.hash = calloc(q.pages, sizeof *q.hash);
    if (q.deltas) q.delta = calloc(q.pages, sizeof *q.delta);
    q.log = output("vblank_digests.jsonl");
    q.bin = output("ram4k_pages.bin");
    if (!q.hash || (q.deltas && !q.delta) || !q.log || !q.bin || !qa_ram_begin(q.bin, 1)) return 0;
    q.offset = sizeof(QaRamHeader);
    if (q.audio) q.wav = output("audio.wav");
    if (q.audio && (!q.wav || !qa_wav_header(q.wav, q.rate, 0))) return 0;
    if (q.draws) q.events = output("draws.jsonl");
    if (q.draws && !q.events) return 0;
    if (q.pass && !qa_gpu_begin(q.dir, q.pass)) return 0;
    qa_clock_epoch();
    q.warmup = q.base;
    qa_audio_on = q.audio && !q.warmup;
    if (!q.warmup) arm_draws();
    return 1;
}

void qa_export_pcm(const s16 *stereo, u32 frames, u32 rate)
{
    size_t bytes = (size_t)frames * 4;
    if (!frames) return;
    if (!q.frames) q.rate = rate;
    if (rate != q.rate || frames > (UINT32_MAX - 36) / 4 - q.frames) { q.errors++; return; }
    if (q.used + bytes > q.capacity) {
        u8 *p = realloc(q.pcm, q.used + bytes);
        if (!p) { q.errors++; return; }
        q.pcm = p;
        q.capacity = q.used + bytes;
    }
    memcpy(q.pcm + q.used, stereo, bytes);
    q.used += bytes;
    q.frames += frames;
}

static void pages(void)
{
    u32 dirty = 0;
    u64 fold = 0;
    for (u32 i = 0; i < q.pages; i++) {
        u64 h = qa_fnv1a64(q.ram + i * QA_PAGE_BYTES, QA_PAGE_BYTES);
        fold ^= qa_page_fold(h, i);
        if (q.frame == 1 || q.hash[i] != h) {
            q.hash[i] = h;
            if (q.delta) q.delta[dirty] = (QaRamDelta){i, h};
            dirty++;
        }
    }
    int sparse = q.deltas && q.frame > 1;
    QaRamPacket packet = {q.frame, 0, (u16)sparse, sparse ? dirty : q.pages, 0};
    u32 bytes = (u32)sizeof packet + packet.entry_count * (sparse ? 12u : 8u);
    if (!qa_ram_write(q.bin, packet, sparse ? (void *)q.delta : (void *)q.hash)) q.errors++;
    fprintf(q.log, "{\"vblank\":%u,\"ram4k\":{\"region_id\":0,\"dirty_pages\":%u,"
            "\"xor_fold_digest\":\"0x%016llx\",\"bin_offset\":%llu,\"bin_bytes\":%u}",
            q.frame, dirty, fold, q.offset, bytes);
    q.offset += bytes;
}

void qa_export_vblank(void)
{
    if (q.warmup) {
        if (!--q.warmup) {
            if (q.console == QA_DC) q.rtc += *host_virt_ptr() / VIRT_HZ;
            qa_audio_on = q.audio;
            arm_draws();
        }
        return;
    }
    q.frame++;
    pages();
    if (q.wav) {
        if (q.used && fwrite(q.pcm, 1, q.used, q.wav) != q.used) q.errors++;
        fprintf(q.log, ",\"audio\":{\"samples_this_vblank\":%zu,\"samples_total\":%llu,"
                "\"pcm_vblank_digest\":\"0x%016llx\",\"rate_hz\":%u}",
                q.used / 4, q.frames, qa_fnv1a64(q.pcm, q.used), q.rate);
        q.used = 0;
    }
    fputs("}\n", q.log);
    int png = q.every && !(q.frame % q.every);
    if ((png || q.frame == q.pass) && !qa_gpu_finish(q.dir, q.frame, png, q.frame == q.pass)) q.errors++;
    q.draw = 0;
    arm_draws();
    if (ferror(q.log)) q.errors++;
    if (q.errors || q.frame == q.limit) {
        int code = qa_export_end(q.errors ? 2 : 0);
        port_exit("qa-export", code);
    }
}

int qa_export_end(int code)
{
    qa_export_on = qa_audio_on = 0;
    fcap_draw_sink = NULL;
    fcap_list_sink = NULL;
    if (q.wav && !qa_wav_header(q.wav, q.rate, q.frames)) q.errors++;
    if (!close_file(q.wav)) q.errors++;
    if (!close_file(q.events)) q.errors++;
    if (!close_file(q.bin)) q.errors++;
    if (!close_file(q.log)) q.errors++;
    free(q.pcm);
    free(q.hash);
    free(q.delta);
    if (!q.frame || q.frame < q.limit || q.frame < q.pass || q.used || (q.audio && !q.frames)) q.errors++;
    if (!meta(!code && !q.errors)) q.errors++;
    port_log("qa-export: %u vblanks, %u dropped\n", q.frame, q.errors);
    return q.errors ? 2 : code;
}
