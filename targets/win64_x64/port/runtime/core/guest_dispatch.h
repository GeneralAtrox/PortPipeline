/* The ordered list is in guest RAM so removing handlers and rewinding
   changes neither callback identity nor priority. Never call a host VA. */
static u64 vectored(Machine *m,int add,u64 first,u64 fn)
{
    u64 link=0,node=m->d.veh;
    for(int i=0;node && i<64;i++){
        if(!w_try_ptr(m,node,16,0)) return 0;
        if(!add && node==first){
            if(link) PUT(link,8,GET(node,8));
            else m->d.veh=GET(node,8);
            w_free(m,node);return 1;
        }
        link=node;node=GET(node,8);
    }
    if(!add || node || !w_lookup_code(m->p,fn-m->base+m->p->base,0)) return 0;
    node=w_alloc(m,16);
    if(!node) return 0;
    PUT(node+8,8,fn);
    if(first || !link){PUT(node,8,m->d.veh);m->d.veh=node;}
    else PUT(link,8,node);
    return node;
}

static void restore_context(Machine *m,u64 ctx)
{
    for(u32 i=0;i<16;i++){
        m->cpu.r[i]=GET(REG(ctx,i),8);
        memcpy(&m->cpu.ymm[i],R(XMM(ctx,i),16),16);
    }
    m->cpu.flags=(u32)GET(ctx+68,4);m->cpu.rip=GET(IP(ctx),8);
    m->cpu.fp.mxcsr=(u32)GET(ctx+52,4)&65535;
}

static int dispatch_veh(Machine *m,u64 ctx,u32 code,u32 flags,u32 count,u64 args)
{
    u64 callbacks[64],node=m->d.veh;
    u32 n=0;
    if(count>15 || (count && !w_try_ptr(m,args,8ull*count,0))) return 0;
    while(node && n<64 && w_try_ptr(m,node,16,0)){
        callbacks[n++]=GET(node+8,8);node=GET(node,8);
    }
    u64 pointers=ctx+CTXSIZE,record=pointers+16;
    PUT(pointers,8,record);PUT(pointers+8,8,ctx);
    memset(M(record,152),0,152);
    PUT(record,4,code);PUT(record+4,4,flags);PUT(record+16,8,GET(IP(ctx),8));
    PUT(record+24,4,count);
    if(count) memcpy(M(record+32,count*8),R(args,count*8),count*8);
    for(u32 j=0;j<n && !m->stopped;j++){
        u64 fn=callbacks[j];
        if(!w_lookup_code(m->p,fn-m->base+m->p->base,0)) continue;
        if((u32)w_call(m,fn,pointers,0,0,0)!=0xffffffffu || (flags&1)) continue;
        restore_context(m,ctx);return 1;
    }
    return 0;
}

/* A C scope table consists of protected interval, filter/finally and
   continuation RVAs. Search has no side effects on the unwind stack. */
static u64 scope_table(Machine *m,u64 base,u64 data,u64 pc,u64 frame,u64 pointers,u64 target)
{
    u32 n=(u32)GET(data,4);
    const WModule *mod=w_image(m,data);
    if(!mod || n>=4096 || data-base+4+16ull*n>mod->length) return 0;
    for(u32 j=0;j<n;j++){
        u64 at=data+4+16ull*j,lo=base+GET(at,4),hi=base+GET(at+4,4);
        u64 filter=GET(at+8,4),dest=GET(at+12,4);
        if(pc<lo || pc>=hi || hi>base+mod->length) continue;
        if(filter>1 && !w_lookup_code(m->p,base+filter-m->base+m->p->base,0)) continue;
        if(!pointers){
            if(!dest && filter>1 && !(target>=lo && target<hi)) w_call(m,base+filter,1,frame,0,0);
        }else if(dest && filter && w_lookup_code(m->p,base+dest-m->base+m->p->base,0)){
            s32 decision=filter==1?1:(s32)w_call(m,base+filter,pointers,frame,0,0);
            if(decision<0) return BAD64;
            if(decision>0) return base+dest;
        }
    }
    return 0;
}

