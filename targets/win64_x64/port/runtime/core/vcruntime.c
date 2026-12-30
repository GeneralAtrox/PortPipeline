/* AMD64 VCRUNTIME ABI. No host RTTI, CRT exceptions or language handlers. */
#include "space.h"
#include <wchar.h>

u64 w_fh4(Machine *,u64,u64,u64,u64,u64,int);
static u64 terminate_guest(Machine *m)
{
    m->stopped=1;m->status=3;return 0;
}
static u64 throw_guest(Machine *m,u64 object,u64 info)
{
    const WModule *p=w_image(m,info);
    if(!p || !object) return terminate_guest(m);
    u64 args=w_alloc(m,32);
    if(!args) return terminate_guest(m);
    PUT(args,8,0x19930520);PUT(args+8,8,object);PUT(args+16,8,info);
    PUT(args+24,8,m->base+p->offset);
    m->cpu.rcx=0xe06d7363;m->cpu.rdx=1;m->cpu.r8=4;m->cpu.r9=args;
    u64 result=w_exception(m,"RaiseException");
    w_free(m,args);return result;
}
static u64 frame_handler(Machine *m)
{
    /* The normal RaiseException walk owns search and commit. When called
       with a guest DISPATCHER_CONTEXT, use the same validated metadata. */
    u64 rec=A(0),frame=A(1),disp=A(3);
    if(!rec || !disp || GET(rec,4)!=0xe06d7363 || GET(rec+24,4)!=4) return 1;
    u64 pc=GET(disp,8),base=GET(disp+8,8),row=GET(disp+16,8),data=GET(disp+56,8);
    if(!row || !data || !pc) return 1;
    int commit=!!(GET(rec+4,4)&6);
    u64 dest=w_fh4(m,base+GET(row,4),pc-1,data,frame,rec+32,commit);
    if(commit && dest && dest!=BAD64 && A(2)){
        PUT(A(2)+248,8,dest);return 0;
    }
    return 1; /* ExceptionContinueSearch */
}
static int same_type(Machine *m,u64 a,u64 b)
{
    return a==b || (a && b && !strcmp(STR(a+16),STR(b+16)));
}
static u64 adjust(Machine *m,u64 object,u64 pmd)
{
    if(!object || !w_try_ptr(m,pmd,12,0)) return 0;
    s32 vb=(s32)GET(pmd+4,4);
    if(vb>=0){
        object+=vb;
        if(!w_try_ptr(m,object,8,0)) return 0;
        u64 entry=GET(object,8)+(s32)GET(pmd+8,4);
        if(!w_try_ptr(m,entry,4,0)) return 0;
        object+=(s32)GET(entry,4);
    }
    return object+(s32)GET(pmd,4);
}

static u64 rtti(Machine *m,int identify)
{
    u64 a=A(0);
    if(!a) return identify==1?terminate_guest(m):0;
    if(!w_try_ptr(m,a,8,0)) return 0;
    u64 vt=GET(a,8);
    if(vt<8 || !w_try_ptr(m,vt-8,8,0)) return 0;
    u64 col=GET(vt-8,8);
    const WModule *p=w_image(m,col);
    if(!p || !w_try_ptr(m,col,24,0) || GET(col,4)!=1) return 0;
    u64 base=m->base+p->offset;
    if(base+GET(col+20,4)!=col) return 0;
    if(identify==1) return base+GET(col+12,4);
    u64 top=a-GET(col+4,4),cd=GET(col+8,4);
    if(cd){
        if(cd>a || !w_try_ptr(m,a-cd,4,0)) return 0;
        top-=(s32)GET(a-cd,4);
    }
    if(identify==2) return w_try_ptr(m,top,1,0)?top:0;
    u64 hierarchy=base+GET(col+16,4),n=GET(hierarchy+8,4),array=GET(hierarchy+12,4);
    if(n>4096 || array+n*4>p->length) return 0;
    int source=0,ambiguous=0;
    u64 result=0;
    for(u32 j=0;j<n;j++){
        u64 desc=base+GET(base+array+4*j,4);
        if(desc-base+24>p->length) return 0;
        u64 type=base+GET(desc,4);
        u64 addr=adjust(m,top,desc+8);
        if(!addr) return 0;
        if(addr==a-(s32)U(1) && same_type(m,type,A(2))) source=1;
        if((GET(desc+20,4)&15) || !same_type(m,type,A(3))) continue;
        if(result && result!=addr) ambiguous=1;
        result=addr;
    }
    if(!source || ambiguous || !result) return U(4)?terminate_guest(m):0;
    return result;
}
/* Validate a complete UTF-16 span before invoking a CRT search. Avoid
   reading across an image section or protected arena page on a missing NUL. */
