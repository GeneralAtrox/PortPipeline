/* AMD64 _JUMP_BUFFER. Frame==0 is a direct return. A nonzero Frame
   requests termination handling up to the saved frame, as in RtlUnwindEx. */
static u64 backtrace64(Machine *m)
{
    u32 skip=U(0),count=U(1),used=0,hash=0;
    u64 out=A(2),sum=A(3);
    if(!count || count>65535 || !w_try_ptr(m,out,8ull*count,1) || (sum && !w_try_ptr(m,sum,4,1))) return 0;
    u64 ctx=w_alloc(m,CTXSIZE);
    if(!ctx) return 0;
    capture(m,ctx);
    for(u32 depth=0;depth<65535 && used<count;depth++){
        u64 pc=GET(IP(ctx),8),sp=GET(SP(ctx),8),base=0,frame,data;
        if(!pc || sp>GET(m->cpu.gs_base+8,8)) break;
        u64 row=lookup(m,pc-1,&base);
        if(!row && !w_image(m,pc-1)) break;
        if(depth>=skip){PUT(out+8ull*used,8,pc);hash+=(u32)pc;used++;}
        if(!w_try_ptr(m,sp,8,0) || sp==GET(m->cpu.gs_base+8,8)) break;
        unwind(m,ctx,pc-1,base,row,0,&frame,&data,0,NULL);
        if(m->cpu.trap || GET(SP(ctx),8)<=sp) break;
    }
    if(sum) PUT(sum,4,hash);
    w_free(m,ctx);
    return used;
}

static u64 restore_jump(Machine *m,u64 a,u64 result)
{
    X64Cpu *c=&m->cpu;
    c->rbx=GET(a+8,8);c->rsp=GET(a+16,8);c->rbp=GET(a+24,8);
    c->rsi=GET(a+32,8);c->rdi=GET(a+40,8);
    for(u32 j=12;j<16;j++) c->r[j]=GET(a+48+8ull*(j-12),8);
    c->rip=GET(a+80,8);
    c->fp.mxcsr=(u32)GET(a+88,4)&65535;c->fp.fcw=(u16)GET(a+92,2);
    for(u32 j=6;j<16;j++) memcpy(&c->ymm[j],R(a+96+16ull*(j-6),16),16);
    return c->rax=(u32)result?(u32)result:1;
}

u64 w_jump(Machine *m,const char *name)
{
    X64Cpu *c=&m->cpu;
    u64 a=A(0),value=A(1);
    int save=!IS("longjmp");
    if(!w_try_ptr(m,a,256,save)){m->stopped=1;m->status=87;return 0;}
    if(save){
        PUT(a,8,(IS("__intrinsic_setjmpex") || IS("_setjmp"))?value:0);
        PUT(a+8,8,c->rbx);PUT(a+16,8,c->rsp+8);PUT(a+24,8,c->rbp);
        PUT(a+32,8,c->rsi);PUT(a+40,8,c->rdi);
        for(u32 j=12;j<16;j++) PUT(a+48+8ull*(j-12),8,c->r[j]);
        PUT(a+80,8,GET(c->rsp,8));PUT(a+88,4,c->fp.mxcsr);PUT(a+92,2,c->fp.fcw);
        PUT(a+94,2,0);
        for(u32 j=6;j<16;j++) memcpy(M(a+96+16ull*(j-6),16),&c->ymm[j],16);
        return 0;
    }
    u64 frame=GET(a,8);
    if(frame){
        u64 ctx=w_alloc(m,CTXSIZE);
        if(!ctx){m->stopped=1;m->status=8;return 0;}
        capture(m,ctx);
        int found=0;
        for(u32 depth=0;depth<512;depth++){
            u64 pc=GET(IP(ctx),8),sp=GET(SP(ctx),8),base=0,est,data,start=0;
            if(!pc || sp>=GET(c->gs_base+8,8) || !w_try_ptr(m,sp,8,0)) break;
            u64 row=lookup(m,pc-1,&base);
            u64 handler=unwind(m,ctx,pc-1,base,row,3,&est,&data,0,&start);
            if(est==frame){found=1;break;}
            if(handler) cleanup_frame(m,start,pc-1,base,data,est,GET(a+80,8));
            if(m->stopped || c->trap || GET(SP(ctx),8)<=sp) break;
        }
        w_free(m,ctx);
        if(!found){m->stopped=1;m->status=87;return 0;}
    }
    return restore_jump(m,a,value);
}
