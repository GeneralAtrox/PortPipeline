/* Read a relocated PE32+ resource directory. */
static inline u64 w_resource_entry(Machine *m,u64 base,u32 length,u64 type,u64 id)
{
    if(length<256 || GET(base,2)!=0x5a4d) return 0;
    u64 pe=GET(base+60,4);
    if(pe>length-160 || GET(base+pe,4)!=0x4550) return 0;
    u64 rva=GET(base+pe+152,4),bytes=GET(base+pe+156,4);
    if(!rva || bytes<16 || rva+bytes>length) return 0;
    u64 root=base+rva,off=0;
    for(u32 depth=0;depth<3;depth++){
        if(off>bytes-16) return 0;
        u64 key=depth?id:type,dir=root+off;
        u32 n=(u32)(GET(dir+12,2)+GET(dir+14,2));
        if(!n || 8ull*n>bytes-off-16) return 0;
        u32 i=0;
        for(;i<n;i++){
            u64 row=dir+16+8*i,tag=GET(row,4);
            if(depth!=2 && tag!=key){
                if(!(tag>>31) || key<=65535) continue;
                u64 pos=tag&0x7fffffff;
                if(pos>bytes-2) return 0;
                size_t k=(size_t)GET(root+pos,2);
                const wchar_t *text=w_wide(m,key);
                if(k*2>bytes-pos-2 || wcslen(text)!=k ||
                   _wcsnicmp(text,(wchar_t *)R(root+pos+2,2*k),k)) continue;
            }
            u64 child=GET(row+4,4);
            if((child>>31)!=(depth<2)) return 0;
            off=child&0x7fffffff;break;
        }
        if(i==n) return 0;
    }
    return off<=bytes-16?root+off:0;
}
