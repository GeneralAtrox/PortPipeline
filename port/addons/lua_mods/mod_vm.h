#ifndef PORT_MOD_VM_H
#define PORT_MOD_VM_H
#include "lua_mods.h"

typedef struct ModVM ModVM;
ModVM *mod_start(const char *script, size_t length);
void mod_close(ModVM *vm);
void mod_apply(ModVM *vm);
void mod_restore(ModVM *vm);
int mod_handles(ModVM *vm, const ModEvent *event);
int mod_call(ModVM *vm, const ModEvent *event, u32 args[8], u32 *result);
#endif