static void cleanup_frame(Machine *m,u64 start,u64 pc,u64 base,u64 data,u64 frame,u64 target)
{
    if(GET(data,4)<4096) scope_table(m,base,data,pc,frame,0,target);
#ifdef W64_FH4
    else w_fh4(m,start,pc,data,frame,0,2);
#else
    (void)start;
#endif
}

static void take_frame(Machine *m,u64 ctx,u64 pc,u64 value,u64 selector)
{
    restore_context(m,ctx);
    m->cpu.rip=pc;m->cpu.rax=value;m->cpu.rdx=selector;
}

/* A fault points at the failed instruction. Only parent return PCs need
   the -1 adjustment. Never run a termination handler during search. */
static int search_fault(Machine *m,u64 original)
{
    u64 pointers=original+CTXSIZE,record=pointers+16,ctx=original+2*CTXSIZE,next=ctx+CTXSIZE;
    u64 dest=0,selector=0;
    u32 match=512;
    for(int commit=0;commit<2;commit++){
        memcpy(M(ctx,CTXSIZE),R(original,CTXSIZE),CTXSIZE);
        for(u32 depth=0;depth<512;depth++){
            u64 pc=GET(IP(ctx),8),sp=GET(SP(ctx),8),base=0,frame,data,start=0;
            if(!pc || sp>=GET(m->cpu.gs_base+8,8) || !w_try_ptr(m,sp,8,0)) return 0;
            if(depth) --pc;
            u64 row=lookup(m,pc,&base);
            memcpy(M(next,CTXSIZE),R(ctx,CTXSIZE),CTXSIZE);
            u64 handler=unwind(m,next,pc,base,row,3,&frame,&data,0,&start);
            if(m->cpu.trap || GET(SP(next),8)<=sp) return 0;
            if(handler && w_image(m,data)){
                if(commit && depth<match) cleanup_frame(m,start,pc,base,data,frame,dest);
                else if(GET(data,4)>=4096 && GET(data,1)==255){
                    if(!commit) dest=landing(m,start,pc,data,0,&selector);
                    if(dest && commit){
                        /* The landing pad outlives the temporary dispatch record. */
                        u64 saved=m->cpu.gs_base+0x800,foreign=m->cpu.gs_base+0x1c00;
                        memcpy(M(foreign,152),R(record,152),152);
                        PUT(saved,8,selector?0:foreign);
                        if(!selector) memcpy(M(saved+8,CTXSIZE),R(next,CTXSIZE),CTXSIZE);
                        take_frame(m,ctx,dest,foreign,selector);return 1;
                    }
                }else if(GET(data,4)<4096){
                    if(!commit){
                        dest=scope_table(m,base,data,pc,frame,pointers,0);
                        if(dest==BAD64){restore_context(m,original);return 1;}
                    }else{
                        scope_table(m,base,data,pc,frame,0,dest);
                        take_frame(m,ctx,dest,GET(record,4),GET(REG(ctx,2),8));return 1;
                    }
                }
#ifdef W64_FH4
                else {
                    u64 result=w_fh4(m,start,pc,data,frame,0,commit);
                    if(result==BAD64) return 0;
                    if(commit && result){take_frame(m,ctx,result,0,GET(REG(ctx,2),8));return 1;}
                    dest=result;
                }
#endif
                if(!commit && dest){match=depth;break;}
            }
            if(m->stopped) return 0;
            memcpy(M(ctx,CTXSIZE),R(next,CTXSIZE),CTXSIZE);
        }
        if(match==512) return 0;
    }
    return 0;
}

void w_hardware(Machine *m,u32 code,u64 va,u32 access)
{
    u64 ctx=w_alloc(m,4*CTXSIZE);
    int handled=0;
    if(ctx){
        registers(m,ctx);
        u64 args=ctx+CTXSIZE+176;
        PUT(args,8,access);PUT(args+8,8,va);
        u32 count=(code==0xc0000005u || code==0x80000001u)?2:0;
        handled=dispatch_veh(m,ctx,code,0,count,args) || search_fault(m,ctx);
        w_free(m,ctx);
    }
    if(!handled){m->stopped=1;m->status=(int)code;}
}
