/* SHCreateMemStream. The object, its vtable tokens and its bytes are guest
   memory, so a rewind restores position and contents together. */
#include "w64.h"
#include "inert.h"

enum { REFS=8,POS=16,SIZE=24,ROOM=32,DATA=40,TABLE=64,NMETHOD=14 };
#define E_POINTER64 0x80004003u
#define E_SPACE64 0x80030070u

u64 w_stream(Machine *m,u64 bytes,u64 n)
{
    u64 a=w_alloc(m,TABLE+8*NMETHOD),data=w_alloc(m,n?n:1);
    if(!a || !data){w_free(m,a);w_free(m,data);return 0;}
    if(bytes && n) memcpy(M(data,n),R(bytes,n),n);
    PUT(a,8,a+TABLE);PUT(a+REFS,8,1);
    PUT(a+SIZE,8,bytes?n:0);PUT(a+ROOM,8,n);PUT(a+DATA,8,data);
    for(u32 k=0;k<NMETHOD;k++) PUT(a+TABLE+8*k,8,STREAMPROC+8*k);
    return a;
}

/* Unread bytes, for a codec that consumes the rest of the stream. */
const u8 *w_stream_rest(Machine *m,u64 a,u64 *n)
{
    if(!a || GET(a,8)!=a+TABLE || GET(a+TABLE,8)!=STREAMPROC) return NULL;
    u64 pos=GET(a+POS,8),size=GET(a+SIZE,8);
    *n=pos<size?size-pos:0;
    return *n?R(GET(a+DATA,8)+pos,*n):NULL;
}

static int reserve(Machine *m,u64 a,u64 n)
{
    u64 room=GET(a+ROOM,8);
    if(n<=room) return 1;
    if(n>m->capacity) return 0;
    if(n<2*room) n=2*room;
    u64 next=w_resize(m,GET(a+DATA,8),n);
    if(!next) return 0;
    PUT(a+DATA,8,next);PUT(a+ROOM,8,n);
    memset(M(next+room,n-room),0,n-room);
    return 1;
}

int w_stream_write(Machine *m,u64 a,const u8 *bytes,u64 n)
{
    u64 pos=GET(a+POS,8);
    if(n>m->capacity || pos>m->capacity || !reserve(m,a,pos+n)) return 0;
    if(n) memcpy(M(GET(a+DATA,8)+pos,n),bytes,n);
    PUT(a+POS,8,pos+n);
    if(pos+n>GET(a+SIZE,8)) PUT(a+SIZE,8,pos+n);
    return 1;
}

u64 w_stream_method(Machine *m,u32 k)
{
    if(k>=INERT64) return w_inert_method(m,k-INERT64);
    u64 a=A(0),b=A(1),size=GET(a+SIZE,8),pos=GET(a+POS,8);
    u32 n=U(2);
    switch(k){
    case 0:
        if(!A(2)) return E_POINTER64;
        PUT(a+REFS,8,GET(a+REFS,8)+1);PUT(A(2),8,a);return 0;
    case 1:
        PUT(a+REFS,8,GET(a+REFS,8)+1);return GET(a+REFS,8);
    case 2:{
        u64 left=GET(a+REFS,8)-1;
        PUT(a+REFS,8,left);
        if(!left){w_free(m,GET(a+DATA,8));w_free(m,a);}
        return left;
    }
    case 3:
        if(pos>=size) n=0;
        else if(n>size-pos) n=(u32)(size-pos);
        if(n) memcpy(M(b,n),R(GET(a+DATA,8)+pos,n),n);
        PUT(a+POS,8,pos+n);
        if(A(3)) PUT(A(3),4,n);
        return n==U(2)?0:1;
    case 4:{
        /* Growing the stream can move guest blocks, never the source bytes. */
        if(!w_stream_write(m,a,n?R(b,n):NULL,n)) return E_SPACE64;
        if(A(3)) PUT(A(3),4,n);
        return 0;
    }
    case 5:{
        s64 to=(s64)b+(n==1?(s64)pos:n==2?(s64)size:0);
        if(n>2 || to<0) return 0x80030019u;
        PUT(a+POS,8,to);
        if(A(3)) PUT(A(3),8,to);
        return 0;
    }
    case 6:
        if(!reserve(m,a,b)) return E_SPACE64;
        PUT(a+SIZE,8,b);return 0;
    case 8:case 9:return 0;
    case 12:
        if(!b) return E_POINTER64;
        memset(M(b,80),0,80);PUT(b+8,4,2);PUT(b+16,8,size);return 0;
    default:return 0x80004001u;
    }
}
