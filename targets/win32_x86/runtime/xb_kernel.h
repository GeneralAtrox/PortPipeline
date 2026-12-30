/* Imported functions of a Win32 image as host calls (included by xb_rt.h, which names the console's import layer so).
   A translated call through an import slot is one xb_import with the slot and the call site. */
#ifndef XB_KERNEL_H
#define XB_KERNEL_H

/* w32_imports.c: the judge mocks the call like any indirect one; a port build stops loudly, naming the import. */
void xb_import(XbCpu *c, u32 slot, u32 site);

/* Scripted instructions in the Win32 judge (xb_runner.c). */
void xb_mock_rdtsc(XbCpu *c);
void xb_mock_x87(XbCpu *c, u32 which, u32 need, s32 net);

#endif
