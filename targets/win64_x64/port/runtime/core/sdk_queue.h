/* Guest-resident deferred calls. Each pump takes a snapshot of the tail:
   a callback may cancel work or enqueue another request for the next tick. */
#ifndef W64_SDK_QUEUE_H
#define W64_SDK_QUEUE_H
#include "extensions.h"

enum { SDK_CAPACITY=128 };
typedef struct SdkCall {
    u64 pc,data;
    u32 kind,status;
} SdkCall;
typedef struct SdkQueue {
    SdkCall pending[SDK_CAPACITY];
    u32 head,count,running,epoch;
} SdkQueue;
typedef void (*SdkInvoke)(Machine *,void *,SdkCall);

static inline u64 sdk_root(Machine *m,u32 index)
{
    return GET(GET(m->d.scratch+W_EXTRAS,8)+8*index,8);
}

static inline int sdk_post(Machine *m,SdkQueue *q,u64 pc,u64 data,u32 kind,u32 status)
{
    if(!pc || !guest_function(m,pc)) return (int)failed(m,87);
    if(q->count>=SDK_CAPACITY) return (int)failed(m,8);
    q->pending[(q->head+q->count++)%SDK_CAPACITY]=(SdkCall){pc,data,kind,status};
    return 1;
}

static inline void sdk_reset(SdkQueue *q)
{
    memset(q->pending,0,sizeof q->pending);
    q->count=q->head=0;
    q->epoch++;
}

static inline void sdk_pump(Machine *m,SdkQueue *q,void *state,SdkInvoke invoke)
{
    if(q->running) return;
    q->running=1;
    u32 epoch=q->epoch;
    for(u32 left=q->count;left && q->count && epoch==q->epoch && !m->stopped;left--){
        SdkCall call=q->pending[q->head];
        memset(q->pending+q->head,0,sizeof call);
        q->head=(q->head+1)%SDK_CAPACITY;
        q->count--;
        if(call.pc && guest_function(m,call.pc)) invoke(m,state,call);
    }
    q->running=0;
}
#endif
