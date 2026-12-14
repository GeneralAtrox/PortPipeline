/* Fallback interpreter vectors for gba_runtime_check.c: representative ARM and Thumb instructions (ALU, shifts,
   loads and stores, LDM/STM, PUSH/POP, branches, BX, BL, SWI, conditions) run on the Gba bus with the values the
   ARM7TDMI gives. The interpreter's sources are included here because the check links only the hardware files. */
#include "gba_interp.c"
#include "gba_interp_arm.c"
#include "gba_interp_thumb.c"

static gba_cpu_t icpu;
static uint32_t last_swi, interp_count;

uint32_t gba_r8(gba_cpu_t *cpu, uint32_t a) { (void)cpu; return gba_read8(&g, a); }
uint32_t gba_r16(gba_cpu_t *cpu, uint32_t a) { (void)cpu; return gba_read16(&g, a); }
uint32_t gba_r32(gba_cpu_t *cpu, uint32_t a) { (void)cpu; return gba_read32(&g, a); }
void gba_w8(gba_cpu_t *cpu, uint32_t a, uint32_t v) { (void)cpu; gba_write8(&g, a, (uint8_t)v); }
void gba_w16(gba_cpu_t *cpu, uint32_t a, uint32_t v) { (void)cpu; gba_write16(&g, a, (uint16_t)v); }
void gba_w32(gba_cpu_t *cpu, uint32_t a, uint32_t v) { (void)cpu; gba_write32(&g, a, v); }
void gba_swi(gba_cpu_t *cpu, uint32_t n) { last_swi = n; cpu->r[0] = n * 3u; }

/* Runs one instruction at icpu.pc in the current state; asserts it ran. */
static void arm(uint32_t w)
{
    gba_insn_t i;
    gba_decode_arm(&i, w, icpu.pc);
    assert(!icpu.t && gba_interp_exec(&icpu, &i));
    ++interp_count;
}

static void thumb(uint32_t h, uint32_t next)
{
    gba_insn_t i;
    gba_decode_thumb(&i, h, icpu.pc, 1, next);
    assert(icpu.t && gba_interp_exec(&icpu, &i));
    ++interp_count;
}

#define FLAGS(N, Z, C, V) (icpu.n == (N) && icpu.z == (Z) && icpu.c == (C) && icpu.v == (V))

static void interp_arm(void)
{
    gba_insn_t undef;
    memset(&icpu, 0, sizeof icpu);
    icpu.pc = 0x02000000;
    icpu.r[13] = 0x03000100;
    icpu.r[14] = 0x08001235;
    arm(0xE3A00005);                     /* mov r0, #5 */
    arm(0xE0901100);                     /* adds r1, r0, r0, lsl #2 */
    assert(icpu.r[1] == 25 && FLAGS(0u, 0u, 0u, 0u));
    arm(0xE2502006);                     /* subs r2, r0, #6 */
    assert(icpu.r[2] == 0xFFFFFFFFu && FLAGS(1u, 0u, 0u, 0u));
    arm(0x43A03001);                     /* movmi r3, #1 */
    arm(0x53A04001);                     /* movpl r4, #1 */
    assert(icpu.r[3] == 1 && icpu.r[4] == 0 && icpu.pc == 0x02000014);
    icpu.r[5] = 0x03000000;
    arm(0xE5A51004);                     /* str r1, [r5, #4]! */
    assert(gba_read32(&g, 0x03000004) == 25 && icpu.r[5] == 0x03000004);
    arm(0xE4156004);                     /* ldr r6, [r5], #-4 */
    assert(icpu.r[6] == 25 && icpu.r[5] == 0x03000000);
    arm(0xE92D4003);                     /* stmdb sp!, {r0, r1, lr} */
    assert(icpu.r[13] == 0x030000F4 && gba_read32(&g, 0x030000FC) == 0x08001235);
    arm(0xE8BD0380);                     /* ldmia sp!, {r7, r8, r9} */
    assert(icpu.r[7] == 5 && icpu.r[8] == 25 && icpu.r[9] == 0x08001235 && icpu.r[13] == 0x03000100);
    arm(0xE00A0291);                     /* mul r10, r1, r2 */
    arm(0xE08CB291);                     /* umull r11, r12, r1, r2 */
    assert(icpu.r[10] == (uint32_t)-25 && icpu.r[11] == 0xFFFFFFE7u && icpu.r[12] == 0x18);
    arm(0xE1B00062);                     /* movs r0, r2, rrx (C was 0) */
    assert(icpu.r[0] == 0x7FFFFFFFu && icpu.c == 1 && !icpu.n);
    arm(0xEF0B0000);                     /* swi 0x0B0000 */
    assert(last_swi == 0x0B && icpu.r[0] == 0x21);
    icpu.pc = 0x02000100;
    arm(0xEB000002);                     /* bl +8 */
    assert(icpu.pc == 0x02000110 && icpu.r[14] == 0x02000104);
    arm(0x0A000000);                     /* beq (Z clear): falls through */
    assert(icpu.pc == 0x02000114);
    icpu.r[3] = 0x02000201;
    arm(0xE12FFF13);                     /* bx r3 */
    assert(icpu.pc == 0x02000200 && icpu.t == 1);
    icpu.t = 0;
    gba_decode_arm(&undef, 0xEE000000, 0x02000000); /* a coprocessor op stays undefined */
    assert(!gba_interp_exec(&icpu, &undef) && icpu.pc == 0x02000200);
}

