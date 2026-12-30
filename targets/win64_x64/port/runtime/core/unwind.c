/* AMD64 CONTEXT and RUNTIME_FUNCTION are guest structures throughout. */
#include "w64.h"
#include <setjmp.h>
#define REG(ctx,i) ((ctx)+120+8ull*(i))
#define SP(ctx) REG(ctx,4)
#define IP(ctx) REG(ctx,16)
#define XMM(ctx,i) ((ctx)+416+16ull*(i))
#define CTXSIZE 1232
typedef struct WOwner { jmp_buf jump; struct WOwner *previous; } WOwner;

static void registers(Machine *m,u64 ctx)
{
    X64Cpu *c=&m->cpu;
    memset(M(ctx,CTXSIZE),0,CTXSIZE);
    PUT(ctx+48,4,0x10000b);PUT(ctx+52,4,c->fp.mxcsr);PUT(ctx+68,4,c->flags);
    for(unsigned i=0;i<16;i++){
        PUT(REG(ctx,i),8,c->r[i]);
        memcpy(M(XMM(ctx,i),16),&c->ymm[i],16);
    }
    PUT(ctx+56,2,0x33);PUT(ctx+66,2,0x2b);PUT(ctx+256,2,c->fp.fcw);
    PUT(ctx+280,4,c->fp.mxcsr);PUT(IP(ctx),8,c->rip);
}
static void capture(Machine *m,u64 ctx)
{
    X64Cpu *c=&m->cpu;
    registers(m,ctx);
    PUT(SP(ctx),8,c->rsp+8);PUT(IP(ctx),8,GET(c->rsp,8));
}

typedef struct Table {u64 id,base,callback,context;u32 size,count;} Table;
static u64 tables(Machine *m,const char *name)
{
    u64 a=A(0),b=A(1),c=A(2),slot=m->d.scratch+W_TABLES,p=GET(slot,8);
    int remove=IS("RtlDeleteFunctionTable"),direct=IS("RtlAddFunctionTable");
    if(!a || (!remove && !direct && ((a&3)!=3 || !U(2) || !w_image(m,A(3))))) return 0;
    if(direct && (!U(1) || U(1)>1000000 || !w_try_ptr(m,a,12ull*U(1),0))) return 0;
    if(!p && !remove){p=w_alloc(m,32*sizeof(Table));PUT(slot,8,p);}
    if(!p) return 0;
    Table *list=(Table *)M(p,32*sizeof(Table)),*free_slot=NULL;
    for(int j=0;j<32;j++){
        if(list[j].id==a){
            if(!remove) return 0;
            memset(list+j,0,sizeof(Table));return 1;
        }
        if(!list[j].id) free_slot=list+j;
    }
    if(!free_slot || remove) return 0;
    free_slot->id=a;free_slot->base=direct?c:b;
    if(direct) free_slot->count=U(1);
    else{free_slot->size=U(2);free_slot->callback=A(3);free_slot->context=A(4);}
    return 1;
}
static u64 dynamic_row(Machine *m,u64 pc,u64 *base)
{
    u64 p=GET(m->d.scratch+W_TABLES,8);
    if(!p) return 0;
    const Table *list=(const Table *)R(p,32*sizeof(Table));
    for(int j=0;j<32;j++){
        Table t=list[j];
        if(!t.id || pc<t.base) continue;
        u64 row=0,off=pc-t.base;
        if(t.callback && off<t.size) row=w_call(m,t.callback,pc,t.context,0,0);
        for(u32 i=0;i<t.count;i++){
            u64 at=t.id+12ull*i;
            if(off>=GET(at,4) && off<GET(at+4,4)){row=at;break;}
        }
        if(row && off>=GET(row,4) && off<GET(row+4,4)){*base=t.base;return row;}
    }
    return 0;
}

static u64 lookup(Machine *m,u64 pc,u64 *base)
{
    const WModule *p=w_image(m,pc);
    if(!p) return dynamic_row(m,pc,base);
    *base=m->base+p->offset;
    u32 lo=0,hi=p->nfunc;
    while(lo<hi){
        u32 mid=lo+(hi-lo)/2;
        u64 row=*base+p->pdata+12ull*mid;
        if(pc-*base<GET(row,4)) hi=mid;
        else if(pc-*base>=GET(row+4,4)) lo=mid+1;
        else return row;
    }
    return dynamic_row(m,pc,base);
}

