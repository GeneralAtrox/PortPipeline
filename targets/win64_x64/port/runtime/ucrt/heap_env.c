/* The core owns every block. Aligned pointers retain the raw guest address
   immediately before the user bytes, as in core/extra.c. */
#include "ucrt.h"
#include <windows.h>

static u64 block_size(Machine *m,u64 ptr)
{
    if(ptr<HEAP64+16 || ptr>=m->d.brk || (ptr&15) ||
       !uc_range(m,ptr-16,16,0) || GET(ptr-8,8)!=BAD64) return 0;
    u64 size=GET(ptr-16,8);
    return size<=m->d.brk-ptr && !(size&15)?size:0;
}

void uc_heap_release(Machine *m,u64 ptr)
{
    if(block_size(m,ptr)) w_free(m,ptr);
    else uc_fail(m,EINVAL,0);
}

static u64 aligned(Machine *m,const char *name)
{
    int alloc=IS("_aligned_malloc"),resize=IS("_aligned_realloc");
    u64 old=alloc?0:A(0),raw=0,have=0;
    if(old){
        if(!uc_range(m,old-8,8,0)) return uc_fail(m,EINVAL,0);
        raw=GET(old-8,8);
        u64 bytes=block_size(m,raw);
        if(old<=raw || old-raw>bytes) return uc_fail(m,EINVAL,0);
        have=bytes-(old-raw);
    }
    if(IS("_aligned_free")){w_free(m,raw);return 0;}
    u64 align=resize?A(2):A(1),size=resize?A(1):A(0);
    if(!align || (align&(align-1)) || align>m->capacity)
        return uc_fail(m,EINVAL,IS("_aligned_msize")?BAD64:0);
    if(IS("_aligned_msize")){
        if(!old || A(2) || (old&(align-1))) return uc_fail(m,EINVAL,BAD64);
        return have;
    }
    if(resize && old && !size){w_free(m,raw);return 0;}
    if(align<8) align=8;
    if(size>m->capacity-align) return uc_fail(m,ENOMEM,0);
    u64 next=w_alloc(m,size+align);
    if(!next) return uc_fail(m,ENOMEM,0);
    u64 ptr=(next+align)&~(align-1);
    PUT(ptr-8,8,next);
    if(have>size) have=size;
    if(have) memcpy(M(ptr,have),R(old,have),have);
    w_free(m,raw);
    return ptr;
}

u64 uc_heap(Machine *m,const char *name)
{
    u64 a=A(0),b=A(1),bytes=a;
    if(!strncmp(name,"_aligned_",9)) return aligned(m,name);
    if(IS("_get_heap_handle")) return w_core(m,"GetProcessHeap");
    if(IS("_heapmin")) return 0; /* No host pages are trimmed. */
    if(IS("_heapchk")){
        for(u32 i=0;i<BINS64;i++){
            u64 p=m->d.bins[i],left=(m->d.top-HEAP64)/16;
            while(p){
                if(!left-- || p<HEAP64+16 || p>=m->d.brk || (p&15) ||
                   !uc_range(m,p-16,16,0) || GET(p-16,8)>m->d.brk-p) return (u32)-4;
                p=GET(p-8,8);
            }
        }
        return (u32)-2; /* _HEAPOK */
    }
    if(IS("_callnewh") || IS("_set_new_handler") || IS("_set_new_mode")){
        UCrt *s=uc_state(m);
        if(!s) return uc_fail(m,ENOMEM,0);
        if(IS("_set_new_handler")){u64 prev=s->new_handler;s->new_handler=a;return prev;}
        if(IS("_callnewh")) return s->new_handler?w_call(m,s->new_handler,a,0,0,0):0;
        if(a>1) return uc_fail(m,EINVAL,BAD64);
        u32 old=s->new_mode;s->new_mode=(u32)a;return old;
    }
    if(IS("_msize")){
        u64 size=block_size(m,a);
        return size?size:uc_fail(m,EINVAL,BAD64);
    }
    u64 old=IS("malloc") || IS("calloc")?0:a;
    if(old && !block_size(m,old)) return uc_fail(m,EINVAL,0);
    if(IS("calloc") || IS("_recalloc")){
        u64 count=IS("calloc")?a:b,size=IS("calloc")?b:A(2);
        if(size && count>m->capacity/size) return uc_fail(m,ENOMEM,0);
        bytes=count*size;
    }else if(IS("realloc")) bytes=b;
    if(IS("free") || (old && !bytes)){w_free(m,old);return 0;}
    u64 result=old?w_resize(m,old,bytes):w_alloc(m,bytes);
    return result?result:uc_fail(m,ENOMEM,0);
}

/* Rebuild both argv-style environment views from the Win32 UTF-16 block.
   The initial pair stays valid after SetEnvironmentVariable and _putenv. */