static void interp_thumb(void)
{
    memset(&icpu, 0, sizeof icpu);
    icpu.t = 1;
    icpu.pc = 0x02000200;
    icpu.r[13] = 0x03000100;
    icpu.r[14] = 0x02000301;
    thumb(0x20C8, 0);                    /* movs r0, #200 */
    thumb(0x0400, 0);                    /* lsls r0, r0, #16 (Yu-Gi-Oh! GX 0x080253c6) */
    assert(icpu.r[0] == 0x00C80000 && FLAGS(0u, 0u, 0u, 0u));
    thumb(0x1CC1, 0);                    /* adds r1, r0, #3 */
    thumb(0x4288, 0);                    /* cmp r0, r1 */
    assert(icpu.r[1] == 0x00C80003 && FLAGS(1u, 0u, 0u, 0u));
    thumb(0x424A, 0);                    /* negs r2, r1 */
    assert(icpu.r[2] == (uint32_t)-0xC80003 && icpu.n == 1 && icpu.c == 0);
    thumb(0xB501, 0);                    /* push {r0, lr} */
    assert(icpu.r[13] == 0x030000F8 && gba_read32(&g, 0x030000FC) == 0x02000301);
    thumb(0xBD08, 0);                    /* pop {r3, pc} */
    assert(icpu.r[3] == 0x00C80000 && icpu.pc == 0x02000300 && icpu.t == 1 && icpu.r[13] == 0x03000100);
    gba_write32(&g, 0x02000308, 0xCAFEF00D);
    thumb(0x4C01, 0);                    /* ldr r4, [pc, #4] */
    assert(icpu.r[4] == 0xCAFEF00D);
    icpu.r[5] = 0x03000000;
    icpu.r[7] = 2;
    thumb(0x806A, 0);                    /* strh r2, [r5, #2] */
    thumb(0x5FEE, 0);                    /* ldrsh r6, [r5, r7] */
    assert(gba_read16(&g, 0x03000002) == 0xFFFD && icpu.r[6] == 0xFFFFFFFDu);
    thumb(0xD303, 0);                    /* bcc +6 (C clear): taken */
    assert(icpu.pc == 0x02000310);
    thumb(0xF000, 0xF802);               /* bl +4 */
    assert(icpu.pc == 0x02000318 && icpu.r[14] == 0x02000315);
    thumb(0xDF06, 0);                    /* swi 6 */
    assert(last_swi == 6 && icpu.r[0] == 18 && icpu.pc == 0x0200031A);
    icpu.r[3] = 0x02000400;
    thumb(0x4718, 0);                    /* bx r3 */
    assert(icpu.pc == 0x02000400 && icpu.t == 0);
}

/* The fetch path: Yu-Gi-Oh! GX's missed Thumb code, stepped from EWRAM. */
static void interp_fetch(void)
{
    gba_init(&g, NULL, 0, GBA_SAVE_NONE, NULL);
    interp_arm();
    interp_thumb();
    memset(&icpu, 0, sizeof icpu);
    gba_write16(&g, 0x02001000, 0x20C8);
    gba_write16(&g, 0x02001002, 0x0400);
    gba_write16(&g, 0x02001004, 0x4770); /* bx lr */
    icpu.t = 1;
    icpu.pc = 0x02001000;
    icpu.r[14] = 0x08016C29;
    while (icpu.pc != 0x08016C28 && interp_count < 100) {
        assert(gba_interp_step(&icpu, &g));
        ++interp_count;
    }
    assert(icpu.r[0] == 0x00C80000 && icpu.t == 1 && icpu.pc == 0x08016C28);
}