/* Undo only operations whose prologue instructions have completed. */
static u64 unwind(Machine *m,u64 ctx,u64 pc,u64 base,u64 row,u32 mask,u64 *frame,u64 *data,u64 ptrs,u64 *primary)
{
    u64 sp=GET(SP(ctx),8),handler=0;
    *frame=sp;*data=0;
    for(u32 depth=0;row && depth<32;depth++){
        u64 info=base+GET(row+8,4),offset=pc-base-GET(row,4);
        u32 flags=(u32)GET(info,1)>>3,slots=(u32)GET(info+2,1),fp=(u32)GET(info+3,1);
        u64 tail=info+4+2ull*((slots+1)&~1u);
        int complete=depth || offset>=GET(info+1,1);
        if(fp && complete) *frame=GET(REG(ctx,fp&15),8)-(fp&240);
        for(u32 j=0;j<slots;){
            u64 at=info+4+2ull*j;
            u32 code=(u32)GET(at+1,1),op=code&15,reg=code>>4;
            u32 extra=op==1?(reg?2:1):op==4 || op==8?1:op==5 || op==9?2:0;
            j+=1+extra;
            if(j>slots){m->cpu.trap=1;return 0;}
            if(!complete && offset<GET(at,1)) continue;
            u64 arg=extra?GET(at+2,2*extra):0;
            if(op==0 || op==4 || op==5){
                u64 addr=sp+(op==4?8*arg:arg);
                PUT(REG(ctx,reg),8,GET(addr,8));
                if(ptrs) PUT(ptrs+128+8ull*reg,8,addr);
                if(!op) sp+=8;
            }else if(op==1) sp+=reg?arg:8*arg;
            else if(op==2) sp+=8ull*(reg+1);
            else if(op==3) *frame=sp=GET(REG(ctx,fp&15),8)-(fp&240);
            else if(op==8 || op==9){
                u64 addr=sp+(op==8?16*arg:arg);
                memcpy(M(XMM(ctx,reg),16),R(addr,16),16);
                if(ptrs) PUT(ptrs+8ull*reg,8,addr);
            }else if(op==10){
                if(reg) sp+=8;
                PUT(IP(ctx),8,GET(sp,8));PUT(SP(ctx),8,GET(sp+24,8));return 0;
            }else if(op!=6){m->cpu.trap=1;return 0;}
        }
        if(flags&4){
            if(depth==31){m->cpu.trap=1;return 0;}
            row=tail;continue;
        }
        if(primary) *primary=base+GET(row,4);
        if(complete && (flags&mask&3)){handler=base+GET(tail,4);*data=tail+4;}
        break;
    }
    PUT(IP(ctx),8,GET(sp,8));PUT(SP(ctx),8,sp+8);
    return handler;
}

static void transfer(Machine *m,u64 ctx,u64 pc,u64 value,u64 selector)
{
    for(u32 i=0;i<16;i++){
        m->cpu.r[i]=GET(REG(ctx,i),8);
        memcpy(&m->cpu.ymm[i],R(XMM(ctx,i),16),16);
    }
    m->cpu.rax=value;m->cpu.rdx=selector;m->cpu.rip=pc;
    longjmp(m->owner->jump,1);
}

/* MinGW omits LPStart, uses ULEB call sites and indirect pcrel sdata4 RTTI. */
static s64 leb(Machine *m,u64 *at,u64 end,int sign)
{
    u64 value=0;
    for(u32 shift=0;shift<35 && *at<end;shift+=7){
        u32 b=(u32)GET(*at,1);
        ++*at;value|=(u64)(b&127)<<shift;
        if(b<128){
            if(sign && (b&64)) value|=~0ull<<(shift+7);
            return (s64)value;
        }
    }
    *at=end;return -1;
}

