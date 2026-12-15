/* RAMF v1: little endian u32 version, then (vblank,count) followed by
 * count records of (guest address, 32 guest-order XOR bytes). Initial RAM is zero. */
#include <windows.h>
#include <stdlib.h>
#include <string.h>
#include "console.h"
#include "qa_trace.h"
#include "scene_radar.h"
static FILE *radar;

static FILE *stream;
static u32 first, last, step = 1, next;
typedef struct { const char *id; u32 start, size; u8 *prev; } Bank;
static Bank banks[] = {
    {"dreamcast", 0x8c000000, 16 << 20}, {"saturn", 0x00200000, 1 << 20},
    {"saturn", 0x06000000, 1 << 20}, {"gamecube", 0x80000000, 24 << 20},
    {"n64", 0x80000000, 8 << 20}, {"xbox", 0, 64 << 20},
    {"xbox360", 0x80000000, 512 << 20}
};

static void frame(u32 vb)
{
    u32 count = 0;
    __int64 at = _ftelli64(stream);
    fwrite(&vb, 4, 1, stream);
    fwrite(&count, 4, 1, stream);
    for (size_t i = 0; i < sizeof banks / sizeof *banks; ++i) {
        Bank *b = banks + i;
        if (strcmp(b->id, port_console.id)) continue;
        if (!b->prev && !(b->prev = calloc(b->size, 1))) exit(2);
        for (u32 k = 0; k < b->size; k += 4096) {
            const u8 *p = console_guest_ptr(b->start + k, 4096);
            u8 *prev = b->prev + k;
            if (!p || !memcmp(p, prev, 4096)) continue;
            for (u32 j = 0; j < 4096; j += 32) {
                if (!memcmp(p + j, prev + j, 32)) continue;
                u32 addr = b->start + k + j;
                u8 delta[32];
                for (u32 n = j; n < j + 32; ++n) {
                    u8 byte = p[n];
                    delta[n-j] = prev[n] ^ byte;
                    prev[n] = byte;
                }
                fwrite(&addr, 4, 1, stream);
                fwrite(delta, 1, 32, stream);
                count++;
            }
        }
    }
    __int64 end = _ftelli64(stream);
    if (_fseeki64(stream, at + 4, SEEK_SET) || fwrite(&count, 4, 1, stream) != 1 ||
        _fseeki64(stream, end, SEEK_SET) || fflush(stream) || ferror(stream)) exit(2);
}

#define ARM 0xe04d4150u
__declspec(thread) u32 qa_guest_pc;
int qa_watching;
static u32 from, to, addr[4], prior[4], width[4], number, tick;
static const u8 *ptr[4];
static DWORD thread_id;
static PVOID handler;
static uintptr_t image;
static int big;
static u32 read_word(u32 i)
{
    u32 v = 0;
    for (u32 j = 0; j < width[i]; ++j)
        v = v * 256 + ptr[i][big ? j : width[i]-1-j];
    return v;
}

static LONG CALLBACK watch(EXCEPTION_POINTERS *e)
{
    if (GetCurrentThreadId() != thread_id) return EXCEPTION_CONTINUE_SEARCH;
    CONTEXT *c = e->ContextRecord;
    DWORD code = e->ExceptionRecord->ExceptionCode;
    if (code == ARM) {
        u32 flags = 0;
        for (u32 i = 0; qa_watching && i < number; i++) {
            u32 len = width[i] == 4 ? 3 : width[i] == 2 ? 1 : 0;
            flags |= (1u << (2*i)) | ((1u | len << 2) << (16+4*i));
        }
        c->Dr0 = (uintptr_t)ptr[0]; c->Dr1 = (uintptr_t)ptr[1];
        c->Dr2 = (uintptr_t)ptr[2]; c->Dr3 = (uintptr_t)ptr[3];
        c->Dr7 = flags;
    } else if (code == EXCEPTION_SINGLE_STEP && qa_watching && (c->Dr6 & ((1u << number)-1))) {
#ifdef _M_X64
        uintptr_t pc = c->Rip, sp = c->Rsp;
#else
        uintptr_t pc = c->Eip, sp = c->Esp;
#endif
        for (u32 i = 0; i < number; ++i) {
            if (!(c->Dr6 & ((uintptr_t)1 << i))) continue;
            u32 value = read_word(i);
            port_log("QAWRITE %u %08x %08x %08x %llx %08x %llx\n", tick, addr[i],
                     prior[i], value, (u64)(pc-image), qa_guest_pc, (u64)sp);
            prior[i] = value;
        }
    } else return EXCEPTION_CONTINUE_SEARCH;
    c->Dr6 = 0;
    c->ContextFlags |= CONTEXT_DEBUG_REGISTERS;
    return EXCEPTION_CONTINUE_EXECUTION;
}

