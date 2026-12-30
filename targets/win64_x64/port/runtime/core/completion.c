/* Disk operations complete inline. A queued notification owns its byte
   count and status even after the guest reuses the OVERLAPPED or file. */
#include "w64.h"
#include "tasks.h"
#include <windows.h>

static u64 fail(Machine *m,u32 reason)
{
    PUT(m->d.scratch+48,4,reason);return 0;
}
static u64 *find(u64 *list,u32 count,u64 handle)
{
    for(u32 i=0;i<count;i++) if(list[i]==handle) return list+i;
    return NULL;
}
static u64 create(Machine *m,u64 *list,u32 count)
{
    u64 *slot=find(list,count,0);
    if(slot) *slot=w_alloc(m,list==m->d.timers?48:32);
    if(!slot || !*slot) return fail(m,ERROR_NOT_ENOUGH_MEMORY);
    return *slot;
}
static u64 associate(Machine *m)
{
    u64 file=A(0),port=A(1);
    u32 i=(u32)((file-m->d.streams)/32);
    if(port && !find(m->d.ports,16,port)) return fail(m,ERROR_INVALID_HANDLE);
    if(file==BAD64){
        if(port) return fail(m,87);
    }else{
        if(!w_file(m,file) || i<3) return fail(m,6);
        if(m->d.port[i] || !m->d.overlapped[i]) return fail(m,87);
    }
    if(!port) port=create(m,m->d.ports,16);
    if(port && file!=BAD64){m->d.port[i]=port;m->d.completion_key[i]=A(2);}
    return port;
}
static u64 post(Machine *m,u64 port,u64 node,u32 n,u64 key,u64 over,u32 error)
{
    if(!node) return fail(m,ERROR_NOT_ENOUGH_MEMORY);
    PUT(node,8,0);PUT(node+8,8,key);PUT(node+16,8,over);
    PUT(node+24,4,n);PUT(node+28,4,error);
    u64 tail=GET(port+16,8);
    if(tail) PUT(tail,8,node);else PUT(port+8,8,node);
    PUT(port+16,8,node);PUT(port,4,1);PUT(port+4,4,1);
    return 1;
}
static u64 dequeue(Machine *m)
{
    u64 h=A(0),bytes=A(1),key=A(2),out=A(3);
    if(!out || !bytes || !key) return fail(m,87);
    u32 ms=U(4);
    Worker *job=m->working?m->d.jobs+m->working-1:NULL;
    u64 until=ms==INFINITE?BAD64:(u64)m->d.ms+ms;
    if(job && job->deadline){until=job->deadline;job->deadline=0;}
    for(;;){
        if(!h || !find(m->d.ports,16,h)){PUT(out,8,0);return fail(m,6);}
        u64 node=GET(h+8,8);
        if(node){
            u64 next=GET(node,8);
            PUT(h+8,8,next);
            if(!next){PUT(h+16,8,0);PUT(h,4,0);}
            PUT(bytes,4,GET(node+24,4));PUT(key,8,GET(node+8,8));PUT(out,8,GET(node+16,8));
            u32 error=(u32)GET(node+28,4);
            w_free(m,node);
            return error?fail(m,error):1;
        }
        if(m->stopped || m->d.ms>=until){PUT(out,8,0);return fail(m,WAIT_TIMEOUT);}
        if(job){job->deadline=until;m->yielded=3;return 0;}
        w_delay(m,1);
    }
}
int w_close_async(Machine *m,u64 h)
{
    if(!h) return 0;
    u64 *slot=find(m->d.ports,16,h);
    if(slot){
        for(int i=3;i<FILES64;i++) if(m->d.port[i]==h) m->d.port[i]=0;
        for(u64 p=GET(h+8,8);p;){
            u64 next=GET(p,8);w_free(m,p);p=next;
        }
    }else slot=find(m->d.timers,32,h);
    if(!slot) return 0;
    *slot=0;w_free(m,h);return 1;
}
u64 w_transfer(Machine *m,int write)
{
    u64 a=A(0),b=A(1),bytes=A(3),over=A(4);
    u32 n=U(2),i=(u32)((a-m->d.streams)/32);
    FILE *f=w_file(m,a);
    if(bytes) PUT(bytes,4,0);
    if(!f) return fail(m,6);
    if(f==stdin || (!write && i<3) || (write && i>=3 && !m->d.writable[i])) return fail(m,5);
    if((!over && m->d.overlapped[i]) || (!b && n)) return fail(m,87);
    s64 prior=0;
    u64 event=0,port=0,node=0;
    if(over){
        event=GET(over+24,8);
        if(!(event&1)) port=m->d.port[i];
        if(port) node=w_alloc(m,32);
        if(port && !node) return fail(m,8);
        prior=_ftelli64(f);
        u64 off=GET(over+16,8);
        int append=write && off==BAD64;
        if(prior<0 || _fseeki64(f,append?0:(s64)off,append?SEEK_END:SEEK_SET)){
            w_free(m,node);return fail(m,87);
        }
    }
    size_t done=n?(write?fwrite(R(b,n),1,n,f):fread(M(b,n),1,n,f)):0;
    u32 error=ferror(f) || (write && done!=n)?ERROR_GEN_FAILURE:0;
    if(bytes) PUT(bytes,4,done);
    if(over){
        if(!write && n && !done && feof(f)) error=ERROR_HANDLE_EOF;
        if(_fseeki64(f,prior,SEEK_SET)) error=ERROR_SEEK;
        PUT(over,8,error==ERROR_HANDLE_EOF?0xc0000011u:error?0xc0000001u:0);
        PUT(over+8,8,done);
        if(event&~1ull) PUT(event&~1ull,4,1);
        if(port) post(m,port,node,(u32)done,m->d.completion_key[i],over,error);
    }
    return error?fail(m,error):1;
}