static u64 landing(Machine *m,u64 start,u64 pc,u64 data,u64 type,u64 *selector)
{
    const WModule *p=w_image(m,data);
    if(!p || GET(data,1)!=255) return 0;
    u64 end=m->base+p->offset+p->length,enc=GET(data+1,1),at=data+2,tt=0;
    if(enc!=255){
        u64 off=(u64)leb(m,&at,end,0);
        if(off>end-at) return 0;
        tt=at+off;
    }
    if(at>=end || GET(at,1)!=1) return 0;
    at++;
    u64 bytes=(u64)leb(m,&at,end,0);
    if(bytes>end-at) return 0;
    u64 limit=at+bytes;
    while(at<limit){
        u64 begin=(u64)leb(m,&at,limit,0),len=(u64)leb(m,&at,limit,0);
        u64 pad=(u64)leb(m,&at,limit,0),action=(u64)leb(m,&at,limit,0);
        if(pc-start-begin>=len || !pad) continue;
        if(!action) return start+pad;
        int cleanup=0;
        u64 pos=limit+action-1;
        for(int j=0;j<64 && pos>=limit && pos<end;j++){
            s64 filter=leb(m,&pos,end,1);
            u64 next=pos;
            s64 delta=leb(m,&pos,end,1);
            if(!filter) cleanup=1;
            if(filter>0 && tt && (enc==0x9b || enc==0 || enc==3)){
                u64 size=enc?4:8;
                if((u64)filter>(tt-data)/size) return 0;
                u64 slot=tt-size*(u64)filter,target=GET(slot,(u32)size);
                if(target && enc==0x9b) target=GET(slot+(s32)target,8);
                if(!target || target==type){*selector=(u64)filter;return start+pad;}
            }
            if(!delta) break;
            pos=next+delta;
        }
        return cleanup?start+pad:0;
    }
    return 0;
}

#ifdef W64_FH4
u64 w_fh4(Machine *,u64,u64,u64,u64,u64,int);

static void cpp_walk(Machine *m,u64 ctx,u64 args)
{
    u64 next=ctx+CTXSIZE;
    if(U(2)!=4 || !args || GET(args,8)-0x19930520>2 || !GET(args+16,8)) return;
    for(int commit=0;commit<=1;commit++){
        capture(m,ctx);
        int found=0;
        for(u32 depth=0;depth<512;depth++){
            u64 pc=GET(IP(ctx),8),base=0,frame,data,start=0;
            if(!pc || GET(SP(ctx),8)>=GET(m->cpu.gs_base+8,8)) return;
            u64 row=lookup(m,pc-1,&base);
            memcpy(M(next,CTXSIZE),R(ctx,CTXSIZE),CTXSIZE);
            u64 handler=unwind(m,next,pc-1,base,row,3,&frame,&data,0,&start);
            if(m->cpu.trap || GET(SP(next),8)<=GET(SP(ctx),8)) return;
            if(handler){
                u64 dest=w_fh4(m,start,pc-1,data,frame,args,commit);
                if(dest==BAD64 || m->stopped) return;
                if(dest){
                    if(commit) transfer(m,ctx,dest,0,GET(REG(ctx,2),8));
                    found=1;break;
                }
            }
            memcpy(M(ctx,CTXSIZE),R(next,CTXSIZE),CTXSIZE);
        }
        if(!found) return;
    }
}
#endif

#include "guest_dispatch.h"
#include "jump64.h"

