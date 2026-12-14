/* Some Xbox C++ finally blocks have a normal entry and an unwind entry.
 * Only the latter is in some translation tables (seen during Viva Pinata
 * Live sign-in). It restores nonvolatile registers and branches over the
 * normal prologue. Reuse it only if the two prologues are identical and
 * the extra instructions restore exactly the values we already have. */
static u32 xb_shared_funclet(u32 at, u32 first, const TcArgs *args)
{
    if (first == 0xfbc1fff8u && at >= 28 && xb_mem_in_image(at - 28, 44)) {
        /* Critical section: lis r11,hi / addi r30,r11,lo / b at+16. */
        if (rd32(at + 4) != 0x7d8802a6u || rd32(at + 8) != 0x9181fff0u ||
            rd32(at + 12) != 0x9421ffa0u || memcmp(tc_base + (at - 28), tc_base + at, 16)) return 0;
        u32 hi = rd32(at - 12), lo = rd32(at - 8);
        if ((hi >> 16) != 0x3d60 || (lo >> 16) != 0x3bcb || rd32(at - 4) != 0x48000014u) return 0;
        u64 address = (u64)(s32)(hi << 16) + (s16)lo;
        return args->nv[16] == address ? at - 28 : 0;
    }
    /* Stack-based restore: addi r31,r12,-frame, then an identical
     * save sequence at both entries and lwz rN,offset(r31) before b. */
    if (first != 0xfbe1fff8u || at < 96 || !xb_mem_in_image(at - 96, 144)) return 0;
    u32 parent = rd32(at + 4), branch = rd32(at - 4);
    if ((parent >> 16) != 0x3bec || (branch & 0xffff0003u) != 0x48000000u) return 0;
    u32 frame = args->r12[0] + (s16)parent;
    u32 length = (branch & 0xffffu) - 4;
    if (frame != args->sp[0] || length < 20 || length > 48 ||
        rd32(at + length - 12) != 0x7d8802a6u || rd32(at + length - 4) >> 16 != 0x9421) return 0;
    u32 entry = at - 4;
    for (unsigned n = 0; n < 10; ++n) {
        u32 load = rd32(entry - 4), reg = (load >> 21) & 31;
        if ((load & 0xfc1f0000u) != 0x801f0000u || reg < 14 || reg == 31) return 0;
        u32 p = frame + (s16)load;
        if (!xb_mem_readable(tc_port_address(p), 4) || rd32(p) != (u32)args->nv[reg-14]) return 0;
        entry -= 4;
        if (!memcmp(tc_base + (entry - length), tc_base + at, length)) return entry - length;
    }
    return 0;
}
