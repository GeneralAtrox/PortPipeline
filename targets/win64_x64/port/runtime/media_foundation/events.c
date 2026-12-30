/* Local work queues run on cooperative guest ticks. Dispatch a snapshot
   of ready work in ticket order, with reentrant additions on the next tick. */
#include "mf.h"

static u64 invoke_address(Machine *m,u64 callback)
{
    if(!READ(callback,8)) return 0;
    u64 vt=GET(callback,8);
    if(!READ(vt,40)) return 0;
    u64 fn=GET(vt+32,8);
    return guest_function(m,fn)?fn:0;
}
static Object *result(Machine *m,u64 obj,u64 cb,u64 state)
{
    Object *o=mf_new(m,RESULT);
    if(!o) return NULL;
    o->object=obj;o->callback=cb;o->state=state;
    mf_ref(m,obj,1);mf_ref(m,cb,1);mf_ref(m,state,1);
    return o;
}
static u32 enqueue(Machine *m,Object *o,u64 event,u64 key)
{
    Foundation *f=foundation(m);
    if(!o || !invoke_address(m,o->callback)) return INVALID;
    if(key && !WRITE(key,8)) return PTRERR;
    for(int j=0;j<64;j++) if(!f->pending[j].result){
        f->pending[j]=(Work){++f->serial,event,o->self,0,0};
        if(key) PUT(key,8,f->serial);
        o->refs++;return 0;
    }
    return NOMEM;
}
static u64 reader_fn(Machine *m,Object *o,u32 slot)
{
    if(!READ(o->callback,8)) return 0;
    u64 vt=GET(o->callback,8);
    if(!READ(vt,40)) return 0;
    u64 fn=GET(vt+slot*8,8);
    return guest_function(m,fn)?fn:0;
}
u32 mf_read_async(Machine *m,Object *o,int flush)
{
    Foundation *f=foundation(m);
    u32 slot=flush?4:3;
    if(!reader_fn(m,o,slot)) return INVALID;
    if(flush) for(int j=0;j<64;j++){
        Work *w=f->pending+j;
        if(w->result==o->self && w->reader_slot==3){
            memset(w,0,sizeof *w);
            mf_release(m,o);
        }
    }
    for(int j=0;j<64;j++) if(!f->pending[j].result){
        f->pending[j]=(Work){++f->serial,0,o->self,slot,0};
        o->refs++;
        return 0;
    }
    return NOMEM;
}
static void read_complete(Machine *m,Object *o,u32 slot)
{
    u64 fn=reader_fn(m,o,slot);
    if(!fn) return;
    if(slot==4){w_call(m,fn,o->callback,0,0,0);return;}
    /* Reserve the two stack arguments above w_call's shadow space.
       OnReadSample(S_OK, stream 0, ENDOFSTREAM, timestamp 0, NULL). */
    u64 saved=m->cpu.rsp;
    m->cpu.rsp=(saved&~15ull)-16;
    PUT(m->cpu.rsp,8,0);PUT(m->cpu.rsp+8,8,0);
    w_call(m,fn,o->callback,0,0,2);
    m->cpu.rsp=saved;
}
void w_mf_tick(Machine *m)
{
    u64 table=GET(m->d.scratch+W_EXTRAS,8);
    if(!table || !GET(table+8*X_MF,8)) return;
    Foundation *f=foundation(m);
    if(!f || !f->started || f->ticking) return;
    f->ticking=1;
    u64 end=f->serial;
    while(f->started){
        Work *w=NULL;
        for(int j=0;j<64;j++){
            Work *p=f->pending+j;
            if(p->result && p->key<=end && (!w || p->key<w->key) &&
               (!p->event || (READ(p->event,8) && w_ready(m,p->event,0)))) w=p;
        }
        if(!w) break;
        if(w->event) w_ready(m,w->event,1);
        u32 slot=w->reader_slot;
        Object *o=mf_find(m,w->result,slot?READER:RESULT);
        memset(w,0,sizeof *w);
        if(slot && o){
            read_complete(m,o,slot);
            mf_release(m,o);
        }else if(o){
            u64 fn=invoke_address(m,o->callback);
            if(fn) w_call(m,fn,o->callback,o->self,0,0);
            mf_release(m,o);
        }
    }
    f->ticking=0;
}

u32 mf_async(Machine *m,const char *name)
{
    u64 a=A(0),b=A(1),c=A(2),d=A(3);
    if(IS("MFShutdown")){
        Foundation *f=foundation(m);
        if(!--f->started) for(int j=0;j<64;j++){
            u64 addr=f->pending[j].result;
            memset(f->pending+j,0,sizeof(Work));
            mf_ref(m,addr,0);
        }
        return 0;
    }
    if(IS("MFCreateAsyncResult")){
        if(output(m,d,8,0)) return PTRERR;
        if(b && !invoke_address(m,b)) return INVALID;
        Object *o=result(m,a,b,c);
        if(!o) return NOMEM;
        PUT(d,8,o->self);return 0;
    }
    if(IS("MFInvokeCallback")) return enqueue(m,mf_find(m,a,RESULT),0,0);
    if(IS("MFPutWaitingWorkItem")){
        if(a<ARENA64 || !READ(a,8)) return INVALID;
        return enqueue(m,mf_find(m,c,RESULT),a,d);
    }
    if(!invoke_address(m,b)) return INVALID;
    Object *o=result(m,0,b,c);
    if(!o) return NOMEM;
    u32 hr=enqueue(m,o,0,0);
    mf_release(m,o);return hr;
}

