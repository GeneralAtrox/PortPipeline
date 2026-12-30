#ifndef W64_DRIVER_H
#define W64_DRIVER_H
#include "bridge.h"
#ifdef W64_ICD
#include <vulkan/vulkan_core.h>
typedef struct Slot {
    u64 raw,size,shadow,length;
    void *mapped;
    const char *type;
} Slot;
typedef struct Driver {
    VkPhysicalDevice physical;
    VkDevice device;
    VkQueue queue;
    u32 family,used;
    VkImage images[8];
    VkDeviceMemory backing[8],read_mem;
    VkBuffer read;
    VkCommandPool pool;
    VkCommandBuffer cmd;
    void *pixels;
    Slot handles[VKN];
    u8 dirty[DIRTY64];
    u8 scratch[8<<20];
} Driver;
u64 token(Driver *,u64,const char *);
void drop(Driver *,u64);
#endif
#endif
