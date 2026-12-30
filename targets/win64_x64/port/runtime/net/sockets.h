#pragma once
#include "extensions.h"
enum { NSOCK=64,QUEUE=8,BUFFER=65536,STREAM=1,DGRAM=2,BASE=0x100,FAIL=-1 };
enum { WOULDBLOCK=10035,NOTSOCK=10038,INUSE=10048,UNREACH=10051,NOTCONN=10057,REFUSED=10061,INVAL=10022,FULL=10024 };
typedef struct Sock {
    u32 used,type,port,listening,nonblock,peer,closed,head,count,waiting;
    u32 queue[QUEUE];
    u64 data;
#ifdef W64_SOCKET_EX
    u64 event;
    u32 mask,events,disabled,eof;
#endif
} Sock;
typedef struct Net { Sock sock[NSOCK];u32 next_port; } Net;

static inline Net *net(Machine *m)
{
    if(!m->d.net) m->d.net=w_alloc(m,sizeof(Net));
    return m->d.net?(Net *)M(m->d.net,sizeof(Net)):NULL;
}
static inline u64 fail(Machine *m,u32 code){PUT(m->d.scratch+48,4,code);return BAD64;}
static inline Sock *find(Net *n,u64 s)
{
    u64 i=(s-BASE)/4;
    return s>=BASE && !(s&3) && i<NSOCK && n->sock[i].used?n->sock+i:NULL;
}

#ifdef W64_SOCKET_EX
static inline void notify_socket(Machine *m,Sock *s,u32 events)
{
    if(s->event && (events&s->mask)){
        s->events|=events&s->mask;
        PUT(s->event,4,1);
    }
}
#else
#define notify_socket(m,s,events) ((void)0)
#endif
