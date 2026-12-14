/* SH-4 callback veneers which dispatch through a literal pool. Only match the
 * complete instruction sequence. The delay slot reads a live guest pointer,
 * while code and literals come from the original boot image (see tx_rt.c). */
#ifndef PORT_TX_THUNK_H
#define PORT_TX_THUNK_H

static u32 tx_indirect_thunk(const u8 *image, u32 size, u32 off, PortTcArgs *args)
{
    u16 op[5];
    u32 dest, slot;
    if (size - off < sizeof op) return 0;
    memcpy(op, image + off, sizeof op);
    u32 jump_reg = op[0] >> 8 & 3u, ptr_reg = op[2] >> 8 & 3u;
    if ((op[0] & 0xfc00u) != 0xd000u ||             /* mov.l @(disp,PC),Rm */
        (op[1] & 0xfc00u) != 0xe400u ||             /* mov #imm,R4..R7 */
        (op[2] & 0xfc00u) != 0xd000u ||             /* mov.l @(disp,PC),Rn */
        jump_reg == ptr_reg || op[3] != (0x402bu | jump_reg << 8) || /* jmp @Rm */
        (op[4] & 0xfcffu) != (0x6402u | ptr_reg << 4)) return 0;   /* mov.l @Rn,R4..R7 */
    u32 a = ((off + 4u) & ~3u) + 4u * (op[0] & 255u);
    u32 b = ((off + 8u) & ~3u) + 4u * (op[2] & 255u);
    if (a > size - 4u || b > size - 4u) return 0;
    memcpy(&dest, image + a, sizeof dest);
    memcpy(&slot, image + b, sizeof slot);
    if ((dest & 1u) || guest_fold(dest) - PORT_IMAGE_BASE >= size ||
        (slot & 3u) || guest_fold(slot) - GUEST_RAM_BASE > GUEST_RAM_SIZE - 4u) return 0;
    if (args) {
        args->rlo[jump_reg] = dest;
        args->rlo[ptr_reg] = slot;
        args->r[op[1] >> 8 & 3u] = (u32)(s32)(s8)op[1];
        args->r[op[4] >> 8 & 3u] = rd32(slot);
    }
    return guest_fold(dest);
}

#endif
