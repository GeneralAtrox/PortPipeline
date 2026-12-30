/* One cooperative process, a virtual console with no input source and a
   single guest heap. Neither environment nor working set refers to the host. */
#include "extensions.h"
#include <windows.h>
#include <tlhelp32.h>

typedef struct Process {
    u64 low,high;
    u32 mode,owner,depth,next,handles[16],in,out;
    SMALL_RECT window;
    COORD size;
    wchar_t title[256];
    u32 codepage,serial;
    struct {u32 token,index,requests[4];} resources[16];
} Process;

static u64 expand(Machine *m,u64 src,u64 dst,u32 cap)
{
    if(!src || (!dst && cap)) return failed(m,87);
    const wchar_t *s=w_wide(m,src),*env=w_env_block(m);
    wchar_t text[32768];
    size_t used=0;
    while(*s){
        const wchar_t *value=s,*end=*s=='%'?wcschr(s+1,'%'):NULL;
        size_t len=end?(size_t)(end+1-s):1;
        s+=len;
        if(end && len>2){
            for(const wchar_t *p=env;*p;p+=wcslen(p)+1){
                if(wcscspn(p,L"=")==len-2 && !_wcsnicmp(value+1,p,len-2)){
                    value=p+len-1;len=wcslen(value);break;
                }
            }
        }
        if(len>32767-used) return failed(m,ERROR_FILENAME_EXCED_RANGE);
        memcpy(text+used,value,len*2);used+=len;
    }
    text[used++]=0;
    if(cap>=used) memcpy(M(dst,used*2),text,used*2);
    return used;
}
/* Jump over VirtualAlloc reservations. Heap extents resume on page boundaries. */
static u64 next_block(Machine *m,u64 cursor)
{
    while(cursor<m->d.top){
        u64 page=(cursor+4096)&~4095ull;
        if(!m->permissions[(cursor-ARENA64)>>12] && cursor+16<=m->d.top){
            u64 n=GET(cursor,8);
            if(n && !(n&15) && n<=m->d.top-cursor-16) return cursor+16;
        }
        cursor=page;
    }
    return 0;
}
static int busy(Machine *m,u64 a)
{
    if(a<HEAP64+16 || a>=m->d.top || (a&15) || !w_permits(m,a-16-ARENA64,0)) return 0;
    return (GET(a-8,8)>>63) && GET(a-16,8)<=m->d.top-a;
}
static u64 walk(Machine *m,u64 entry)
{
    if(!entry) return failed(m,87);
    u64 cursor=GET(entry,8);
    if(cursor){
        if(!busy(m,cursor)) return failed(m,87);
        cursor+=GET(cursor-16,8);
    }else cursor=HEAP64;
    u64 p;
    while((p=next_block(m,cursor))!=0){
        u64 len=GET(p-16,8);
        if(busy(m,p)){
            memset(M(entry,40),0,40);
            PUT(entry,8,p);PUT(entry+8,4,len);PUT(entry+12,1,16);
            PUT(entry+14,2,PROCESS_HEAP_ENTRY_BUSY);return 1;
        }
        cursor=p+len;
    }
    return failed(m,ERROR_NO_MORE_ITEMS);
}
static u64 console(Machine *m,Process *p,const char *name)
{
    u64 a=A(0),b=A(1);
    if(IS("GetConsoleWindow")) return 0;
    if(IS("SetConsoleCP")){
        if(!IsValidCodePage(U(0))) return failed(m,87);
        p->codepage=U(0);return 1;
    }
    if(IS("GetConsoleProcessList")){
        if(!U(1) || !w_try_ptr(m,a,4,1)) return failed(m,87);
        PUT(a,4,1);return 1;
    }
    if(IS("GetConsoleCP")) return p->codepage?p->codepage:437;
    if(IS("SetConsoleTitleA") || IS("SetConsoleTitleW")){
        if(!a) return failed(m,87);
        if(IS("SetConsoleTitleA"))
            return MultiByteToWideChar(1252,0,STR(a),-1,p->title,256)?1:failed(m,122);
        if(wcslen(w_wide(m,a))>=256) return failed(m,122);
        wcscpy(p->title,w_wide(m,a));return 1;
    }
    /* GetStdHandle(STD_INPUT_HANDLE) is null for the detached guest. */
    if(a && a!=m->d.streams && a!=m->d.streams+32 && a!=m->d.streams+64) return failed(m,6);
    u32 *mode=a>m->d.streams?&p->out:&p->in;
    if(IS("GetConsoleMode")){if(!b) return failed(m,87);PUT(b,4,*mode);return 1;}
    if(IS("SetConsoleMode")){*mode=U(1);return 1;}
    if(IS("FlushConsoleInputBuffer")) return 1;
    if(IS("ReadConsoleInputW") || IS("ReadConsoleInputA") || IS("GetNumberOfConsoleInputEvents")){
        u64 out=IS("GetNumberOfConsoleInputEvents")?b:A(3);
        if(!out) return failed(m,87);
        PUT(out,4,0);return 1;
    }
    if(!b && !IS("SetConsoleWindowInfo")) return failed(m,87);
    if(IS("SetConsoleScreenBufferSize")){
        COORD size={(SHORT)b,(SHORT)(b>>16)};
        if(size.X<=p->window.Right || size.Y<=p->window.Bottom) return failed(m,87);
        p->size=size;return 1;
    }
    if(IS("SetConsoleWindowInfo")){
        if(!A(2)) return failed(m,87);
        SMALL_RECT r;memcpy(&r,R(A(2),8),8);
        if(!U(1)){
            r.Left+=p->window.Left;r.Top+=p->window.Top;
            r.Right+=p->window.Right;r.Bottom+=p->window.Bottom;
        }
        if(r.Left<0 || r.Top<0 || r.Right<r.Left || r.Bottom<r.Top ||
           r.Right>=p->size.X || r.Bottom>=p->size.Y) return failed(m,87);
        p->window=r;return 1;
    }
    CONSOLE_SCREEN_BUFFER_INFO info={0};
    info.dwSize=p->size;info.wAttributes=7;info.srWindow=p->window;
    info.dwMaximumWindowSize=p->size;
    memcpy(M(b,sizeof info),&info,sizeof info);return 1;
}
u64 w_process_info(Machine *m,const char *name)
{
    u64 a=A(0),b=A(1),c=A(2);
    if(IS("ExpandEnvironmentStringsW")) return expand(m,a,b,U(2));
    if(IS("VirtualQueryEx")) return w_virtual(m,name);
    if(IS("VirtualUnlock")) return failed(m,ERROR_NOT_LOCKED);
    if(IS("GetLargePageMinimum")) return 0;
    if(IS("SetHandleCount")) return U(0);
    if(IS("LocalReAlloc") || IS("GlobalReAlloc")){
        if(!busy(m,a)) return failed(m,6);
        if(U(2)&0x80) return a;
        u64 next=w_resize(m,a,b);
        return next?next:failed(m,8);
    }
    Process *p=extension(m,X_PROCESS,sizeof *p);
    if(!p) return failed(m,8);
    if(!p->size.X){
        p->size.X=80;p->size.Y=25;p->window.Right=79;p->window.Bottom=24;
        p->in=7;p->out=3;p->low=0x100000;p->high=m->capacity;
    }
    if(IS("GetUserDefaultLangID")) return 0x409;
    if(IS("lstrlenW")) return a?wcslen(w_wide(m,a)):0;
    if(IS("GetCurrentHwProfileA")){
        HW_PROFILE_INFOA info={0};
        if(!w_try_ptr(m,a,sizeof info,1)) return failed(m,87);
        info.dwDockInfo=DOCKINFO_UNDOCKED;
        strcpy(info.szHwProfileGuid,"{00000000-0000-0000-0000-000000000001}");
        strcpy(info.szHwProfileName,"W64");
        memcpy(M(a,sizeof info),&info,sizeof info);return 1;
    }
    if(IS("CreateToolhelp32Snapshot") || IS("PowerCreateRequest")){
        int snap=IS("CreateToolhelp32Snapshot");
        if(snap && (!(U(0)&TH32CS_SNAPMODULE) || U(1)>1)){failed(m,87);return BAD64;}
        if(!snap && (!w_try_ptr(m,a,16,0) || GET(a,4) || GET(a+4,4)!=1 || !GET(a+8,8))){
            failed(m,87);return BAD64;
        }
        for(int j=0;j<16;j++) if(!p->resources[j].token){
            u32 token=(snap?0x63000000u:0x64000000u)+(++p->serial&0xffffff);
            return p->resources[j].token=token;
        }
        failed(m,8);return BAD64;
    }
    if(IS("Module32FirstW") || IS("Module32NextW") || IS("PowerSetRequest") ||
       IS("PowerClearRequest") || (IS("CloseHandle") && (a>>24)!=0x62)){
        int j=0;
        while(j<16 && (!a || p->resources[j].token!=a)) j++;
        if(j==16) return failed(m,6);
        if(IS("CloseHandle")){memset(p->resources+j,0,sizeof p->resources[j]);return 1;}
        if(!strncmp(name,"Power",5)){
            if((a>>24)!=0x64 || U(1)>3) return failed(m,87);
            u32 *n=p->resources[j].requests+U(1);
            if(IS("PowerSetRequest")){if(*n==UINT_MAX) return failed(m,8);++*n;}
            else{if(!*n) return failed(m,87);--*n;}
            return 1;
        }
        if((a>>24)!=0x63) return failed(m,6);
        MODULEENTRY32W row={0};
        if(!w_try_ptr(m,b,sizeof row,1) || GET(b,4)<sizeof row) return failed(m,24);
        u32 k=IS("Module32FirstW")?0:p->resources[j].index;
        if(k>=m->p->nmod) return failed(m,18);
        /* Initialization can be DLL-first. Enumerate the main image first. */
        u32 exe=0;
        while(exe<m->p->nmod && m->p->modules[exe].offset) ++exe;
        const WModule *mod=m->p->modules+(exe==m->p->nmod?k:!k?exe:k<=exe?k-1:k);
        row.dwSize=sizeof row;row.th32ProcessID=1;row.th32ModuleID=1;
        row.modBaseAddr=(BYTE *)(uintptr_t)(m->base+mod->offset);
        row.modBaseSize=mod->length;row.hModule=(HMODULE)row.modBaseAddr;
        if(!MultiByteToWideChar(CP_UTF8,0,mod->name,-1,row.szModule,256)) return failed(m,122);
        wcscpy(row.szExePath,L"G:\\");wcscat(row.szExePath,row.szModule);
        memcpy(M(b,sizeof row),&row,sizeof row);p->resources[j].index=k+1;return 1;
    }
    if(IS("GetErrorMode")) return p->mode;
    if(IS("SetErrorMode")){u32 old=p->mode;p->mode=U(0);return old;}
    if(strstr(name,"Console")) return console(m,p,name);
    if(IS("CreateMemoryResourceNotification")){
        if(U(0)>1) return failed(m,87);
        for(u32 i=0;i<16;i++) if(!p->handles[i]){
            p->next=(p->next+1)&0x7fffff;
            return p->handles[i]=0x62000000u+2*p->next+U(0);
        }
        return failed(m,8);
    }
    if(IS("QueryMemoryResourceNotification") || IS("CloseHandle")){
        for(u32 i=0;i<16;i++) if(a && p->handles[i]==a){
            if(IS("CloseHandle")) p->handles[i]=0;
            else{
                if(!b) return failed(m,87);
                u64 used=m->d.brk-ARENA64;
                PUT(b,4,(a&1)?used<m->capacity*3/4:used>m->capacity*9/10);
            }
            return 1;
        }
        return failed(m,6);
    }
    if(!strncmp(name,"Heap",4)){
        if(a!=1) return failed(m,6);
        if(IS("HeapWalk")) return walk(m,b);
        if(IS("HeapSetInformation")) return b==1 || (!b && c && U(3)>=4 && GET(c,4)<=2)?1:failed(m,87);
        u32 tid=(u32)m->working+1;
        if(IS("HeapLock")){
            if(p->depth && p->owner!=tid) return failed(m,ERROR_BUSY);
            p->depth++;p->owner=tid;return 1;
        }
        if(!p->depth || p->owner!=tid) return failed(m,ERROR_NOT_OWNER);
        p->depth--;return 1;
    }
    if(a!=BAD64) return failed(m,6);
    if(IS("FlushInstructionCache")) return 1;
    if(IS("GetProcessHandleCount")){
        if(!b) return failed(m,87);
        u32 n=3;
        for(int i=0;i<FILES64;i++) n+=m->d.open[i]!=0;
        for(int i=0;i<16;i++) n+=p->handles[i]!=0;
        PUT(b,4,n);return 1;
    }
    if(IS("GetProcessWorkingSetSize")){
        if(!b || !c) return failed(m,87);
        PUT(b,8,p->low);PUT(c,8,p->high);return 1;
    }
    if(b==BAD64 && c==BAD64) return 1;
    if(!b || b>c || c>m->capacity) return failed(m,87);
    p->low=b;p->high=c;return 1;
}
