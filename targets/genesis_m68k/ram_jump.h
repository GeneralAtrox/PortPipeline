/* Writable code cannot use the cartridge's PC-only dispatch. Specialize
   JMP (xxx).L by opcode, fetching the current operand through the bus
   every time. This also handles a target spanning a RAM mirror boundary. */
static int ram_jump(u32 pc)
{
#ifdef GEN_NATIVE
    if (ram[pc & 65535] == 0x4e && ram[(pc+1) & 65535] == 0xf9) {
        m68k.cyc += 12;
        m68k.pc = sat_snd_rd(pc+2, 4);
        return 1;
    }
#else
    (void)pc;
#endif
    return 0;
}
