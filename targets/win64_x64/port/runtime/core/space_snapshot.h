/* V5 far space: sorted reservations, protection runs, then committed
   payloads in address order. Reindex only when the mapping changes. */
u64 w_space_bytes(VSpace *v)
{
    if(!v) return 0;
    if(!v->mapped){
        v->nruns=0;
        for(u32 i=0;i<v->count;i++){
            SpaceRegion r=v->list[i];
            for(u64 a=r.base;a<r.base+r.size;){
                const u8 *p=v->page+((a-VSPACE64)>>12);
                u64 n=run(p,(r.base+r.size-a)>>12)<<12;
                if(v->nruns==v->allocated){
                    u64 cap=v->allocated?2*v->allocated:32;
                    SpaceRun *list=realloc(v->runs,cap*sizeof *list);
                    if(!list) return UINT64_MAX;
                    v->runs=list;v->allocated=cap;
                }
                v->runs[v->nruns++]=(SpaceRun){a,n,*p};
                a+=n;
            }
        }
        v->mapped=1;v->revision++;
    }
    return 16+sizeof(SpaceRegion)*v->count+sizeof(SpaceRun)*v->nruns+v->committed;
}

/* Validate every extent before releasing driver heaps. The enclosing
   block need not be naturally aligned. */
int w_space_validate(VSpace *v,const u8 *buf,u64 size)
{
    if(!v) return !size;
    if(size<16) return 0;
    u64 count,nruns;
    memcpy(&count,buf,8);memcpy(&nruns,buf+8,8);
    if(count>SPACE_REGIONS || nruns>v->size>>12) return 0;
    u64 metadata=16+count*sizeof(SpaceRegion)+nruns*sizeof(SpaceRun);
    if(metadata>size) return 0;
    const u8 *runs=buf+16+count*sizeof(SpaceRegion);
    u64 next=VSPACE64,index=0,total=metadata;
    for(u64 i=0;i<count;i++){
        SpaceRegion r;
        memcpy(&r,buf+16+i*sizeof r,sizeof r);
        u64 limit=r.shared?v->size:own(v);
        if(r.base<next || (r.base&65535) || !r.size || (r.size&4095) ||
           r.size>limit || r.base-VSPACE64>limit-r.size || !host_flags(r.initial) ||
           r.shared>1 || (r.shared && (r.base<VSPACE64+own(v) || (r.size&65535) ||
                                        r.initial!=PAGE_READWRITE))) return 0;
        next=r.base+r.size;
        for(u64 a=r.base;a<next;){
            SpaceRun part;
            if(index>=nruns) return 0;
            memcpy(&part,runs+index++*sizeof part,sizeof part);
            if(part.start!=a || !part.size || (part.size&4095) || part.size>next-a ||
               (r.shared && part.protection!=PAGE_READWRITE)) return 0;
            if(part.protection!=PAGE_RESERVED64){
                if(part.protection>255 || !host_flags((u32)part.protection) || part.size>size-total) return 0;
                total+=part.size;
            }
            a+=part.size;
        }
    }
    return index==nruns && total==size;
}

int w_space_restore(VSpace *v,const u8 *buf,u64 size)
{
    if(!v) return !size;
    u64 count,nruns;
    memcpy(&count,buf,8);memcpy(&nruns,buf+8,8);
    const u8 *runs=buf+16+count*sizeof(SpaceRegion);
    const u8 *data=runs+nruns*sizeof(SpaceRun);
    v->mapped=0;
    for(u32 i=0;i<v->count;i++){
        SpaceRegion r=v->list[i];
        if(!VirtualFree(v->ram+(r.base-VSPACE64),r.shared?0:r.size,
                        r.shared?MEM_RELEASE:MEM_DECOMMIT)) return 0;
        memset(v->page+((r.base-VSPACE64)>>12),0,r.size>>12);
    }
    v->count=0;v->committed=0;
    for(u64 i=0;i<count;i++){
        SpaceRegion r;
        memcpy(&r,buf+16+i*sizeof r,sizeof r);
        if(r.shared && !VirtualAlloc(v->ram+(r.base-VSPACE64),r.size,
                MEM_RESERVE|MEM_COMMIT|MEM_WRITE_WATCH,PAGE_READWRITE)) return 0;
        v->list[v->count++]=r;
    }
    for(u64 j=0;j<nruns;j++){
        SpaceRun part;
        memcpy(&part,runs+j*sizeof part,sizeof part);
        u64 off=part.start-VSPACE64;
        u8 *p=v->ram+off;
        memset(v->page+(off>>12),(int)part.protection,part.size>>12);
        if(part.protection==PAGE_RESERVED64) continue;
        if(off<own(v) && !VirtualAlloc(p,part.size,MEM_COMMIT,PAGE_READWRITE)) return 0;
        /* New commits are zero-filled. Leave sparse zero pages untouched. */
        static const u8 zero[65536]={0};
        for(u64 k=0;k<part.size;k+=sizeof zero){
            u64 n=min(part.size-k,sizeof zero);
            if(memcmp(data+k,zero,n)){
                memcpy(p+k,data+k,n);
                v->exposed[(off+k)>>20]=v->exposed[(off+k+n-1)>>20]=1;
            }
        }
        data+=part.size;v->committed+=part.size;
        DWORD old,prot=host_flags((u32)part.protection);
        if(prot!=PAGE_READWRITE && !VirtualProtect(p,part.size,prot,&old)) return 0;
    }
    return 1;
}
