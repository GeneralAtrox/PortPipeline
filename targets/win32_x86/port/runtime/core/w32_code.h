#ifndef W32_CODE_H
#define W32_CODE_H
#include "w32.h"
typedef struct {
    XbCpu *c;
    u32 start,pc,width,rep,segment;
} Decode;
typedef struct { u32 addr,reg; } Operand;

__declspec(noreturn) void w_opcode(Decode *d);
u32 w_alu(XbCpu *c,u32 op,u32 a,u32 b,u32 width);
u32 w_shift(Decode *d,u32 op,u32 a,u32 n,u32 other);
u32 w_condition(XbCpu *c,u32 code);
void w_product(Decode *d,u32 op,u32 v);
void w_x87(Decode *d,u32 op,u32 mod,u32 addr);
u32 w_imul(XbCpu *c,u32 a,u32 b,u32 width);
static inline u32 mask(u32 w) { return UINT32_MAX>>(32-8*w); }
static inline s32 sign(u32 v,u32 w) { return (s32)(v<<(32-8*w))>>(32-8*w); }
#endif