static const wchar_t *bounded(Machine *m,u64 addr)
{
    u64 limit=0,rva=addr-m->base;
    if(addr&1) return NULL;
    if(addr>=ARENA64 && addr<m->d.brk) limit=m->d.brk;
    else if(w_space_holds(m,addr)) limit=w_space_end(m,addr);
    else for(u32 i=0;i<m->p->nsec;i++){
        const WSection *s=m->p->sections+i;
        if(rva>=s->start && rva<s->end && (s->flags&0x40000000u)) limit=m->base+s->end;
    }
    if(!limit) return NULL;
    for(u64 p=addr;p<limit && limit-p>=2;){
        if(p-ARENA64<m->capacity && m->d.restricted && !w_permits(m,p-ARENA64,0)) break;
        u64 end=(p|4095)+1;
        if(end>limit) end=limit;
        size_t n=(size_t)((end-p)/2);
        if(wmemchr((const wchar_t *)R(p,2*n),0,n)) return (const wchar_t *)R(addr,end-addr);
        p=end;
    }
    return NULL;
}
u64 w_vcruntime(Machine *m,const char *name)
{
    if(!strncmp(name,"_o_",3)) name+=3;
    if(IS("__RTCastToVoid")) return rtti(m,2);
    /* No separate host exception stack, undecorator or type-info list. */
    if(IS("__AdjustPointer")) return adjust(m,A(0),A(1));
    if(IS("__processing_throw")) return m->cpu.gs_base+W_TEB_UNCAUGHT;
    if(IS("__uncaught_exception") || IS("__uncaught_exceptions")){
        u64 depth=GET(m->cpu.gs_base+W_TEB_UNCAUGHT,4);
        return IS("__uncaught_exception")?depth!=0:depth;
    }
    if(IS("__std_type_info_destroy_list") || IS("__unDName")) return 0;
    u64 a=A(0),b=A(1),slot=m->d.scratch+W_PURE;
    if(IS("wcschr") || IS("wcsrchr") || IS("wcsstr")){
        const wchar_t *s=bounded(m,a),*sub=IS("wcsstr")?bounded(m,b):NULL;
        if(!s || (!sub && IS("wcsstr"))) return 0;
        const wchar_t *p=sub?wcsstr(s,sub):IS("wcschr")?wcschr(s,(wchar_t)b):wcsrchr(s,(wchar_t)b);
        return p?a+2*(u64)(p-s):0;
    }
    if(IS("_CxxThrowException")) return throw_guest(m,a,b);
    if(IS("__CxxFrameHandler3") || IS("__CxxFrameHandler4")) return frame_handler(m);
    if(IS("__RTDynamicCast") || IS("__RTtypeid")) return rtti(m,IS("__RTtypeid"));
    if(IS("_set_purecall_handler")){u64 old=GET(slot,8);PUT(slot,8,a);return old;}
    if(IS("_purecall") || IS("__std_terminate")){
        if(IS("_purecall") && GET(slot,8)) w_call(m,GET(slot,8),0,0,0,0);
        return terminate_guest(m);
    }
    if(IS("__std_exception_copy")){
        u64 text=GET(a,8),own=GET(a+8,1);
        if(own && text){
            const char *s=STR(text);
            text=w_copy(m,s,strlen(s)+1);
        }
        PUT(b,8,text);PUT(b+8,1,own && text);return 0;
    }
    if(IS("__std_exception_destroy")){
        if(GET(a+8,1)) w_free(m,GET(a,8));
        PUT(a,8,0);PUT(a+8,1,0);return 0;
    }
    /* __std_type_info_data starts at the cached name, after the vptr. */
    if(IS("__std_type_info_compare")) return a==b?0:(u32)strcmp(STR(a+9),STR(b+9));
    if(IS("__std_type_info_name")){
        if(GET(a,8)) return GET(a,8);
        const char *s=STR(a+8);
        if(!strncmp(s,".?AV",4) || !strncmp(s,".?AU",4)){
            const char *end=strchr(s+4,'@');
            if(end && end[1]=='@'){
                const char *prefix=s[3]=='V'?"class ":"struct ";
                size_t len=strlen(prefix)+(size_t)(end-s-4);
                u64 text=w_alloc(m,len+1);
                if(text){
                    memcpy(M(text,len+1),prefix,strlen(prefix));
                    memcpy(M(text+strlen(prefix),len-strlen(prefix)),s+4,len-strlen(prefix));
                    PUT(a,8,text);return text;
                }
            }
        }
        return a+8;
    }
    return 0;
}