static int refresh(Machine *m,UCrt *s)
{
    if(s->env_vectors && s->env_block==m->d.env) return 1;
    const wchar_t *block=w_env_block(m);
    size_t count=0,bytes=0;
    for(const wchar_t *p=block;*p;p+=wcslen(p)+1){
        int n=WideCharToMultiByte(CP_UTF8,0,p,-1,NULL,0,NULL,NULL);
        if(!n) return 0;
        count++;bytes+=2*(wcslen(p)+1)+(u32)n;
    }
    u64 vec=w_alloc(m,16*(count+1)+bytes);
    if(!vec) return 0;
    u64 wide=vec+8*(count+1),out=wide+8*(count+1),last=out+bytes;
    size_t i=0;
    for(const wchar_t *p=block;*p;p+=wcslen(p)+1,i++){
        size_t n=2*(wcslen(p)+1);
        PUT(wide+8*i,8,out);memcpy(M(out,n),p,n);out+=n;
        int len=WideCharToMultiByte(CP_UTF8,0,p,-1,NULL,0,NULL,NULL);
        last-=(u32)len;PUT(vec+8*i,8,last);
        WideCharToMultiByte(CP_UTF8,0,p,-1,(char *)M(last,len),len,NULL,NULL);
    }
    if(!s->initial[0]){s->initial[0]=vec;s->initial[1]=wide;}
    if(s->env_vectors!=s->initial[0]) w_free(m,s->env_vectors);
    s->env_vectors=vec;s->wenviron=wide;s->env_block=m->d.env;
    PUT(m->d.scratch+24,8,vec);return 1;
}

/* Invalidate even if the allocator reuses a previous block address. */
void uc_env_changed(Machine *m)
{
    u64 table=GET(m->d.scratch+W_EXTRAS,8);
    if(!table || !GET(table+8*X_UCRT,8)) return;
    UCrt *s=uc_state(m);
    if(s && s->env_vectors){s->env_block=BAD64;refresh(m,s);}
}

static u64 update(Machine *m,UCrt *s,int wide,int separate)
{
    u64 a=A(0),b=A(1);
    if(!a || (separate && !b)) return uc_error(m,EINVAL);
    u64 key=wide?a:uc_widen(m,a),val=separate?(wide?b:uc_widen(m,b)):0,part=0;
    int ok=0;
    if(key && (!separate || val)){
        if(!separate){
            const wchar_t *text=w_wide(m,key),*eq=wcschr(text,'=');
            if(eq && eq!=text){
                size_t n=(size_t)(eq-text);
                part=w_alloc(m,2*n+2);
                if(part) memcpy(M(part,2*n),text,2*n);
                val=key+2*n+2;
            }
        }
        if(val && (separate || part)){
            m->cpu.rcx=separate?key:part;
            m->cpu.rdx=GET(val,2)?val:0;
            ok=!!w_startup(m,"SetEnvironmentVariableW");
            if(!ok && !m->cpu.rdx && GET(m->d.scratch+48,4)==ERROR_ENVVAR_NOT_FOUND) ok=1;
            m->cpu.rcx=a;m->cpu.rdx=b;
        }
    }
    if(!wide){w_free(m,key);if(separate) w_free(m,val);}
    w_free(m,part);
    if(!ok || !refresh(m,s)) return uc_fail(m,EINVAL,separate?EINVAL:BAD64);
    return 0;
}

u64 uc_environment(Machine *m,const char *name)
{
    UCrt *s=uc_state(m);
    if(!s || !refresh(m,s)) return uc_fail(m,ENOMEM,0);
    if(IS("__p__environ")) return m->d.scratch+24;
    if(IS("__p__wenviron")) return uc_address(m,&s->wenviron);
    if(IS("_get_initial_narrow_environment")) return s->initial[0];
    if(IS("_get_initial_wide_environment")) return s->initial[1];
    if(IS("_initialize_wide_environment") || IS("_initialize_narrow_environment")) return 0;
    int wide=name[0]=='_' && name[1]=='w',safe=strstr(name,"_s")!=NULL;
    if(strstr(name,"putenv")) return update(m,s,wide,safe);
    u64 key=A(safe?3:0),value=0;
    if(!key || (safe && (!A(0) || (!!A(1)!=!!A(2))))) return uc_fail(m,EINVAL,safe?EINVAL:0);
    u64 k=wide?key:uc_widen(m,key);
    if(!k) return uc_fail(m,EINVAL,safe?EINVAL:0);
    const wchar_t *q=w_wide(m,k);
    size_t n=wcslen(q);
    for(u64 i=0;GET(s->wenviron+i,8);i+=8){
        u64 ptr=GET(s->wenviron+i,8);
        const wchar_t *p=w_wide(m,ptr);
        if(wcscspn(p,L"=")==n && !_wcsnicmp(p,q,n)){
            value=wide?ptr+2*(n+1):GET(s->env_vectors+i,8)+strcspn(STR(GET(s->env_vectors+i,8)),"=")+1;
            break;
        }
    }
    if(!wide) w_free(m,k);
    if(!safe) return value;
    u64 count=value?(wide?wcslen(w_wide(m,value)):strlen(STR(value)))+1:0;
    PUT(A(0),8,count);
    if(!A(1)) return 0;
    u32 step=wide?2:1;
    PUT(A(1),step,0);
    if(count>A(2)) return uc_error(m,ERANGE);
    if(count) memmove(M(A(1),step*count),R(value,step*count),step*count);
    return 0;
}