static u64 clock100(Device *d){return 133444736000000000ull+10*w_clock_us(d);}
void w_tick_timer(Machine *m,u64 h)
{
    if(!h || !find(m->d.timers,32,h)) return;
    u64 due=GET(h+8,8),now=clock100(&m->d);
    if(!due || due>now) return;
    u64 period=GET(h+16,8);
    if(GET(h+24,8)){
        Tasks *t=tasks(m,1);
        if(t && t->count<64){
            Apc *a=t->apc+t->count++;
            a->fn=GET(h+24,8);a->arg=GET(h+32,8);a->target=GET(h+40,8);a->time=now;
        }
    }
    PUT(h,4,1);PUT(h+8,8,period?now+period-(now-due)%period:0);
}
static u64 timer(Machine *m,const char *name)
{
    u64 a=A(0),b=A(1);
    if(IS("CreateWaitableTimerW")){
        u64 h=create(m,m->d.timers,32);
        if(h) PUT(h+4,4,!!b);
        return h;
    }
    if(!a || !find(m->d.timers,32,a)) return fail(m,6);
    if(IS("CancelWaitableTimer")){w_tick_timer(m,a);PUT(a+8,8,0);return 1;}
    if(!b || (s32)U(2)<0) return fail(m,87);
    if(A(3) && !tasks(m,1)) return fail(m,8);
    PUT(a+24,8,A(3));PUT(a+32,8,A(3)?A(4):0);
    PUT(a+40,8,m->working?m->d.jobs[m->working-1].handle:BAD64-1);
    u64 due=GET(b,8);
    if((s64)due<0) due=clock100(&m->d)-due;
    PUT(a,4,0);PUT(a+8,8,due?due:1);PUT(a+16,8,10000ull*U(2));return 1;
}
u64 w_async(Machine *m,const char *name)
{
    u64 a=A(0),b=A(1);
    if(IS("CreateIoCompletionPort")) return associate(m);
    if(IS("GetQueuedCompletionStatus")) return dequeue(m);
    if(IS("PostQueuedCompletionStatus")){
        if(!a || !find(m->d.ports,16,a)) return fail(m,6);
        return post(m,a,w_alloc(m,32),U(1),A(2),A(3),0);
    }
    if(strstr(name,"WaitableTimer")) return timer(m,name);
    if(IS("GetLogicalProcessorInformation")){
        SYSTEM_LOGICAL_PROCESSOR_INFORMATION rows[4]={0};
        if(!b) return fail(m,87);
        u64 size=GET(b,4);PUT(b,4,sizeof rows);
        if(!a || size<sizeof rows) return fail(m,ERROR_INSUFFICIENT_BUFFER);
        rows[0].ProcessorMask=1;rows[1].ProcessorMask=2;
        rows[2].ProcessorMask=rows[3].ProcessorMask=3;
        rows[2].Relationship=RelationNumaNode;rows[3].Relationship=RelationProcessorPackage;
        memcpy(M(a,sizeof rows),rows,sizeof rows);return 1;
    }
    if(!w_file(m,a)) return fail(m,6);
    if(IS("CancelIoEx")) return fail(m,ERROR_NOT_FOUND);
    if(!b || !A(2)) return fail(m,87);
    u32 status=(u32)GET(b,8);
    if(status==0x103) return fail(m,IS("GetOverlappedResultEx")?WAIT_TIMEOUT:ERROR_IO_INCOMPLETE);
    PUT(A(2),4,GET(b+8,8));
    if(status) return fail(m,status==0xc0000011?ERROR_HANDLE_EOF:ERROR_GEN_FAILURE);
    return 1;
}
