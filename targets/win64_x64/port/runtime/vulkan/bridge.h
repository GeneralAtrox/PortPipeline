#ifndef W64_BRIDGE_H
#define W64_BRIDGE_H
#include "w64.h"

#define VKERR ((u32)-3)
#define VKSURFACE 0x56000001ull
#define VKSWAP 0x56000002ull
#define VKTOKEN 0x56010000ull
#define VKN 32768
typedef struct Chain {
    u64 images[8],device;
    u32 count,next,acquired,format,width,height;
} Chain;
u64 vk_backend(Machine *,const char *);
int vk_valid(Machine *,u64,const char *);
int vk_images(Machine *,Chain *,int);
int vk_signal(Machine *,u64,u64);
int vk_pixels(Machine *,Chain *,u32,u64);
#endif
