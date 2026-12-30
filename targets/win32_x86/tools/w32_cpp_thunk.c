/* Win32 NonMatching fixture runner. Only linked test code runs. All guest
   pages are data, never executable. An execute fault at a declared mock
   dispatches to the compiled return trampoline. Write faults and single
   stepping record even same-value stores. No game process or code changes. */
#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <io.h>
#include <fcntl.h>

#ifndef _M_IX86
#error Build with the x86 tools
#endif

typedef unsigned int U;
typedef unsigned char B;
typedef struct { U target, purge; int delta; } Stub;
typedef struct { U target, ecx_, edx_, words[8]; B fp[10]; } Call;
typedef struct { U addr; B code[15]; } Store;
typedef struct { B *p; U size; } Region;
extern U w32_entry(void);

static Region region[4];
static Stub stubs[4096];
static Call calls[1024];
static Store stores[65536];
static U ns, nc, nw, step, entry, saved, fn, v[33], regs[8], lanes[32];
static volatile U active;
static U back, after_call, result, high_word, volatile_c;
static int delta;
static B value[10], initial[80];
static U count;
static unsigned short cw;
static __declspec(align(16)) B fx[512], host[512];
static U mx = 0x1f80;
static B *memory[4];
static U dirty[65536], ndirty;

static void remember(U a, U size)
{
    U page;
    for (page = a & ~4095u; page < a + size; page += 4096) {
        if (ndirty == 65536) ExitProcess(5);
        dirty[ndirty++] = page;
    }
}

/* Restore only touched image and big-object pages between vectors. */
static void reset(void)
{
    U i;
    while (ndirty) {
        U a = dirty[--ndirty];
        for (i = 0; i < 4; i += 3) {
            U off = a - (U)region[i].p;
            if (off < region[i].size)
                memcpy((void *)a, memory[i] + off, min(4096u, region[i].size - off));
        }
    }
    for (i = 1; i <= 2; i++) memcpy(region[i].p, memory[i], region[i].size);
}

static void require(int ok)
{
    if (!ok) { fprintf(stderr, "invalid runner input or state\n"); exit(2); }
}

static void read_bytes(void *dest, U size)
{
    require(fread(dest, 1, size, stdin) == size);
}

static U word(void)
{
    U x;
    read_bytes(&x, 4);
    return x;
}

static int inside(U a, U n)
{
    U i;
    for (i = 0; i < 4; i++)
        if (n <= region[i].size && a - (U)region[i].p <= region[i].size - n) return 1;
    return 0;
}

static void protect(U a, U len, DWORD flags)
{
    DWORD old;
    if (len && !VirtualProtect((void *)a, len, flags, &old)) ExitProcess(3);
}

static void seal(DWORD flags)
{
    U i;
    for (i = 0; i < 4; i++) {
        U skip = i == 2 ? 0x3000 : 0;
        protect((U)region[i].p + skip, region[i].size - skip, flags);
    }
}

/* The return address and local frame have no place in a call argument trace. */
__declspec(naked) static void scripted(void)
{
    __asm {
        cmp delta, 0
        je done
        jl consume
        fld tbyte ptr value
        jmp done
    consume:
        fstp tbyte ptr value
    done:
        push 202h
        popfd
        mov esp, after_call
        mov eax, result
        mov edx, high_word
        mov ecx, volatile_c
        jmp dword ptr back
    }
}

static LONG mock(CONTEXT *r)
{
    U i, k = nc % 8;
    Stub *s = NULL;
    Call *c;
    for (i = 0; i < ns; i++) if (stubs[i].target == r->Eip) s = &stubs[i];
    if (!s || nc >= 1024 || !inside(r->Esp, 36)) return EXCEPTION_CONTINUE_SEARCH;
    c = &calls[nc++];
    c->target = r->Eip;
    c->ecx_ = r->Ecx;
    c->edx_ = r->Edx;
    memcpy(c->words, (void *)(r->Esp + 4), 32);
    back = *(U *)r->Esp;
    after_call = r->Esp + 4 + s->purge;
    result = v[25 + k];
    high_word = v[25 + (k + 1) % 8] ^ 0x13579bdf;
    volatile_c = v[25 + (k + 2) % 8] ^ 0x2468ace0;
    delta = s->delta;
    if (delta > 0) {
        int x = (int)v[25 + (k + 3) % 8];
        static const int scale = 256;
        __asm fninit
        __asm {
            fild x
            fidiv scale
            fstp tbyte ptr value
        }
    } else if (delta < 0) {
        const B *state = r->ExtendedRegisters;
        if (!(state[4] & (1u << (state[3] >> 3 & 7)))) return EXCEPTION_CONTINUE_SEARCH;
        memcpy(c->fp, state + 32, 10);
    }
    r->Eip = (U)scripted;
    return EXCEPTION_CONTINUE_EXECUTION;
}

static LONG CALLBACK observe(EXCEPTION_POINTERS *p)
{
    EXCEPTION_RECORD *e = p->ExceptionRecord;
    CONTEXT *r = p->ContextRecord;
    U a;
    if (!active) return EXCEPTION_CONTINUE_SEARCH;
    if (e->ExceptionCode == EXCEPTION_SINGLE_STEP && step) {
        protect(step, 4096, PAGE_READONLY);
        step = 0;
        r->EFlags &= ~0x100u;
        return EXCEPTION_CONTINUE_EXECUTION;
    }
    if (e->ExceptionCode != EXCEPTION_ACCESS_VIOLATION) return EXCEPTION_CONTINUE_SEARCH;
    a = e->ExceptionInformation[1];
    if (e->ExceptionInformation[0] == 8 && a == r->Eip) return mock(r);
    if (e->ExceptionInformation[0] != 1 || !inside(a, 1) || step || nw >= 65536)
        return EXCEPTION_CONTINUE_SEARCH;
    stores[nw].addr = a;
    memcpy(stores[nw++].code, (void *)r->Eip, 15);
    remember(a, 1);
    step = a & ~4095u;
    protect(step, 4096, PAGE_READWRITE);
    r->EFlags |= 0x100;
    return EXCEPTION_CONTINUE_EXECUTION;
}

