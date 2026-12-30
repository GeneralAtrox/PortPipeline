/* Synchronous guest MSVC C++ exceptions. Metadata and object pointers are
   guest addresses. Search first, then run destructors only up to the match. */
#include "w64.h"

typedef struct Cursor { u64 at,end; int bad; } Cursor;
typedef struct Catch {
    u64 fn,cont[2],src,dst,copy;
    u32 count,bytes,low;
    int ref;
} Catch;

static u32 take(Machine *m,Cursor *c,u32 n)
{
    if(c->bad || c->at>=c->end || n>c->end-c->at){c->bad=1;return 0;}
    u32 v=(u32)GET(c->at,n);
    c->at+=n;return v;
}

static u32 number(Machine *m,Cursor *c)
{
    u32 v=take(m,c,1),n=1;
    while(n<=4 && (v&(1u<<(n-1)))) n++;
    if(n==5) return take(m,c,4);
    for(u32 j=1;j<n;j++) v|=take(m,c,1)<<(8*j);
    return v>>n;
}

static u32 count(Machine *m,Cursor *c)
{
    u32 n=number(m,c);
    if(n>65536){c->bad=1;return 0;}
    return n;
}

static int matches(Machine *m,u64 args,u64 type,Catch *h)
{
    if(!type) return 1;
    if(!args) return 0;
    u64 obj=GET(args+8,8),info=GET(args+16,8),base=GET(args+24,8);
    if(!obj || !info || !w_image(m,info) || !w_image(m,base)) return 0;
    u64 types=base+GET(info+12,4),n=GET(types,4);
    if(n>1024) return 0;
    for(u32 j=0;j<n;j++){
        u64 ct=base+GET(types+4+4ull*j,4),td=base+GET(ct+4,4);
        if(type!=td && strcmp(STR(type+16),STR(td+16))) continue;
        /* PMD with a virtual base requires vbtable adjustment. */
        if((s32)GET(ct+12,4)!=-1 || (!h->ref && (GET(ct,4)&2))) continue;
        h->src=obj+(s32)GET(ct+8,4);
        h->bytes=(u32)GET(ct+20,4);
        u64 copy=GET(ct+24,4);
        if(copy) h->copy=base+copy;
        return 1;
    }
    return 0;
}

static int find_catch(Machine *m,Cursor t,u64 base,u64 start,u64 args,u64 frame,u32 state,Catch *out)
{
    u32 n=count(m,&t);
    for(u32 i=0;i<n && !t.bad;i++){
        u32 low=number(m,&t),high=number(m,&t);
        number(m,&t);
        Cursor a={base+take(m,&t,4),t.end,0};
        if(state<low || state>high) continue;
        u32 k=count(m,&a);
        for(u32 j=0;j<k && !a.bad;j++){
            Catch h={0};
            u32 flags=take(m,&a,1);
            if(flags>=48) return -1;
            h.low=low;h.count=flags>>4;
            if(flags&1) h.ref=(number(m,&a)&8)!=0;
            u64 type=(flags&2)?take(m,&a,4):0;
            if(flags&4) h.dst=frame+number(m,&a);
            h.fn=base+take(m,&a,4);
            for(u32 r=0;r<h.count;r++)
                h.cont[r]=(flags&8)?base+take(m,&a,4):start+number(m,&a);
            if(!a.bad && matches(m,args,type?base+type:0,&h)){*out=h;return 1;}
        }
        if(a.bad) return -1;
    }
    return t.bad?-1:0;
}

/* The cleanup runs before entering the catch. Nested throws on the same
   guest thread must see the previous number of in-flight exceptions. */
static void run_cleanup(Machine *m,u64 fn,u64 obj,u64 frame)
{
    u64 slot=m->cpu.gs_base+W_TEB_UNCAUGHT,depth=GET(slot,4);
    PUT(slot,4,depth+1);
    w_call(m,fn,obj,frame,0,0);
    PUT(slot,4,depth);
}

/* nextOffset is a backwards byte displacement, not a state index. */
static int cleanup(Machine *m,Cursor u,u64 base,u64 frame,u32 state,u32 low)
{
    u32 n=count(m,&u);
    if(state>=n) return 0;
    u64 first=u.at,limit=first,at=first;
    for(u32 j=0;j<=state;j++){
        at=u.at;
        if(j==low) limit=at;
        u32 mode=number(m,&u)&3;
        if(mode) take(m,&u,4);
        if(mode==1 || mode==2) number(m,&u);
    }
    while(at>=limit){
        u.at=at;
        u32 word=number(m,&u),mode=word&3,back=word>>2;
        u64 fn=mode?base+take(m,&u,4):0,obj=0;
        if(mode==1 || mode==2) obj=frame+number(m,&u);
        if(u.bad || !back || back>at-first+1) return 0;
        if(mode==2) obj=GET(obj,8);
        if(mode) run_cleanup(m,fn,obj,frame);
        if(m->stopped) return 0;
        at-=back;
    }
    return 1;
}

