/* Test-only adapter. Build against an external Musashi checkout. */
#include <string.h>
#include "m68k.h"
typedef unsigned int U;
static unsigned char mem[65536];

U m68k_read_memory_8(U a) { return mem[a & 65535]; }
U m68k_read_memory_16(U a) { return m68k_read_memory_8(a)*256 + m68k_read_memory_8(a+1); }
U m68k_read_memory_32(U a) { return m68k_read_memory_16(a)*65536 + m68k_read_memory_16(a+2); }
void m68k_write_memory_8(U a, U v) { mem[a & 65535] = (unsigned char)v; }
void m68k_write_memory_16(U a, U v) {
    m68k_write_memory_8(a, v>>8);
    m68k_write_memory_8(a+1, v);
}
void m68k_write_memory_32(U a, U v) {
    m68k_write_memory_16(a, v>>16);
    m68k_write_memory_16(a+2, v);
}

__declspec(dllexport) void reference(U *r, unsigned char *image)
{
    memcpy(mem, image, sizeof mem);
    m68k_init();
    m68k_set_cpu_type(M68K_CPU_TYPE_68000);
    m68k_pulse_reset();
    m68k_execute(1); /* consume reset clocks */
    m68k_set_reg(M68K_REG_SR, r[19]);
    m68k_set_reg((r[19] & 8192) ? M68K_REG_USP : M68K_REG_ISP, r[17]);
    for (int i=0; i<16; i++) m68k_set_reg(M68K_REG_D0+i, r[i]);
    m68k_set_reg(M68K_REG_PC, r[16]);
    r[18] = m68k_execute(1);
    for (int i=0; i<16; i++) r[i] = m68k_get_reg(NULL, M68K_REG_D0+i);
    r[16] = m68k_get_reg(NULL, M68K_REG_PC);
    r[19] = m68k_get_reg(NULL, M68K_REG_SR);
    r[17] = m68k_get_reg(NULL, (r[19] & 8192) ? M68K_REG_USP : M68K_REG_ISP);
    memcpy(image, mem, sizeof mem);
}
