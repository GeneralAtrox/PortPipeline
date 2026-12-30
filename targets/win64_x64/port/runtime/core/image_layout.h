/* The reservation preserves guest VAs. Only headers and section pages are backed.
   MEM_COMMIT supplies zero-initialized virtual tails without reading disk bytes. */
static int image_range(const WProgram *p,u32 r,u32 n)
{
    if((u64)r+n>p->length) return 0;
    if(!p->spans || !p->spans->length) return 1;
    u64 end=(u64)r+n;
    if(r<4096) r=4096;
    for(u32 i=0;r<end && i<p->nsec;i++){
        const WSection *s=p->sections+i;
        if(s->start<=r && r<s->end) r=s->end;
    }
    return r>=end;
}

static int read_image(Machine *m,const u8 *bytes,FILE *file)
{
    const WProgram *p=m->p;
    const WSpan flat[]={{0,p->length},{0,0}};
    int sparse=p->spans && p->spans->length;
    if(!VirtualAlloc(m->image,sparse?4096:p->length,MEM_COMMIT,PAGE_READWRITE)) return 0;
    if(sparse) for(u32 i=0;i<p->nsec;i++){
        const WSection *s=p->sections+i;
        if(s->end>s->start && !VirtualAlloc(m->image+s->start,s->end-s->start,
                                           MEM_COMMIT,PAGE_READWRITE)) return 0;
    }
    u64 last=0;
    for(const WSpan *span=sparse?p->spans:flat;span->length;span++){
        u32 n=span->length,r=span->start;
        if(r<last || !image_range(p,r,n)) return 0;
        last=(u64)r+n;
        if(file){
            if(fread(m->image+r,1,n,file)!=n) return 0;
        }else{
            if(!bytes) return 0;
            memcpy(m->image+r,bytes,n);
            bytes+=n;
        }
    }
    return !file || (fgetc(file)==EOF && !ferror(file));
}
