/* Fast packed single-step runner. Nearest existing: differential.py checks
   individual ctypes calls, including Musashi's known flat DIV timing.
   Build with m68k_sst.py in a private MSVC directory. The cache contains
   full input and expected M68k states plus one big-endian RAM longword.
   The rest of the mirrored image must remain byte-identical. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include "gen_cpu.h"

typedef int (*Step)(M68k *, u8 *);
typedef struct {
    M68k before, after;
    u32 opcode, address, initial, final;
} Vector;

_Static_assert(sizeof(Vector) == 176, "fixture ABI");
static u8 image[65536], expected[65536];

static void store(u8 *p, u32 data)
{
    for (int i = 0; i != 4; ++i) p[i] = (u8)(data >> (24 - 8*i));
}

static int check(Step step, const Vector *v, const char *label, unsigned i)
{
    M68k state = v->before;
    store(image + v->address, v->initial);
    int hit = step(&state, image);
    if (!hit || memcmp(&state, &v->after, sizeof state) || memcmp(image, expected, sizeof image)) {
        fprintf(stderr, "%s vector %u op %04x hit %d PC %x/%x SR %04x/%04x "
                "cycles %u/%u RAM %s\n", label, i, v->opcode, hit, state.pc,
                v->after.pc, state.sr, v->after.sr, state.cyc, v->after.cyc,
                memcmp(image, expected, sizeof image) ? "diff" : "ok");
        return 0;
    }
    return 1;
}

int main(int argc, char **argv)
{
    if (argc != 4) return 2;
    FILE *f = fopen(argv[1], "rb");
    HMODULE a = LoadLibraryA(argv[2]), b = LoadLibraryA(argv[3]);
    if (!f || !a || !b) return 3;
    union { FARPROC address; Step step; } fallback, off, on;
    fallback.address = GetProcAddress(a, "probe_fallback");
    off.address = GetProcAddress(a, "probe_memory");
    on.address = GetProcAddress(b, "probe_memory");
    if (!fallback.address || !off.address || !on.address) return 4;

    u32 header[3];
    if (fread(header, sizeof header, 1, f) != 1 || header[0] != 0x31545353 ||
        !header[1] || header[1] > 65536 || !header[2] || header[2] > 65536) return 5;
    unsigned count = header[1] * header[2];
    if (!count) return 5;
    static unsigned seen[65536];
    for (unsigned i = 0; i < count; ++i) {
        Vector v;
        if (fread(&v, sizeof v, 1, f) != 1 || v.opcode > 65535 ||
            v.before.pc > 32766 || (v.before.pc & 1) ||
            v.address < 32768 || v.address > 65532 || (v.address & 1) ||
            ++seen[v.opcode] > header[2]) return 6;
        unsigned pc = v.before.pc;
        image[pc] = expected[pc] = (u8)(v.opcode >> 8);
        image[pc+1] = expected[pc+1] = (u8)v.opcode;
        store(expected + v.address, v.final);
        if (!check(fallback.step, &v, "interpreter", i) ||
            !check(off.step, &v, "off", i) || !check(on.step, &v, "on", i)) return 1;
        memset(image + v.address, 0, 4);
        memset(expected + v.address, 0, 4);
        image[pc] = image[pc+1] = expected[pc] = expected[pc+1] = 0;
    }
    if (fgetc(f) != EOF || ferror(f)) return 7;
    fclose(f);
    printf("PASS %u opcodes x %u = %u vectors, interpreter/off/on, full SR and cycles\n",
           header[1], header[2], count);
    return 0;
}
