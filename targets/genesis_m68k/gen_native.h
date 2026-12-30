/* What a package's native C may use (gen_native_c.py has the manifest). A routine is void name(void) on the guest's own
 * registers (m68k.d, m68k.a, m68k.sr) and memory, entered with the return address on the stack. The kit pops it and
 * charges the manifest's clocks when the body returns. A body that leaves another way sets m68k.pc itself.
 *
 * Clocks: with SYMBOL_CYCLES the kit tops the charge up to exactly that number. With MIN and MAX the body charges the
 * whole cost itself, return included. Clocks a device adds (a Z80 bus access, a full VDP FIFO) come on top by themselves.
 * An interrupt due inside the routine is taken as on the console: the kit then interprets the original this once, unless
 * SYMBOL_DEFER_VINT. So a body without that flag has to do exactly what the original does, and change no interrupt mask.
 *
 * gen_decline() as a leaf's first act, before it changes anything: the original runs instead. For input outside what its
 * SYMBOL_CYCLES_MAX was worked out for, as a corrupted game can give.
 *
 * SYMBOL_NONLEAF: a body that calls the guest, waits for a device or never ends in one field. It keeps every value in the
 * guest's registers and memory, writes the stack as the original does, charges every clock, and names the original's
 * address at each step:
 *   if (gen_run(from, to, clocks)) {...}  a device-free run of instructions, at most that many clocks. When it is 0 an
 *                                         interrupt fell in the run: the original has done it, up to `to`
 *   gen_sync(pc)                          one instruction at pc follows, for a device access, a stack push or a new SR
 *   m68k.pc = pc; gen_call(target)        the JSR or BSR at pc, its clocks and all the subroutine does
 *   gen_return(), gen_leave(pc)           the last instruction done, with its clocks charged: RTS, or a jump out
 * The stack is level over a run. An SR change, a push and a pop are instructions of their own.
 *
 * SYMBOL_PIECES: a body that calls the guest and is otherwise written like a leaf (native_piece.h). gen_piece_call(site,
 * target) is the JSR or BSR at site. It stores by gen_piece_store alone and touches no device. The registers and the
 * stack are the original's at each call and at the end. m68k.pc is the entry until the body sets where it leaves to.
 *
 * gen_hurry(1) to gen_hurry(0): a pass of a main loop that simulates faster than the console. gen_package: 4 KB that
 * go into its states, zero at the start.
 *
 * SYMBOL_OBSERVE_n: gen_observe(pc) where the body reaches that instruction. The kit calls the package's gen_observer
 * itself whenever the original is interpreted there. An observer changes nothing of the guest.
 *
 * gen_load and gen_store reach ROM and work RAM and charge nothing. gen_device_rd and gen_device_wr go over the bus: charge
 * the clocks before the access first, and set SYMBOL_DEVICE.
 *
 * Nearest existing: gen_inline_mem.h - the translated blocks' own accesses, which charge as they go. */
#pragma once
#include "gen_inline_mem.h"
#include "gen_rate.h"

void gen_native_charge(u32 clocks);
void gen_decline(void);
int gen_run(u32 from, u32 to, u32 clocks);
void gen_sync(u32 pc);
void gen_call(u32 target);
void gen_return(void);
void gen_leave(u32 pc);
void gen_piece_call(u32 site, u32 target);
void gen_piece_store(u32 a, int size, u32 value);
void gen_hurry(int on);
int gen_hurried(void);
extern u32 gen_package[1024];
static inline void gen_observe(u32 pc) { gen_observer(pc); }
float port_widescreen(void); /* present.h's, 1 for 4:3 and always in a build without the shared host */
static inline u32 gen_device_rd(u32 a, int size) { return sat_snd_rd(a & 0xffffff, size); }
static inline void gen_device_wr(u32 a, int size, u32 value) { sat_snd_wr(a & 0xffffff, size, value); }
