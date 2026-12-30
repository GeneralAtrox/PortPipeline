/* Event handles are manual-reset guest events. The socket ring is the sole
   producer of readiness, including the peer's half-close notification. */
#include "sockets.h"
#ifdef W64_SOCKET_EX

typedef struct Events {
    u64 handles[64];
    u32 serial;
} Events;
static u64 *event(Events *e,u64 h)
{
    for(u32 j=0;j<64;j++) if(e->handles[j]==h) return e->handles+j;
    return NULL;
}
static u64 poll_sockets(Machine *m,Net *n)
{
    u64 a=A(0);
    u32 size=U(1),timeout=U(2);
    if(!a || !size || size>65536) return fail(m,INVAL);
    Worker *job=m->working?m->d.jobs+m->working-1:NULL;
    u64 end=(s32)timeout<0?BAD64:(u64)m->d.ms+timeout;
    if(job && job->deadline){end=job->deadline;job->deadline=0;}
    for(;;){
        u32 ready=0;
        for(u32 j=0;j<size;j++){
            u64 p=a+16ull*j;
            Sock *s=find(n,GET(p,8));
            u32 mask=(u32)GET(p+8,2),bits=0;
            if(!s) bits=4;
            else{
                if(s->count || s->waiting || s->closed || s->eof) bits|=mask&0x100;
                if(s->closed || s->eof) bits|=2;
                if(!(s->disabled&2) && (s->type==DGRAM ||
                   (s->peer && !s->closed && n->sock[s->peer-1].count<BUFFER))) bits|=mask&0x10;
            }
            PUT(p+10,2,bits);ready+=bits!=0;
        }
        if(ready || m->d.ms>=end || m->stopped) return ready;
        if(job){job->deadline=end;m->yielded=3;return 0;}
        w_block(m);
    }
}
static u64 legacy_dns(Machine *m,Events *e,const char *name)
{
    Device *d=&m->d;
    if(IS("WSACancelAsyncRequest")){
        for(u32 i=0;i<d->pending;i++){
            Message *p=d->messages+i;
            if(p->w!=A(0) || (p->w>>32)!=0x5753) continue;
            memmove(p,p+1,sizeof(*p)*(--d->pending-i));return 0;
        }
        return fail(m,INVAL);
    }
    if(!A(0) || A(0)!=d->window || !A(2) || !A(3)){failed(m,INVAL);return 0;}
    if(d->pending==128) return failed(m,10055);
    u64 h=0x575300000000ull|++e->serial,p=A(3);
    u32 reply=11001u<<16;
    if(!_stricmp(STR(A(2)),"localhost")){
        reply=(10055u<<16)|72;
        if(U(4)>=72){
            memset(M(p,72),0,72);
            PUT(p,8,p+56);PUT(p+8,8,p+32);PUT(p+16,4,0x40002);PUT(p+24,8,p+40);
            PUT(p+40,8,p+68);memcpy(M(p+56,10),"localhost",10);PUT(p+68,4,0x0100007f);reply=72;
        }
    }
    Message *q=d->messages+d->pending++;
    q->msg=U(1);q->w=h;q->l=reply;q->ms=d->ms;return h;
}
u64 w_socket_ex(Machine *m,const char *name)
{
    Events *e=extension(m,X_SOCK,sizeof *e);
    if(!e) return fail(m,10055);
    u64 a=A(0),b=A(1),c=A(2);
    if(IS("WSAAsyncGetHostByName") || IS("WSACancelAsyncRequest")) return legacy_dns(m,e,name);
    if(IS("WSACreateEvent")){
        u64 *slot=event(e,0);
        if(!slot) return failed(m,10055);
        *slot=w_alloc(m,8);
        if(!*slot) return failed(m,10055);
        PUT(*slot+4,4,1);return *slot;
    }
    if(IS("WSAWaitForMultipleEvents")){
        if(!U(0) || U(0)>64 || !b) return fail(m,INVAL);
        for(u32 j=0;j<U(0);j++){
            u64 h=GET(b+8*j,8);
            if(!h || !event(e,h)) return fail(m,6);
        }
        return w_extra(m,"WaitForMultipleObjectsEx");
    }
    if(IS("WSASocketA")) return w_sockets(m,"socket");
    Net *n=net(m);
    if(!n) return fail(m,10055);
    if(IS("WSAPoll")) return poll_sockets(m,n);
    if(IS("WSASetEvent") || IS("WSAResetEvent") || IS("WSACloseEvent")){
        u64 *slot=event(e,a);
        if(!a || !slot) return failed(m,6);
        PUT(a,4,IS("WSASetEvent"));
        if(IS("WSACloseEvent")){
            for(u32 j=0;j<NSOCK;j++) if(n->sock[j].event==a) n->sock[j].event=0;
            *slot=0;w_free(m,a);
        }
        return 1;
    }
    Sock *s=find(n,a);
    if(!s) return fail(m,NOTSOCK);
    if(IS("shutdown")){
        if(U(1)>2) return fail(m,INVAL);
        if(!s->peer) return fail(m,NOTCONN);
        s->disabled|=U(1)+1;
        if(U(1) && !s->closed){
            Sock *peer=n->sock+s->peer-1;
            peer->eof=1;notify_socket(m,peer,32);
        }
        return 0;
    }
    if(b && !event(e,b)) return fail(m,6);
    if(IS("WSAEventSelect")){
        if((!b && U(2)) || (U(2)&~1023u)) return fail(m,INVAL);
        s->event=U(2)?b:0;s->mask=U(2);s->nonblock=1;s->events=0;
        if(s->count) notify_socket(m,s,1);
        if(s->waiting) notify_socket(m,s,8);
        if(s->closed || s->eof) notify_socket(m,s,32);
        else if(s->type==DGRAM || s->peer) notify_socket(m,s,2);
        return 0;
    }
    if(!c) return fail(m,10014);
    memset(M(c,44),0,44);PUT(c,4,s->events);s->events=0;
    if(b) PUT(b,4,0);
    return 0;
}
#endif