typedef struct { u32 vb; HostPad pad; } PadSample;
static PadSample *route;
static u32 samples, current;

void qa_trace_pad(HostPad *pad, u32 vb)
{
    if (!samples || route[0].vb > vb) return;
    while (current && route[current].vb > vb) current--;
    while (current+1 < samples && route[current+1].vb <= vb) current++;
    *pad = route[current].pad;
}

int qa_trace_option(const char *arg, const char *value)
{
    if (!strcmp(arg, "--qa-radar")) {
        if (radar || !(radar = port_fopen(value, "wb"))) exit(2);
        return 2;
    }
    if (!strcmp(arg, "--qa-pad-route")) {
        FILE *f = port_fopen(value, "rb");
        if (!f || route || fread(&samples, 4, 1, f) != 1 || !samples || samples > 1000000) exit(2);
        route = calloc(samples, sizeof *route);
        if (!route || fread(route, sizeof *route, samples, f) != samples) exit(2);
        fclose(f);
        return 2;
    }
    int ram = !strcmp(arg, "--qa-ram-stream");
    if (!ram && strcmp(arg, "--qa-watch-writes")) return 0;
    const char *at = strrchr(value, '@');
    if (!at || at == value) exit(2);
    if (ram) {
        char file[1024];
        if (stream || at-value >= (ptrdiff_t)sizeof file ||
            sscanf_s(at+1, "%u:%u:%u", &first, &last, &step) < 2 || !step || last < first) exit(2);
        memcpy(file, value, at-value);
        file[at-value] = 0;
        stream = port_fopen(file, "wb");
        if (!stream) exit(2);
        fwrite("RAMF\1\0\0\0", 1, 8, stream);
        next = first;
    } else {
        if (number || sscanf_s(at+1, "%u:%u", &from, &to) != 2 || to < from) exit(2);
        while (value < at) {
            char *end;
            if (number == 4) exit(2);
            u32 a = strtoul(value, &end, 16);
            if (end == value || (end != at && *end != ',')) exit(2);
            width[number] = a & 1 ? 1 : a & 2 ? 2 : 4;
            addr[number++] = a;
            value = end + 1;
        }
    }
    return 2;
}

void qa_trace_poll(u32 vb)
{
    if (radar && vb >= first && vb <= last) {
        static char json[65536];
        scene_radar_end_frame();
        if (scene_radar_format_json(json, sizeof json)) fprintf(radar, "%u %s\n", vb, json);
        fflush(radar);
        scene_radar_begin_frame();
    }
    if (stream && vb >= next && vb <= last) {
        frame(vb);
        next = vb + step;
    }
    if (stream && vb >= last) { fclose(stream); stream = NULL; }
    if (!number || vb < from) return;
    tick = vb;
    if (!qa_watching && vb <= to) {
        if (IsDebuggerPresent()) exit(2);
        big = strcmp(port_console.id, "dreamcast") && strcmp(port_console.id, "xbox");
        for (u32 i = 0; i < number; ++i) {
            ptr[i] = console_guest_ptr(addr[i], 1);
            if (!ptr[i] || console_guest_ptr(addr[i]+width[i]-1, 1) != ptr[i]+width[i]-1) exit(2);
            /* SH4 stores through both the cached view and its physical alias.
             * console_guest_ptr validates and folds both to the cached view. */
            if (!strcmp(port_console.id, "dreamcast") && addr[i] >= 0x0c000000u && addr[i] < 0x0d000000u)
                ptr[i] = (const u8 *)(uintptr_t)addr[i];
            prior[i] = read_word(i);
        }
        thread_id = GetCurrentThreadId();
        image = (uintptr_t)GetModuleHandleW(NULL);
        handler = AddVectoredExceptionHandler(1, watch);
        if (!handler) exit(2);
        qa_watching = 1;
        RaiseException(ARM, 0, 0, NULL);
    } else if (qa_watching && vb > to) {
        qa_watching = 0;
        RaiseException(ARM, 0, 0, NULL);
        RemoveVectoredExceptionHandler(handler);
        number = 0;
    }
}
