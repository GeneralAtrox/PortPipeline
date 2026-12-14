/* The guest consumes a decoded input object, not an XInput handle. Each
 * seat needs its own button edges, stick dead zones and double-tap timers.
 * 00118880 updates those from the device record filled by 00150000. */
#define DR_PAD_BYTES 0x29cu
#define DR_PAD_STRIDE 0x300u

static u32 dr_axis(int value)
{
    return value == 128 ? 32767u : (u32)(value * 256);
}

static void dr_packet(u32 packet, u32 player, HostPad pad, int connected)
{
    static const u8 digital[] = {10, 11, 12, 13, 6, 7, 14, 15};
    s8 rx = 0, ry = 0;
    if (connected) host_pad_right_stick(player, &rx, &ry);
    wr32(packet, dr_axis(pad.x));
    wr32(packet + 4, dr_axis(-pad.y));
    wr32(packet + 12, dr_axis(rx));
    wr32(packet + 16, dr_axis(-ry));
    pad.x = pad.y = 0;
    u32 buttons = connected ? host_actions(&pad) : 0, bits = 0;
    for (u32 i = 0; i < 8; i++) bits |= ((buttons >> digital[i]) & 1u) << i;
    wr32(packet + 0x20, bits);
    for (u32 i = 0; i < 6; i++) wr8(packet + 0x30 + i, (buttons >> i & 1u) ? 255 : 0);
    wr8(packet + 0x36, (buttons & 256) ? (pad.l ? pad.l : 255) : 0);
    wr8(packet + 0x37, (buttons & 512) ? (pad.r ? pad.r : 255) : 0);
}

static void dr_decode(XbCpu *cpu, u32 pad)
{
    /* The callee pops one argument. Preserve the live dispatch registers
     * and return address, including the guest floating point state. */
    XbCpu call = *cpu;
    u32 packet = pad + DR_PAD_BYTES;
    call.ecx = pad;
    xbp_guest_call(&call, 0x118880, 1, &packet);
}

static int dr_init_pad(XbCpu *cpu, u32 pad, u32 source)
{
    u8 *src = xbp_ram(source, DR_PAD_BYTES);
    if (!src || rd32(source + 0x94) != source || !xbp_ram(rd32(source), 0x1c) ||
        rd32(rd32(source) + 0x18) != 0x113710) return 0;
    memcpy(xbp_ram(pad, DR_PAD_BYTES), src, DR_PAD_BYTES);
    /* The binding map has a self-reference. Start with neutral history. */
    wr32(pad + 0x94, pad);
    wr32(pad + 0x290, 0);
    memset(xbp_ram(pad + DR_PAD_BYTES, 0x38), 0, 0x38);
    dr_decode(cpu, pad);
    return 1;
}