static u64 handle(Machine *m,const WModule *p,u64 frame,u64 args,Catch h)
{
    if(h.dst && h.src){
        if(h.ref) PUT(h.dst,8,h.src);
        else if(h.copy) w_call(m,h.copy,h.dst,h.src,1,0);
        else if(h.bytes) memmove(M(h.dst,h.bytes),R(h.src,h.bytes),h.bytes);
    }
    u64 result=w_call(m,h.fn,0,frame,0,0);
    u64 dest=h.count?(result<h.count?h.cont[result]:0):result;
    if(!dest || w_image(m,dest)!=p) return BAD64;
    if(!args) return dest;
    u64 info=GET(args+16,8),destroy=GET(info+4,4);
    if(destroy) w_call(m,GET(args+24,8)+destroy,GET(args+8,8),0,0,0);
    return dest;
}

/* Fixed-width AMD64 FuncInfo. IP-to-state entries are relative to the
   image base. UnwindMap entries name the previous state and a funclet. */
static u64 fh3(Machine *m,const WModule *p,u64 pc,u64 data,u64 frame,u64 args,int commit)
{
    u64 base=m->base+p->offset,info=base+GET(data,4);
    u64 states=GET(info+4,4),uw=base+GET(info+8,4);
    u64 tries=GET(info+12,4),blocks=base+GET(info+16,4);
    u64 count_ip=GET(info+20,4),ip=GET(info+24,4);
    if(count_ip>65536 || ip+count_ip*8>p->length) return BAD64;
    s32 state=-1,limit=0;
    for(u32 j=0;j<count_ip;j++){
        u64 row=base+ip+8*j;
        if(GET(row,4)>pc-base) break;
        state=(s32)GET(row+4,4);
    }
    if(state<0) return 0;
    if((u32)state>=states) return BAD64;
    Catch h={0};
    for(u32 j=0;j<tries && !h.fn;j++){
        u64 row=blocks+20*j;
        if(state<(s32)GET(row,4) || state>(s32)GET(row+4,4)) continue;
        u64 handlers=base+GET(row+16,4);
        for(u32 i=0;i<GET(row+12,4);i++){
            u64 at=handlers+20*i,type=GET(at+4,4),disp=GET(at+8,4);
            h.ref=!!(GET(at,4)&8);
            if(!matches(m,args,type?base+type:0,&h)) continue;
            h.fn=base+GET(at+12,4);h.dst=disp?frame+(s32)disp:0;
            limit=(s32)GET(row,4);break;
        }
    }
    if(!commit) return h.fn!=0;
    if(commit==2){h.fn=0;limit=0;}
    while(state>=limit && state>=0){
        u64 at=uw+8ull*(u32)state,action=GET(at+4,4);
        s32 prev=(s32)GET(at,4);
        if(prev>=state) return BAD64;
        if(action) run_cleanup(m,base+action,0,frame);
        if(m->stopped) return BAD64;
        state=prev;
    }
    return h.fn?handle(m,p,frame,args,h):0;
}
static int known(const WModule *p,u32 offset)
{
    u32 lo=0,hi=p->nfh;
    while(lo<hi){
        u32 mid=(lo+hi)/2;
        if(p->fh[mid]<offset) lo=mid+1;else hi=mid;
    }
    return lo<p->nfh && p->fh[lo]==offset;
}

u64 w_fh4(Machine *m,u64 start,u64 pc,u64 data,u64 frame,u64 args,int commit)
{
    const WModule *p=w_image(m,data);
    if(!p) return 0;
    u64 base=m->base+p->offset,end=base+p->length;
    u32 offset=(u32)(data-base);
    if(!known(p,offset)){
        if(known(p,offset|0x80000000u)) return fh3(m,p,pc,data,frame,args,commit);
        return 0;
    }
    Cursor c={base+GET(data,4),end,0};
    u32 flags=take(m,&c,1);
    if(!args && commit!=2 && (flags&32)) return 0; /* /EHs excludes asynchronous faults. */
    if(flags&4) number(m,&c);
    u32 uw=flags&8?take(m,&c,4):0,tries=flags&16?take(m,&c,4):0;
    u32 ip=take(m,&c,4);
    if(c.bad || (flags&1)) return BAD64;
    if(flags&2){
        Cursor sep={base+ip,end,0};
        u32 n=count(m,&sep);
        ip=0;
        for(u32 i=0;i<n;i++){
            u64 part=base+take(m,&sep,4);
            u32 map=take(m,&sep,4);
            if(part==start) ip=map;
        }
        if(sep.bad) return BAD64;
    }
    if(!ip) return 0;
    Cursor map={base+ip,end,0};
    u32 n=count(m,&map),state=0;
    u64 pos=start;
    for(u32 i=0;i<n;i++){
        pos+=number(m,&map);
        if(pos>pc) break;
        state=number(m,&map);
    }
    if(map.bad) return BAD64;
    if(!state) return flags&64?BAD64:0;
    Catch h={0};
    Cursor t={base+tries,end,0},u={base+uw,end,0};
    int found=tries?find_catch(m,t,base,start,args,frame,state-1,&h):0;
    if(found<0 || (!found && (flags&64))) return BAD64;
    if(!commit) return (u64)found;
    if(commit==2){found=0;h.low=0;}
    if(uw && !cleanup(m,u,base,frame,state-1,h.low)) return BAD64;
    if(!found) return 0;
    return handle(m,p,frame,args,h);
}
