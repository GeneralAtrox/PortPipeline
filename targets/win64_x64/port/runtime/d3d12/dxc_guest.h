#pragma once
#include "bridge.h"

/* DXC has a separate, GPU-independent set of arena objects. */
#define DXC_PROC (DX12PROC+0x8000)
typedef struct DxcSource {u64 address,size;u32 encoding,pad;} DxcSource;
typedef struct DxcGuest {
    u64 table,methods[16];
    u32 kind,refs,encoding,status;
    u64 data,size,owner,outputs[9];
} DxcGuest;

extern const GUID compiler_class,compiler_id,result_id;
u32 dxc_create(Machine *);
u64 dxc_dispatch(Machine *);
u32 dxc_compile(Machine *,u64);
u32 dxc_result(Machine *,u64,u32,ID3D10Blob **);
