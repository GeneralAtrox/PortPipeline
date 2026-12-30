/* No host event log or trace sessions. Retain registration identity and
   per-thread activity, including generation numbers across close and rewind. */
#include "extensions.h"
#include <windows.h>

typedef struct Registration {u64 key;u8 provider[16];} Registration;
typedef struct Trace {
    u32 serial,sequence;
    u8 activity[WORKERS64+1][16];
    Registration slots[64];
} Trace;

static u64 activity(Machine *m,Trace *trace,u32 op,u64 out)
{
    if(!out || !op || op>5) return ERROR_INVALID_PARAMETER;
    u8 *current=trace->activity[m->working],id[16];
    memcpy(id,current,16);
    if(op==2 || op==4) memcpy(current,R(out,16),16);
    if(op==3 || op==5){
        GUID guid={++trace->sequence,0x6400,0x4000,{0x80,1,2,3,4,5,6,7}};
        if(op==5) memcpy(current,&guid,16);
        else memcpy(id,&guid,16);
    }
    if(op!=2) memcpy(M(out,16),id,16);
    return 0;
}
u64 w_event_log(Machine *m,const char *name)
{
    u64 a=A(0),b=A(1),d=A(3);
    if(IS("EnumerateTraceGuidsEx")){
        if(!A(5)) return ERROR_INVALID_PARAMETER;
        PUT(A(5),4,0);
        return U(0)==0?0:ERROR_NOT_FOUND;
    }
    Trace *trace=extension(m,X_TRACE,sizeof *trace);
    int source=IS("RegisterEventSourceW") || IS("DeregisterEventSource") || IS("ReportEventW");
    if(!trace) return source?failed(m,8):8;
    if(IS("EventActivityIdControl")) return activity(m,trace,U(0),b);
    if(IS("RegisterEventSourceW") || IS("EventRegister")){
        if(source){
            if(a && GET(a,2)) return failed(m,ERROR_BAD_NETPATH);
            if(!b || !GET(b,2)) return failed(m,87);
        }else{
            if(!a || !d) return 87;
            PUT(d,8,0);
        }
        for(u32 i=0;i<64;i++){
            Registration *r=trace->slots+i;
            if(r->key) continue;
            r->key=0x6300000000000000ull+2ull*(++trace->serial)+(u32)source;
            if(source) return r->key;
            memcpy(r->provider,R(a,16),16);
            PUT(d,8,r->key);return 0;
        }
        return source?failed(m,8):8;
    }
    if(a && (a&1)==(u32)source) for(u32 i=0;i<64;i++){
        Registration *r=trace->slots+i;
        if(r->key!=a) continue;
        if(IS("EventUnregister") || IS("DeregisterEventSource")) memset(r,0,sizeof *r);
        else if(source){
            if(((u16)A(5) && !A(7)) || (U(6) && !A(8))) return failed(m,87);
        }else if(IS("EventWriteString")){
            if(!d) return 87;
        }else if(IS("EventSetInformation")){
            if(U(3) && !A(2)) return 87;
        }else{
            u32 index=IS("EventWriteEx")?6:IS("EventWriteTransfer")?4:2;
            if(!b || U(index)>128 || (U(index) && !A(index+1))) return 87;
        }
        return (u32)source;
    }
    return source?failed(m,6):6;
}
