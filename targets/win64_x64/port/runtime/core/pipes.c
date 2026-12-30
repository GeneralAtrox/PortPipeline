/* Private, bounded message channels. Only a guest CreateFileW can connect
   to a guest-created server. No native handles or host pipe namespace. */
#include "w64.h"
#include <windows.h>
enum { FIRST=0x59000000, CHANNELS=16, LIMIT=65536 };
typedef struct Mail {u64 data;u32 count,offset;} Mail;
typedef struct Pipe {
    wchar_t name[260];
    u32 live,mode,connected,waiting;
    Mail inbox[2];
    u64 over;
} Pipe;

static u64 fail(Machine *m,u32 error,u64 ret)
{
    PUT(m->d.scratch+48,4,error);return ret;
}
static u64 complete(Machine *m,u64 over,u32 bytes,u64 status)
{
    if(over){
        PUT(over,8,status);PUT(over+8,8,bytes);
        u64 event=GET(over+24,8)&~1ull;
        if(event>=ARENA64 && event<=m->d.brk-8) PUT(event,4,status!=0x103);
    }
    return status==0;
}
static u64 open_pipe(Machine *m,Pipe *list,const char *name)
{
    int wait=IS("WaitNamedPipeW"),create=IS("CreateNamedPipeW");
    const wchar_t *s=A(0)?w_wide(m,A(0)):L"";
    if(_wcsnicmp(s,L"\\\\.\\pipe\\",9) || !s[9] || wcslen(s)>=260)
        return fail(m,ERROR_INVALID_NAME,wait?0:BAD64);
    u32 slot=CHANNELS;
    for(u32 j=0;j<CHANNELS;j++){
        Pipe *p=list+j;
        if(!p->live){if(slot==CHANNELS) slot=j;continue;}
        if(_wcsicmp(p->name,s)) continue;
        if(create || p->connected || p->live!=1) return fail(m,ERROR_PIPE_BUSY,wait?0:BAD64);
        if(wait) return 1;
        if(U(4)!=OPEN_EXISTING) return fail(m,87,BAD64);
        p->live=3;p->connected=1;
        if(p->over){complete(m,p->over,0,0);p->over=0;}
        return FIRST+2*j+1;
    }
    if(!create) return fail(m,2,wait?0:BAD64);
    if(slot==CHANNELS || !U(3) || !(U(1)&3)) return fail(m,ERROR_PIPE_BUSY,BAD64);
    Pipe *p=list+slot;
    wcscpy(p->name,s);p->mode=U(2);p->live=1;
    return FIRST+2*slot;
}
static int send(Machine *m,Mail *box,u64 addr,u32 count)
{
    if(count>LIMIT || (count && !addr)) return 87;
    if(box->count) return ERROR_PIPE_BUSY;
    if(!box->data) box->data=w_alloc(m,LIMIT);
    if(!box->data) return 8;
    if(count) memmove(M(box->data,count),R(addr,count),count);
    box->count=count;box->offset=0;return 0;
}
static u64 receive(Machine *m,Pipe *p,u32 side,u64 out,u32 cap,u64 size,u64 over)
{
    Mail *box=p->inbox+side;
    if(size) PUT(size,4,0);
    if(!out && cap) return fail(m,87,0);
    if(!box->count) return fail(m,p->live==3?ERROR_NO_DATA:ERROR_BROKEN_PIPE,0);
    u32 n=box->count<cap?box->count:cap;
    if(n) memmove(M(out,n),R(box->data+box->offset,n),n);
    box->offset+=n;box->count-=n;
    if(size) PUT(size,4,n);
    complete(m,over,n,box->count?0x80000005:0);
    return box->count?fail(m,ERROR_MORE_DATA,0):1;
}
u64 w_pipes(Machine *m,const char *name)
{
    u64 root=m->d.scratch+W_PIPES,addr=GET(root,8),h=A(0),b=A(1),c=A(2),d=A(3);
    if(!addr && IS("CreateNamedPipeW")){
        addr=w_alloc(m,sizeof(Pipe)*CHANNELS);PUT(root,8,addr);
        if(!addr) return fail(m,8,BAD64);
    }
    Pipe *list=addr?(Pipe *)M(addr,sizeof(Pipe)*CHANNELS):NULL;
    if(IS("CreateNamedPipeW") || IS("WaitNamedPipeW") || IS("CreateFileW"))
        return list?open_pipe(m,list,name):fail(m,2,IS("CreateFileW")?BAD64:0);
    if(!list || h-FIRST>=2*CHANNELS) return fail(m,6,0);
    Pipe *p=list+(h-FIRST)/2;
    u32 side=U(0)&1,bit=1u<<side;
    if(!(p->live&bit)) return fail(m,6,0);
    if(IS("CloseHandle")){
        p->live&=~bit;
        if(!p->live){
            w_free(m,p->inbox[0].data);w_free(m,p->inbox[1].data);
            memset(p,0,sizeof *p);
        }
        return 1;
    }
    if(IS("GetNamedPipeHandleStateW")){
        if(b) PUT(b,4,p->mode&3);
        if(c) PUT(c,4,1);
        if(d) PUT(d,4,0);
        if(A(4)) PUT(A(4),4,0);
        if(A(5) && U(6)) PUT(A(5),2,0);
        return 1;
    }
    if(IS("ConnectNamedPipe")){
        if(side) return fail(m,6,0);
        if(p->live==3) return fail(m,ERROR_PIPE_CONNECTED,0);
        if(p->connected) return fail(m,ERROR_NO_DATA,0);
        if(b){p->over=b;complete(m,b,0,0x103);return fail(m,ERROR_IO_PENDING,0);}
        return fail(m,ERROR_PIPE_LISTENING,0);
    }
    if(IS("ReadFile")) return receive(m,p,side,b,U(2),d,A(4));
    if(p->live!=3) return fail(m,ERROR_PIPE_NOT_CONNECTED,0);
    int transact=IS("TransactNamedPipe");
    if(!transact || !(p->waiting&bit)){
        int err=send(m,p->inbox+(side^1),b,U(2));
        if(err) return fail(m,(u32)err,0);
        if(!transact){
            if(d) PUT(d,4,c);
            return complete(m,A(4),U(2),0);
        }
        p->waiting|=bit;
    }
    while(!p->inbox[side].count && p->live==3 && !(p->mode&PIPE_NOWAIT) && !m->stopped){
        if(m->working){m->yielded=3;return 0;}
        int busy=0;
        for(int j=0;j<WORKERS64;j++) if(m->d.jobs[j].handle) busy=1;
        if(!busy) break;
        w_block(m);
    }
    p->waiting&=~bit;
    return receive(m,p,side,d,U(4),A(5),A(6));
}
