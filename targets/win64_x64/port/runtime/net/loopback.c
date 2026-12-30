/* A network that exists only inside the guest. Sockets reach each other on
   127.0.0.1 and nothing else, as on a PC without a connection. All state is
   guest memory, so it rewinds, and no host socket is ever created. */
#include "sockets.h"

static u32 create(Net *n,u32 type)
{
    for(u32 i=0;i<NSOCK;i++) if(!n->sock[i].used){
        memset(n->sock+i,0,sizeof(Sock));
        n->sock[i].used=1;n->sock[i].type=type;return i+1;
    }
    return 0;
}
static u32 port(Net *n,u32 want)
{
    if(!want){
        if(n->next_port<49152 || n->next_port>65000) n->next_port=49152;
        return n->next_port++;
    }
    for(u32 i=0;i<NSOCK;i++) if(n->sock[i].used && n->sock[i].port==want) return 0;
    return want;
}
static void address(Machine *m,u64 out,u64 size,u32 value)
{
    if(!out) return;
    u32 cap=size?(u32)GET(size,4):16;
    u8 a[16]={2,0,(u8)(value>>8),(u8)value,127,0,0,1};
    memcpy(M(out,cap<16?cap:16),a,cap<16?cap:16);
    if(size) PUT(size,4,16);
}
/* A guest worker retries the import. The main thread lets the others run. */
static int blocked(Machine *m,const Sock *s)
{
    if(s->nonblock) return 0;
    if(m->working){m->yielded=3;return 0;}
    w_block(m);return !m->stopped;
}
static u64 connect_to(Machine *m,Net *n,Sock *s,u64 name)
{
    const u8 *a=R(name,8);
    u32 to=(u32)a[2]<<8|a[3];
    if(s->type==DGRAM) return 0;
    if(a[0]!=2 || a[4]!=127) return fail(m,UNREACH);
    for(u32 i=0;i<NSOCK;i++){
        Sock *l=n->sock+i;
        if(!l->used || !l->listening || l->port!=to || l->waiting==QUEUE) continue;
        u32 k=create(n,STREAM);
        if(!k) return fail(m,FULL);
        Sock *p=n->sock+k-1;
        s->data=w_alloc(m,BUFFER);p->data=w_alloc(m,BUFFER);
        if(!s->data || !p->data) return fail(m,FULL);
        if(!s->port) s->port=port(n,0);
        p->port=to;p->peer=(u32)(s-n->sock)+1;s->peer=k;
        l->queue[l->waiting++]=k;
        notify_socket(m,l,8);notify_socket(m,s,18);
        return 0;
    }
    return fail(m,REFUSED);
}
static u64 transfer(Machine *m,Net *n,Sock *s,int write)
{
    u64 a=A(1);
    u32 want=U(2),done=0;
    if(!s->peer) return fail(m,NOTCONN);
#ifdef W64_SOCKET_EX
    if(s->disabled&(write?2u:1u)) return fail(m,10058);
#endif
    Sock *from=write?n->sock+s->peer-1:s;
    for(;;){
#ifdef W64_SOCKET_EX
        if(!write && s->eof && !s->count) return 0;
#endif
        if(s->closed && (write || !from->count)) return write?fail(m,10054):0;
        u32 room=write?BUFFER-from->count:from->count;
        if(room || !want) break;
        if(!blocked(m,s)) return fail(m,WOULDBLOCK);
    }
    u8 *ring=M(from->data,BUFFER);
    while(done<want && (write?from->count<BUFFER:from->count>0)){
        if(write) ring[(from->head+from->count++)%BUFFER]=(u8)GET(a+done,1);
        else{PUT(a+done,1,ring[from->head]);from->head=(from->head+1)%BUFFER;from->count--;}
        done++;
    }
    if(write && done) notify_socket(m,from,1);
    if(!write && done && !s->closed && from->count+done==BUFFER) notify_socket(m,n->sock+s->peer-1,2);
    if(!write && from->count) notify_socket(m,s,1);
    return done;
}
static void shut(Machine *m,Net *n,Sock *s)
{
    if(s->peer && !s->closed){
        Sock *p=n->sock+s->peer-1;
        if(p->peer==(u32)(s-n->sock)+1){p->closed=1;notify_socket(m,p,32);}
    }
    w_free(m,s->data);memset(s,0,sizeof *s);
}
static u64 select_ready(Machine *m,Net *n)
{
    u32 total=0;
    for(u32 k=0;k<3;k++){
        u64 set=A(1+k),kept=0;
        if(!set) continue;
        u32 count=(u32)GET(set,4);
        for(u32 i=0;i<count && i<64;i++){
            u64 h=GET(set+8+8ull*i,8);
            Sock *s=find(n,h);
            if(!s) return fail(m,NOTSOCK);
            int ready=k==0?s->waiting || s->count || s->closed:
                      k==1?s->type==DGRAM || (s->peer && n->sock[s->peer-1].count<BUFFER):0;
            if(ready){PUT(set+8+8*kept,8,h);kept++;}
        }
        PUT(set,4,kept);total+=(u32)kept;
    }
    if(!total){
        u64 t=A(4),ms=t?GET(t,4)*1000+GET(t+4,4)/1000:10;
        if(ms) w_delay(m,ms>100?100:(u32)ms);
    }
    return total;
}

