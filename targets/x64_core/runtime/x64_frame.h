/* Register frames. A translated part copies the guest registers it names into
   a local X64Cpu that never escapes, so the host compiler can keep them in
   host registers across labels and stores. The target promises that nothing
   observes guest registers inside a part: no tick, no custom mapper. */
#ifndef X64_FRAME_H
#define X64_FRAME_H

typedef struct X64View {
    X64Cpu *cpu;
    u8 *dirty,*image;
    u64 host;
} X64View;

/* A part may end in a tail call to the next one. No caller of a part keeps a
   host register, so only the dispatcher saves them. The target decides whether
   X64_NEXT may continue at a known part, or at the guest RIP when it has none. */
#ifdef __clang__
#define X64_PART __attribute__((preserve_none)) void
#else
#define X64_PART void
#endif
typedef X64_PART X64Fn(X64Cpu *);

/* The target maps guest memory so that a host address is the guest address plus
   one constant. Host page protection replaces the checks of the canonical map.
   A target with write tracking marks heap writes in X64_VIEW_PTR. Its tracked
   blocks never hold a guest stack, so stack slots use X64_STACK_PTR. */
#ifndef X64_VIEW_PTR
#define X64_VIEW_PTR(v,a,n,wr) ((u8 *)((v)->host+(a)))
#endif
#ifndef X64_STACK_PTR
#define X64_STACK_PTR X64_VIEW_PTR
#endif

static __forceinline u64 xhost_read(const u8 *p,u32 n)
{
    if(n==4){u32 v;memcpy(&v,p,4);return v;}
    if(n==2){u16 v;memcpy(&v,p,2);return v;}
    if(n==1) return *p;
    u64 v;
    memcpy(&v,p,8);
    return v;
}
static __forceinline void xhost_write(u8 *p,u32 n,u64 v)
{
    if(n==4){u32 x=(u32)v;memcpy(p,&x,4);}
    else if(n==2){u16 x=(u16)v;memcpy(p,&x,2);}
    else if(n==1) *p=(u8)v;
    else memcpy(p,&v,8);
}
static __forceinline u64 xv_read(const X64View *v,u64 a,u32 n)
{
    return xhost_read(X64_VIEW_PTR(v,a,n,0),n);
}
static __forceinline void xv_write(const X64View *v,u64 a,u32 n,u64 x)
{
    xhost_write(X64_VIEW_PTR(v,a,n,1),n,x);
}
static __forceinline void xv_push(const X64View *v,X64Cpu *c,u64 x,u32 n)
{
    c->rsp-=n;
    xhost_write(X64_STACK_PTR(v,c->rsp,n,1),n,x);
}
static __forceinline u64 xv_pop(const X64View *v,X64Cpu *c,u32 n)
{
    u64 x=xv_read(v,c->rsp,n);
    c->rsp+=n;
    return x;
}
/* Frames keep flags and the accumulator local, but memory is shared. */
static __forceinline u64 xv_locked(const X64View *v,X64Cpu *c,u32 op,u32 w,u64 a,u64 b)
{
    return xlocked_ptr(c,op,w,X64_VIEW_PTR(v,a,w/8,1),b);
}

/* A fully masked part can accumulate status in hardware. Unmasked
   instructions manage their own MXCSR and fault boundary in XFP. */
static __forceinline u32 xmx_enter(const X64Cpu *cpu)
{
    u32 old=_mm_getcsr(),guest=cpu->fp.mxcsr;
    if(XFP_MASKED(guest) && guest!=old) _mm_setcsr(guest);
    return old;
}
static __forceinline void xmx_leave(X64Cpu *cpu,u32 old)
{
    u32 now=_mm_getcsr();
    if(XFP_MASKED(cpu->fp.mxcsr)) cpu->fp.mxcsr|=now&63u;
    if(now!=old) _mm_setcsr(old);
}
#endif
