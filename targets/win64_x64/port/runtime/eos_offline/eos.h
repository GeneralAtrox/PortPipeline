#ifndef W64_EOS_H
#define W64_EOS_H
#include "sdk_queue.h"

enum { OK=0,NO_CONNECTION=1,INVALID_USER=3,INVALID_AUTH=4,INVALID_PARAMETERS=10,
       INCOMPATIBLE_VERSION=13,NOT_CONFIGURED=14,ALREADY_CONFIGURED=15,
       NOT_FOUND=18,LIMIT_EXCEEDED=22 };
enum { PLATFORMS=8,NOTICES=128,IDS=128,SEARCHES=32 };
typedef struct Notice {
    u64 id,handle,pc,data;
    char event[64];
} Notice;
typedef struct Platform {
    u64 handle;
    u32 application,network;
    SdkQueue queue;
    Notice notice[NOTICES];
    u64 search[SEARCHES];
    u64 info[32];
} Platform;
typedef struct Identifier {
    u64 handle;
    u32 product;
    char hex[33];
} Identifier;
typedef struct Eos {
    u64 serial,notification,logger,container;
    u32 initialized,used;
    Platform platforms[PLATFORMS];
    Identifier ids[IDS];
    char strings[46][48];
} Eos;
u64 eos_helper(Machine *,Eos *,const char *);
#endif
