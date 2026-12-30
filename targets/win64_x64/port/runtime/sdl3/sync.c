#include "w64.h"

/* A blocked worker keeps its guest return address and retries at its next slice. */
static int acquire(Machine *m,u64 a)
{
    u32 id=(u32)m->working+1;
    if(GET(a,4) && GET(a,4)!=id) return 0;
    PUT(a,4,id);PUT(a+4,4,GET(a+4,4)+1);return 1;
}

static void unlock(Machine *m,u64 a)
{
    if(GET(a,4)!=(u32)m->working+1) return;
    u32 depth=(u32)GET(a+4,4)-1;
    PUT(a+4,4,depth);if(!depth) PUT(a,4,0);
}

u64 w_sync(Machine *m,const char *name)
{
    u64 a=A(0),b=A(1);
    Worker *job=m->working?&m->d.jobs[m->working-1]:NULL;
    if(IS("SDL_CreateThreadRuntime")) return w_spawn(m,a,A(2));
    if(IS("SDL_GetAtomicInt")) return GET(a,4);
    if(IS("SDL_SetAtomicInt")){u64 old=GET(a,4);PUT(a,4,b);return old;}
    if(IS("SDL_CreateMutex") || IS("SDL_CreateCondition") || IS("SDL_CreateSemaphore")){
        u64 h=w_alloc(m,8);
        if(h && IS("SDL_CreateSemaphore")) PUT(h,4,a);
        return h;
    }
    if(IS("SDL_DestroyCondition") || IS("SDL_DestroyMutex")){w_free(m,a);return 0;}
    /* SDL permits locking an optional mutex before it is created. */
    if(!a && (IS("SDL_LockMutex") || IS("SDL_UnlockMutex"))) return 0;
    if(IS("SDL_UnlockMutex")){unlock(m,a);return 0;}
    if(IS("SDL_SignalSemaphore") || IS("SDL_SignalCondition")){PUT(a,4,GET(a,4)+1);return 0;}
    if(IS("SDL_BroadcastCondition")){PUT(a+4,4,GET(a+4,4)+1);return 0;}
    if(IS("SDL_WaitCondition") || IS("SDL_WaitConditionTimeout")){
        u32 timeout=IS("SDL_WaitCondition") || (int)U(2)<0?0xffffffffu:U(2);
        Worker local={0},*w=job?job:&local;
        if(!w->condition){
            w->condition=a;w->generation=(u32)GET(a+4,4);w->deadline=(u64)m->d.ms+timeout;
            unlock(m,b);
        }
        while(!m->stopped){
            int ready=GET(a,4) || GET(a+4,4)!=w->generation;
            if((ready || m->d.ms>=w->deadline) && acquire(m,b)){
                if(GET(a,4)) PUT(a,4,GET(a,4)-1);
                w->condition=0;return (u32)ready;
            }
            if(job){m->yielded=3;break;}
            w_delay(m,1);
        }
        return 0;
    }
    if(IS("SDL_LockMutex") || IS("SDL_WaitThread") || IS("SDL_WaitSemaphore") || IS("SDL_TryWaitSemaphore")){
        while(!m->stopped){
            if(IS("SDL_LockMutex")){if(acquire(m,a)) return 0;}
            else if(GET(a,4)){
                if(IS("SDL_WaitThread")){if(b) PUT(b,4,GET(a+8,4));w_free(m,a);}
                else PUT(a,4,GET(a,4)-1);
                return 1;
            }
            if(IS("SDL_TryWaitSemaphore")) return 0;
            if(job){m->yielded=3;break;}
            w_delay(m,1);
        }
    }
    return 0;
}
