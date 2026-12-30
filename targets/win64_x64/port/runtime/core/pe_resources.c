/* PE32+ resources come from the relocated guest image. HRSRC is the
   IMAGE_RESOURCE_DATA_ENTRY address. HGLOBAL is the resource's guest VA. */
#include "w64.h"
#include <windows.h>
#include <processsnapshot.h>
typedef struct Modules {
    wchar_t directory[260];
    u64 dirs[16],contexts[16],active[16],snapshots[8];
    u32 count;
} Modules;
static u64 fail(Machine *m,u32 err){PUT(m->d.scratch+48,4,err);return 0;}
static const WModule *module(Machine *m,u64 h)
{
    const WModule *p=w_image(m,h?h:m->base);
    return p && (!h || h==m->base+p->offset)?p:NULL;
}
#include "resource_tree.h"
static u64 resource(Machine *m,const char *name)
{
    u64 a=A(0),b=A(1),c=A(2);
    if(IS("LockResource")) return w_image(m,a)?a:fail(m,6);
    int version=IS("GetFileVersionInfoSizeW") || IS("GetFileVersionInfoW");
    if(version){
        if(IS("GetFileVersionInfoSizeW") && b) PUT(b,4,0);
        a=w_module_w(m,a);
        if(!a) return fail(m,2);
    }
    const WModule *p=module(m,a);
    if(!p) return fail(m,6);
    u64 base=m->base+p->offset;
    if(IS("FindResourceW")){
        u64 entry=w_resource_entry(m,base,p->length,c,b);
        return entry?entry:fail(m,ERROR_RESOURCE_NAME_NOT_FOUND);
    }
    if(version) b=w_resource_entry(m,base,p->length,16,1);
    if(p->length<16 || b-base>p->length-16) return fail(m,ERROR_RESOURCE_DATA_NOT_FOUND);
    u64 rva=GET(b,4),bytes=GET(b+4,4);
    if(!bytes || rva+bytes>p->length) return fail(m,ERROR_RESOURCE_DATA_NOT_FOUND);
    if(IS("LoadResource")) return base+rva;
    if(IS("GetFileVersionInfoW")){
        if(!A(3) || U(2)<bytes) return fail(m,122);
        memmove(M(A(3),bytes),R(base+rva,bytes),bytes);return 1;
    }
    return bytes;
}
static u64 align4(u64 n){return (n+3)&~3ull;}
static u64 query(Machine *m)
{
    u64 row=A(0),b=A(1),out=A(2),len=A(3);
    if(!row || !b || !out || !len) return fail(m,87);
    u64 end=row+GET(row,2);
    const wchar_t *part=w_wide(m,b);
    while(*part=='\\') part++;
    for(u32 depth=0;depth<8;depth++){
        if(row+6>end) break;
        u64 n=GET(row,2),size=GET(row+2,2),wide=GET(row+4,2);
        if(n<8 || row+n>end) break;
        end=row+n;
        u64 p=row+6;
        while(p+2<=end && GET(p,2)) p+=2;
        if(p+2>end) break;
        u64 start=align4(p+2),bytes=size*(wide?2:1);
        if(start+bytes>end) break;
        if(!*part){PUT(out,8,start);PUT(len,4,size);return 1;}
        size_t k=wcscspn(part,L"\\");
        row=align4(start+bytes);
        while(row+8<=end){
            u64 child=GET(row,2);
            if(child<8 || child>end-row) return fail(m,13);
            if(8+2*k<=child && !GET(row+6+2*k,2) &&
               !_wcsnicmp((wchar_t *)R(row+6,2*k),part,k)) break;
            row=align4(row+child);
        }
        part+=k;while(*part=='\\') part++;
    }
    return fail(m,ERROR_RESOURCE_DATA_NOT_FOUND);
}
static u64 psapi(Machine *m,const char *name)
{
    u64 a=A(0),b=A(1),c=A(2),d=A(3);
    if(IS("EnumProcesses")){
        if(!c || (U(1)>=4 && !a)) return fail(m,87);
        if(U(1)>=4) PUT(a,4,1);
        PUT(c,4,U(1)>=4?4:0);return 1;
    }
    if(a!=BAD64) return fail(m,6);
    if(strstr(name,"EnumProcessModules")){
        if(!d || (U(2) && !b)) return fail(m,87);
        u32 n=IS("K32EnumProcessModulesEx") && U(4)==1?0:m->p->nmod;
        PUT(d,4,n*8);
        for(u32 j=0;j<n && j<U(2)/8;j++) PUT(b+8*j,8,m->base+m->p->modules[j].offset);
        return 1;
    }
    int full=IS("QueryFullProcessImageNameW");
    const WModule *p=module(m,full?0:b);
    if(!p || !c) return fail(m,6);
    if(IS("GetModuleInformation")){
        if(U(3)<24) return fail(m,122);
        u64 base=m->base+p->offset;
        PUT(c,8,base);PUT(c+8,8,p->length);PUT(c+16,8,p->entry?base+p->entry:0);return 1;
    }
    wchar_t path[264]=L"G:\\";
    int leaf=strstr(name,"BaseName")!=NULL;
    int n=MultiByteToWideChar(CP_UTF8,0,p->name,-1,path+(leaf?0:3),260);
    if(!n || !d) return fail(m,87);
    u32 cap=full?(u32)GET(d,4):U(3),need=(u32)wcslen(path);
    if(!cap || (full && cap<=need)) return fail(m,122);
    u32 count=cap<=need?cap-1:need;
    memcpy(M(c,2ull*count+2),path,2ull*count);PUT(c+2ull*count,2,0);
    if(full){PUT(d,4,need);return 1;}
    return cap<=need?cap:need;
}
static u64 dirs(Machine *m,Modules *v,const char *name)
{
    u64 a=A(0),b=A(1);
    if(IS("GetDllDirectoryW")){
        size_t n=wcslen(v->directory);
        if(!b || U(0)<=n) return n?n+1:0;
        memcpy(M(b,2*n+2),v->directory,2*n+2);return n;
    }
    if(IS("RemoveDllDirectory")){
        for(int i=0;i<16;i++) if(a && a==v->dirs[i]){
            w_free(m,a);v->dirs[i]=0;return 1;
        }
        return fail(m,87);
    }
    wchar_t path[260]={0};
    if(a && GET(a,2) && !w_canonical(m,w_wide(m,a),path)) return fail(m,123);
    if(IS("SetDllDirectoryW")){wcscpy(v->directory,path);return 1;}
    if(!path[0]) return fail(m,87);
    for(int i=0;i<16;i++) if(!v->dirs[i]) return v->dirs[i]=w_copy(m,path,2*wcslen(path)+2);
    return fail(m,8);
}
u64 w_pe_resources(Machine *m,const char *name)
{
    u64 a=A(0),b=A(1),c=A(2),d=A(3);
    if(IS("LoadLibraryExA")) return !a || b?fail(m,87):w_module(m,a);
    if(IS("GetVersion")) return (19045u<<16)|10;
    if(IS("VerQueryValueW")) return query(m);
    if(strstr(name,"Resource") || strstr(name,"FileVersion")) return resource(m,name);
    if(strstr(name,"Module") || IS("EnumProcesses") || IS("QueryFullProcessImageNameW")) return psapi(m,name);
    u64 slot=m->d.scratch+W_MODULES,ptr=GET(slot,8);
    if(!ptr){ptr=w_alloc(m,sizeof(Modules));PUT(slot,8,ptr);}
    if(!ptr) return fail(m,8);
    Modules *v=(Modules *)M(ptr,sizeof *v);
    if(strstr(name,"DllDirectory")) return dirs(m,v,name);
    if(IS("CreateActCtxW")){
        if(!a || GET(a,4)<56){fail(m,87);return BAD64;}
        u64 image=GET(a+4,4)&128?GET(a+48,8):w_module_w(m,GET(a+8,8));
        const WModule *p=image?module(m,image):NULL;
        if(p && w_resource_entry(m,image,p->length,24,GET(a+4,4)&8?GET(a+32,8):1)){
            for(int i=0;i<16;i++) if(!v->contexts[i]) return v->contexts[i]=w_copy(m,&image,8);
        }
        fail(m,ERROR_SXS_CANT_GEN_ACTCTX);return BAD64;
    }
    if(IS("ActivateActCtx")){
        if(!b || !a || v->count==16) return fail(m,87);
        for(int i=0;i<16;i++) if(v->contexts[i]==a){
            v->active[v->count++]=a;PUT(b,8,v->count);return 1;
        }
        return fail(m,6);
    }
    /* Support a process-only snapshot. No host process, handles or VA clone. */
    if(IS("PssCaptureSnapshot")){
        if(a!=BAD64 || !d) return 87;
        PUT(d,8,0);if(b) return ERROR_NOT_SUPPORTED;
        for(int i=0;i<8;i++) if(!v->snapshots[i]){
            u64 h=w_alloc(m,sizeof(PSS_PROCESS_INFORMATION));
            if(!h) return 8;
            PSS_PROCESS_INFORMATION *info=(void *)M(h,sizeof *info);
            info->ExitStatus=STILL_ACTIVE;
            PUT(h+offsetof(PSS_PROCESS_INFORMATION,PebBaseAddress),8,GET(STACK64+0x60,8));
            info->AffinityMask=m->d.affinity?m->d.affinity:3;
            info->BasePriority=8;info->ProcessId=1;info->PriorityClass=NORMAL_PRIORITY_CLASS;
            PUT(h+offsetof(PSS_PROCESS_INFORMATION,CreateTime),8,133444736000000000ull);
            PUT(h+offsetof(PSS_PROCESS_INFORMATION,UserTime),8,10000ull*m->d.ms);
            info->VirtualSize=m->d.brk-ARENA64;
            info->WorkingSetSize=w_committed(m);
            const WModule *p=module(m,0);
            if(p){
                wcscpy(info->ImageFileName,L"G:\\");
                MultiByteToWideChar(CP_UTF8,0,p->name,-1,info->ImageFileName+3,MAX_PATH-3);
            }
            v->snapshots[i]=h;PUT(d,8,h);return 0;
        }
        return 8;
    }
    for(int i=0;i<8;i++) if(v->snapshots[i]){
        if(IS("PssFreeSnapshot") && a==BAD64 && v->snapshots[i]==b){
            v->snapshots[i]=0;w_free(m,b);return 0;
        }
        if(IS("PssQuerySnapshot") && a==v->snapshots[i]){
            if(b) return ERROR_NOT_FOUND;
            if(!c || U(3)<sizeof(PSS_PROCESS_INFORMATION)) return ERROR_BAD_LENGTH;
            memmove(M(c,sizeof(PSS_PROCESS_INFORMATION)),R(a,sizeof(PSS_PROCESS_INFORMATION)),
                    sizeof(PSS_PROCESS_INFORMATION));
            return 0;
        }
    }
    return 6;
}