static void walk(Machine *m,u64 ctx,int direct,u64 output)
{
    u64 target=A(0),dest=A(1),value=A(3),type=0;
    u64 saved=m->cpu.gs_base+0x800;
#ifdef W64_FH4
    if(!direct && U(0)==0xe06d7363){cpp_walk(m,ctx,value);return;}
#endif
    /* MinGW _Unwind_Resume also uses RtlUnwindEx with a GCC exception
       record. Our walk already saved the caller of the cleanup pad. */
    u64 record=A(2);
    int resume=direct && !target && !dest && value && GET(saved,8)==value &&
        record && GET(record,4)==0x20474343 && GET(record+24,4)==4 && GET(record+32,8)==value;
    if(resume) direct=0;
    if(!direct){
        if(!resume){
            if((U(0)!=0x20474343 && U(0)!=0x22474343) || !record || !value) return;
            value=GET(value,8);
        }
        if(resume || (U(0)==0x22474343 && GET(saved,8)==value)){
            memcpy(M(ctx,CTXSIZE),R(saved+8,CTXSIZE),CTXSIZE);
        }
        /* GNU C++ primary exception header precedes _Unwind_Exception. */
        if(value && GET(value,8)==0x474e5543432b2b00ull) type=GET(value-80,8);
    }
    u64 next=ctx+CTXSIZE;
    for(u32 depth=0;depth<512;depth++){
        u64 pc=GET(IP(ctx),8),base=0,frame,data;
        if(!pc || GET(SP(ctx),8)>=GET(m->cpu.gs_base+8,8)) break;
        u64 row=lookup(m,pc-1,&base);
        memcpy(M(next,CTXSIZE),R(ctx,CTXSIZE),CTXSIZE);
        u64 start=0;
        u64 handler=unwind(m,next,pc-1,base,row,3,&frame,&data,0,&start);
        if(direct && frame==target){
            if(output) memcpy(M(output,CTXSIZE),R(ctx,CTXSIZE),CTXSIZE);
            if(record && GET(record,4)==0x80000026u && GET(record+24,4)>0){
                u64 buf=GET(record+32,8);
                if(!w_try_ptr(m,buf,256,0)) return;
                restore_jump(m,buf,value);longjmp(m->owner->jump,1);
            }
            transfer(m,ctx,dest,value,GET(REG(ctx,2),8));
        }
        if(handler && direct) cleanup_frame(m,start,pc-1,base,data,frame,dest);
        if(handler && !direct){
            u64 selector=0;
            u64 pad=landing(m,start,pc-1,data,type,&selector);
            if(pad){
                PUT(saved,8,selector?0:value);
                /* For a matched GNU primary exception the personality sets
                   adjustedPtr for __cxa_begin_catch. On Win64 the object
                   follows the 64-byte SEH _Unwind_Exception. */
                if(selector && type) PUT(value-8,8,value+64);
                if(!selector) memcpy(M(saved+8,CTXSIZE),R(next,CTXSIZE),CTXSIZE);
                transfer(m,ctx,pad,value,selector);
            }
        }
        if(GET(SP(next),8)<=GET(SP(ctx),8)) break;
        memcpy(M(ctx,CTXSIZE),R(next,CTXSIZE),CTXSIZE);
    }
}

u64 w_exception(Machine *m,const char *name)
{
    u64 a=A(0),b=A(1),base=0;
    if(IS("RtlCaptureStackBackTrace")) return backtrace64(m);
    if(strstr(name,"FunctionTable")) return tables(m,name);
    if(IS("RtlLookupFunctionEntry")){
        u64 row=lookup(m,a,&base);
        if(b) PUT(b,8,base);
        return row;
    }
    if(IS("RtlRestoreContext")){
        if(!w_try_ptr(m,a,CTXSIZE,0) || !GET(IP(a),8) || !GET(SP(a),8)){
            m->stopped=1;m->status=87;return 0;
        }
        restore_context(m,a);
        return m->cpu.rax;
    }
    if(IS("RtlCaptureContext")){capture(m,a);return 0;}
    if(IS("RtlVirtualUnwind")){
        u64 frame,data;
        u64 h=unwind(m,A(4),A(2),b,A(3),U(0),&frame,&data,A(7),NULL);
        if(A(5)) PUT(A(5),8,data);
        if(A(6)) PUT(A(6),8,frame);
        return h;
    }
    if(IS("AddVectoredExceptionHandler")) return vectored(m,1,a,b);
    if(IS("RemoveVectoredExceptionHandler")) return vectored(m,0,a,0);
    if(IS("RaiseException") || IS("RtlUnwindEx") || IS("RtlUnwind")){
        if(IS("RaiseException") && U(0)==0x406d1388) return 0;
        /* Only the synchronous walk owns a host jump buffer. A resumed
           cleanup uses the TEB copy of the next guest CONTEXT, even after F6. */
        WOwner owner;
        owner.previous=m->owner;m->owner=&owner;
        u64 ctx=w_alloc(m,2*CTXSIZE);
        if(!ctx){m->owner=owner.previous;m->stopped=1;m->status=3;return 0;}
        if(!setjmp(owner.jump)){
            capture(m,ctx);
            if(!m->d.veh || !IS("RaiseException") || !dispatch_veh(m,ctx,U(0),U(1),U(2),A(3))){
                walk(m,ctx,!IS("RaiseException"),IS("RtlUnwindEx")?A(4):0);
                m->stopped=1;m->status=3;
            }
        }
        m->owner=owner.previous;w_free(m,ctx);return m->cpu.rax;
    }
    return 0;
}
