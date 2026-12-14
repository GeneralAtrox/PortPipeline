#pragma once
#include "tc_rt.h"
#include <intrin.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
typedef uint8_t u8;
typedef uint16_t u16;
typedef int16_t s16;
enum { SP=1, SI=2, AI=4, VI=8, PI=16, DP=32, VI_PERIOD=781250, SP_AFTER_DP=4096, DP_CMD_BUSY=0x40, MAX_RAM=8388608 };
enum { SRAM_BYTES=32768, FLASH_BYTES=131072 };
typedef struct {
    u32 mode,page;
    u8 buffer[128];
} Flash;
typedef struct {
    Cpu cpu;
    u32 ram_size, vi, gfx, audio, pi_count, si_count;
    u64 clock, next_vi, compare, ai_due, ai_next;
    u32 sp[8], mi[4], vi_reg[16], pi[16], si, si_status, ai[8], dp[8];
    u32 pad[4], connected, rumble, motor, ee_size;
    u8 pak_bank[4];
    u64 sp_due;
    u32 dirty;
    u8 dmem[8192], pif[64], eeprom[2048], pak[4][32768];
    Flash flash;
    u8 storage[FLASH_BYTES];
} Machine;
extern u32 cart_storage, cart_pak;
extern Machine m;
extern u8 ram[MAX_RAM], *rom;
extern u32 rom_size;
extern u8 *g_n64_rlut[], *g_n64_wlut[];
static inline u32 be32(const void *p) { u32 w; memcpy(&w,p,4); return _byteswap_ulong(w); }
static inline u16 be16(const void *p) { u16 w; memcpy(&w,p,2); return _byteswap_ushort(w); }
static inline void put32(void *p,u32 w) { w=_byteswap_ulong(w); memcpy(p,&w,4); }
static inline void put16(void *p,u16 w) { w=_byteswap_ushort(w); memcpy(p,&w,2); }
static inline u8 *span(u32 a,u32 n) {
    a &= 0x1fffffffu;
    return a<=m.ram_size && n<=m.ram_size-a ? ram+a : NULL;
}
int n64_boot(const char *path,u32 size);
void n64_map(void);
void advance(u32 ticks);
void exception(Cpu *c,u32 code,int delay);
void irq_poll(Cpu *c);
void n64_vi(void);
void pi_dma(u32 len,int to_cart);
u32 flash_status(void);
void flash_command(u32 command);
void si_dma(int receive);
void sp_run(void);
void sp_complete(void);
void rdp_done(void);
void gbi(u32 data,u32 size);
void audio_task(u32 data,u32 size);
void jpeg_task(u32 data,u32 size);
void ai_write(u32 len);
u32 rcp_read(u32 a);
void rcp_write(u32 a,u32 w);
u32 interpret(Cpu *c);
int run_to(u32 vi);
typedef u32 (*Block)(Cpu *,const u8 *);
extern Block blocks[16384];
/* Old guest libraries without CU1 guards corrupt lazy FPU thread state. */
void install_blocks_cop1(void);
void profile(const char *path);
extern u64 fallback, translated;
void pak_format(void);
void save_load(const char *path);
int save_flush(const char *path);