static u32 deliver(Machine *m,Object *q,u64 event)
{
    if(q->callback){
        Object *o=result(m,event,q->callback,q->state);
        if(!o) return NOMEM;
        o->source=q->self;
        u32 hr=enqueue(m,o,0,0);
        mf_release(m,o);
        if(hr) return hr;
        u64 cb=q->callback,state=q->state;
        q->callback=q->state=0;
        mf_ref(m,cb,0);mf_ref(m,state,0);
        return 0;
    }
    if(q->used==16) return NOMEM;
    q->children[q->used++]=event;mf_ref(m,event,1);return 0;
}
static u32 post(Machine *m,Object *q,u32 type,u64 guid,u32 status)
{
    if(guid && !READ(guid,16)) return PTRERR;
    Object *e=mf_new(m,EVENT);
    if(!e) return NOMEM;
    e->flags=type;e->status=status;
    if(guid){e->stamp=GET(guid,8);e->duration=GET(guid+8,8);}
    u32 hr=deliver(m,q,e->self);
    mf_release(m,e);return hr;
}
static void pop_event(Object *q)
{
    memmove(q->children,q->children+1,8*(--q->used));
    q->children[q->used]=0;
}
static u32 queue_method(Machine *m,Object *q,u32 k)
{
    u64 b=A(1),c=A(2);
    if(k==3){
        if(output(m,c,8,0)) return PTRERR;
        if(!q->used) return 0xc00d3e80;
        PUT(c,8,q->children[0]);pop_event(q);return 0;
    }
    if(k==4){
        if(q->callback) return 0xc00d36d9;
        if(!invoke_address(m,b)) return INVALID;
        q->callback=b;q->state=c;
        mf_ref(m,b,1);mf_ref(m,c,1);
        if(!q->used) return 0;
        u64 a=q->children[0];
        u32 hr=deliver(m,q,a);
        if(!hr){pop_event(q);mf_ref(m,a,0);}
        else{q->callback=q->state=0;mf_ref(m,b,0);mf_ref(m,c,0);}
        return hr;
    }
    if(k==5){
        Object *o=mf_find(m,b,RESULT);
        if(!o || o->source!=q->self) return INVALID;
        u32 hr=mf_return(m,c,o->object);
        if(!hr) o->source=0;
        return hr;
    }
    if(k==6 && q->kind==QUEUE) return mf_find(m,b,EVENT)?deliver(m,q,b):INVALID;
    if(k==6 || k==7 || k==8){
        if(A(4) && (k==8 || !READ(A(4),2) || GET(A(4),2))) return UNSUPPORTED;
        return post(m,q,U(1),c,U(3));
    }
    return UNSUPPORTED;
}

static u64 elapsed(Machine *m,Object *clock)
{
    return clock->stamp+(clock->flags==1?(u32)(m->d.ms-clock->origin)*10000ull:0);
}
static u32 control(Machine *m,Object *clock,u32 state)
{
    clock->stamp=state==2?0:elapsed(m,clock);
    clock->flags=state;clock->origin=m->d.ms;
    return 0;
}
u64 mf_events(Machine *m,Object *o,u32 k)
{
    u64 b=A(1),c=A(2);
    if(o->kind==RESULT){
        if(k==3) return mf_return(m,b,o->state);
        if(k==4) return o->status;
        if(k==5){o->status=U(1);return 0;}
        if(k==6) return mf_return(m,b,o->object);
        if(k==7) return o->state;
    }
    if(o->kind==EVENT){
        if(k==33 || k==35) return output(m,b,4,k==33?o->flags:o->status);
        if(k==34){
            if(!WRITE(b,16)) return PTRERR;
            PUT(b,8,o->stamp);PUT(b+8,8,o->duration);return 0;
        }
        if(k==36){
            if(!WRITE(b,24)) return PTRERR;
            memset(M(b,24),0,24);return 0;
        }
    }
    if(o->kind==CLOCK){
        if(k==3 || k==5) return output(m,b,4,0);
        if(k==4){
            if(!WRITE(c,8) || !WRITE(A(3),8)) return PTRERR;
            PUT(c,8,elapsed(m,o));PUT(A(3),8,m->d.ms*10000ull);return 0;
        }
        if(k==6) return output(m,c,4,o->flags);
        if(k==10) return output(m,b,8,elapsed(m,o));
        if(k==13){
            control(m,o,1);
            if(b!=0x7fffffffffffffffull) o->stamp=b;
            return 0;
        }
        if(k==14 || k==15) return control(m,o,k==14?2:3);
    }
    if(o->kind!=SESSION && o->kind!=QUEUE) return UNSUPPORTED;
    if(o->closed) return CLOSED;
    if(k==(o->kind==SESSION?13u:9u)){
        o->closed=1;
        mf_ref(m,o->callback,0);mf_ref(m,o->state,0);o->callback=o->state=0;
        while(o->used) mf_ref(m,o->children[--o->used],0);
        return 0;
    }
    if((o->kind==QUEUE && k<9) || k<=6) return queue_method(m,o,k);
    if(k==14) return mf_return(m,b,o->object);
    if(k==15) return output(m,b,4,0);
    if(k>=9 && k<=12){
        Object *clock=mf_find(m,o->object,CLOCK);
        u32 hr=post(m,o,k+94,0,0);
        if(hr) return hr;
        control(m,clock,k==9?1:k==10?3:2);
        if(k==9){
            control(m,clock,2);
            return post(m,o,107,0,0); /* no streams, immediate end */
        }
        return 0;
    }
    return UNSUPPORTED;
}