/* Entry ESP addresses the return slot. Use a separate landing label so a
   bad ret N cannot misalign the host stack. Save the real TEB chain too. */
__declspec(naked) static void invoke(void)
{
    __asm {
        pushfd
        pushad
        mov saved, esp
        fxsave host
        fninit
        fldcw cw
        ldmxcsr mx
        mov eax, count
        imul eax, 10
    load_fp:
        test eax, eax
        jz ready
        sub eax, 10
        fld tbyte ptr initial[eax]
        jmp load_fp
    ready:
        movups xmm0, lanes
        movups xmm1, lanes[16]
        movups xmm2, lanes[32]
        movups xmm3, lanes[48]
        movups xmm4, lanes[64]
        movups xmm5, lanes[80]
        movups xmm6, lanes[96]
        movups xmm7, lanes[112]
        push v[32]
        popfd
        mov ecx, v[8]
        mov edx, v[12]
        mov ebx, v[16]
        mov ebp, v[20]
        mov esi, v[24]
        mov edi, v[28]
        mov eax, v[4]
        mov esp, entry
        jmp dword ptr fn
    }
}

__declspec(naked) static void landing(void)
{
    __asm {
        mov regs, eax
        mov regs[8], edx
        mov regs[12], ebx
        mov regs[16], esp
        mov regs[20], ebp
        mov regs[24], esi
        mov regs[28], edi
        mov esp, saved
        fxsave fx
        fxrstor host
        popad
        popfd
        ret
    }
}

static void hex(const B *p, U n)
{
    while (n--) printf("%02x", *p++);
}

static void report(void)
{
    U i, j;
    printf("V %u", v[0]);
    for (i = 0; i < 8; i++) printf(" %08x", regs[i]);
    if (fx[4] & (1u << (fx[3] >> 3 & 7))) { printf(" "); hex(fx + 32, 10); }
    puts("");
    for (i = 0; i < nc; i++) {
        Call *c = &calls[i];
        printf("C %08x %08x %08x", c->target, c->ecx_, c->edx_);
        for (j = 0; j < 8; j++) printf(" %08x", c->words[j]);
        printf(" "); hex(c->fp, 10); puts("");
    }
    for (i = 0; i < nw; i++) {
        U a = stores[i].addr;
        printf("W %08x ", a);
        hex(stores[i].code, 15);
        printf(" ");
        for (j = 0; j < 16 && inside(a + j, 1); j++) hex((B *)(a + j), 1);
        puts("");
    }
    puts("END");
}

static void run(void)
{
    U n;
    NT_TIB *tib = (NT_TIB *)NtCurrentTeb();
    struct _EXCEPTION_REGISTRATION_RECORD *chain = tib->ExceptionList;
    nc = nw = 0;
    read_bytes(v, sizeof(v));
    v[8] = (v[8] & 0x8d5u) | 0x202;
    read_bytes(lanes, sizeof(lanes));
    cw = (unsigned short)word();
    count = word();
    require(count <= 8);
    read_bytes(initial, count * 10);
    reset();
    memcpy((void *)(entry + 4), v + 9, 64);
    n = word();
    while (n--) {
        U a = word(), len = word();
        require(inside(a, len) && (a >= entry + 4 || a + len <= entry));
        remember(a, len);
        read_bytes((void *)a, len);
    }
    *(U *)entry = (U)landing;
    seal(PAGE_READONLY);
    active = 1;
    invoke();
    tib->ExceptionList = chain;
    active = 0;
    seal(PAGE_READWRITE);
    report();
}

__declspec(dllexport) int run_job(int argc, char **argv, B *guest)
{
    U i, n;
    FILE *f;
    PVOID handler;
    SetErrorMode(SEM_NOGPFAULTERRORBOX | SEM_FAILCRITICALERRORS);
    require(argc == 3 && _setmode(_fileno(stdin), _O_BINARY) >= 0);
    for (i = 0; i < 4; i++) {
        Region *r = &region[i];
        r->p = (B *)word();
        r->size = word();
        if (i == 0) {
            require((U)guest <= (U)r->p && (U)r->p - (U)guest <= 65536);
            continue;
        }
        if (r->size && VirtualAlloc(r->p, r->size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE) != r->p) {
            fprintf(stderr, "guest region unavailable at %08x, error %lu\n", (U)r->p, GetLastError());
            return 4;
        }
    }
    entry = (U)region[2].p + 0x3000;
    fn = w32_entry();
    f = fopen(argv[1], "rb");
    for (i = 0; i < 4; i++) {
        U len = region[i].size;
        if (!len) continue;
        if (i == 1) { fclose(f); f = fopen(argv[2], "rb"); }
        memory[i] = (B *)calloc(len, 1);
        require(memory[i] && f && (i == 3 || fread(memory[i], 1, len, f) == len));
    }
    fclose(f);
    for (i = 0; i < region[3].size; i += 0x10000)
        memcpy(memory[3] + i, memory[1], 0x10000);
    for (i = 0; i < 4; i += 3) memcpy(region[i].p, memory[i], region[i].size);
    ns = word();
    require(ns <= 4096);
    read_bytes(stubs, ns * sizeof(Stub));
    handler = AddVectoredExceptionHandler(1, observe);
    require(handler != NULL);
    n = word();
    while (n--) run();
    RemoveVectoredExceptionHandler(handler);
    return 0;
}