u64 w_sockets(Machine *m,const char *name)
{
    static const struct { u8 ordinal;const char *name; } table[]={
        {1,"accept"},{2,"bind"},{3,"closesocket"},{4,"connect"},{5,"getpeername"},{6,"getsockname"},
        {7,"getsockopt"},{10,"ioctlsocket"},{13,"listen"},{16,"recv"},{17,"recvfrom"},{18,"select"},
        {19,"send"},{20,"sendto"},{21,"setsockopt"},{22,"shutdown"},{23,"socket"},{151,"__WSAFDIsSet"}};
    u32 op=0;
    int ordinal=!strncmp(name,"ws2_32#",7)?atoi(name+7):0;
    for(u32 i=0;i<sizeof table/sizeof *table;i++)
        if(table[i].ordinal==ordinal || !strcmp(name,table[i].name)) op=table[i].ordinal;
    Net *n=net(m);
    if(IS("WSAConnect")) op=4;
    if(!op || !n) return fail(m,10050);
    u64 a=A(0),b=A(1),c=A(2);
    if(op==18) return select_ready(m,n);
    if(op==151){
        for(u32 i=0;b && i<GET(b,4) && i<64;i++) if(GET(b+8+8ull*i,8)==a) return 1;
        return 0;
    }
    if(op==23){
        if((U(0)!=2 && U(0)!=23) || (U(1)!=STREAM && U(1)!=DGRAM)) return fail(m,10047);
        u32 k=create(n,U(1));
        return k?BASE+4ull*(k-1):fail(m,FULL);
    }
    Sock *s=find(n,a);
    if(!s) return fail(m,NOTSOCK);
    switch(op){
    case 1:
        if(!s->listening) return fail(m,INVAL);
        while(!s->waiting) if(!blocked(m,s)) return fail(m,WOULDBLOCK);
        {
            u32 k=s->queue[0];
            memmove(s->queue,s->queue+1,4ull*--s->waiting);
            if(s->waiting) notify_socket(m,s,8);
            address(m,b,c,n->sock[n->sock[k-1].peer-1].port);
            return BASE+4ull*(k-1);
        }
    case 2:{
        const u8 *v=R(b,4);
        u32 p=port(n,(u32)v[2]<<8|v[3]);
        if(!p) return fail(m,INUSE);
        s->port=p;return 0;
    }
    case 3:shut(m,n,s);return 0;
    case 4:
        if(IS("WSAConnect")){
            if(U(2)<16 || !w_try_ptr(m,b,16,0)) return fail(m,10014);
            if(A(3) || A(4) || A(5) || A(6)) return fail(m,10045);
        }
        return connect_to(m,n,s,b);
    case 5:
        if(!s->peer) return fail(m,NOTCONN);
        address(m,b,c,n->sock[s->peer-1].port);return 0;
    case 6:address(m,b,c,s->port);return 0;
    case 7:
        if(A(3) && A(4) && GET(A(4),4)>=4) PUT(A(3),4,c==0x1001 || c==0x1002?BUFFER:0);
        return 0;
    case 10:
        if(U(1)==0x8004667e) s->nonblock=GET(c,4)!=0;
        else if(U(1)==0x4004667f) PUT(c,4,s->count);
        return 0;
    case 13:
        if(!s->port) s->port=port(n,0);
        s->listening=1;return 0;
    case 16:case 19:
        if((s32)c<0 || (U(2) && !w_try_ptr(m,b,U(2),op==16))) return fail(m,10014);
        return transfer(m,n,s,op==19);
    case 17:
        while(!m->stopped) if(!blocked(m,s)) break;
        return fail(m,WOULDBLOCK);
    case 20:return s->type==DGRAM?fail(m,UNREACH):transfer(m,n,s,1);
    case 22:if(s->peer && U(1)) n->sock[s->peer-1].closed=1;return 0;
    default:return 0;
    }
}
