/* Private guest ABI. Every durable link is a guest VA, even in the work queue. */
#ifndef W64_MF_H
#define W64_MF_H
#include "extensions.h"
#define PTRERR 0x80004003u
#define INVALID 0x80070057u
#define UNSUPPORTED 0x80004001u
#define NOMEM 0x8007000eu
#define BADSTATE 0xc00d36b2u
#define SMALLBUF 0xc00d36b1u
#define CLOSED 0xc00d3e85u
#define MISSING 0xc00d36e6u
#define WRONGTYPE 0xc00d36bdu
#define READ(a,n) w_try_ptr(m,(a),(n),0)
#define WRITE(a,n) w_try_ptr(m,(a),(n),1)
enum { ATTR=1, TYPE, SAMPLE, BUFFER, RESULT, QUEUE, EVENT, READER, SESSION, CLOCK };
typedef struct Item { u8 id[16];u32 type,size;u64 value; } Item;
typedef struct Object {
    u64 vt,self,items,raw,data,stamp,duration,callback,state,object,source;
    u64 children[16];
    u32 kind,refs,count,used,flags,size,length,locked,closed,status,valid,origin;
} Object;
typedef struct Work { u64 key,event,result;u32 reader_slot,reserved; } Work;
typedef struct Foundation {
    u64 vt,serial,objects[256];
    Work pending[64];
    u32 started,ticking;
} Foundation;
static inline Foundation *foundation(Machine *m)
{
    return extension(m,X_MF,sizeof(Foundation));
}
static inline u32 output(Machine *m,u64 p,u32 size,u64 value)
{
    if(!WRITE(p,size)) return PTRERR;
    PUT(p,size,value);
    return 0;
}
Object *mf_find(Machine *,u64,u32);
Object *mf_new(Machine *,u32);
u32 mf_release(Machine *,Object *);
void mf_ref(Machine *,u64,int);
u32 mf_return(Machine *,u64,u64);
u32 mf_attributes(Machine *,Object *,u32);
void mf_clear(Machine *,Object *);
u32 mf_wave(Machine *,Object *);
u32 mf_sample(Machine *,Object *,u32);
Object *mf_buffer(Machine *,u32,u32);
u64 mf_reader_callback(Machine *,Object *);
u32 mf_read_async(Machine *,Object *,int);
u32 mf_async(Machine *,const char *);
u64 mf_events(Machine *,Object *,u32);
#endif
