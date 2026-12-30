/* Volatile, per-machine registry. Guest heap offsets and numeric key handles
   only. ANSI calls use the guest ACP (1252) including embedded MULTI_SZ NULs. */
#include "w64.h"
#include <windows.h>

enum { KEYS=128, VALUES=256, HANDLES=128, ROOTS=6, HANDLE_BASE=0x52100000 };
typedef struct Key { u32 parent; wchar_t name[256]; } Key;
typedef struct Value { u32 key,type,bytes; u64 data; wchar_t name[256]; } Value;
typedef struct Registry {
    u32 count,used,handles[HANDLES];
    Key keys[KEYS];
    Value values[VALUES];
} Registry;

static u32 subkey(Registry *r,u32 key,const wchar_t *path,int create)
{
    while(*path){
        if(*path=='\\'){path++;continue;}
        size_t n=wcscspn(path,L"\\");
        if(n>255) return 0;
        u32 i=ROOTS;
        for(;i<r->count;i++){
            Key *k=r->keys+i;
            if(k->parent==key && k->name[n]==0 && !_wcsnicmp(k->name,path,n)) break;
        }
        if(i==r->count){
            if(!create || i==KEYS) return 0;
            r->keys[i].parent=key;
            memcpy(r->keys[i].name,path,2*n);
            r->count++;
        }
        key=i;path+=n;
    }
    return key;
}
static Value *value(Registry *r,u32 key,const wchar_t *name,int create)
{
    for(u32 i=0;i<r->used;i++){
        Value *v=r->values+i;
        if(v->key==key && !_wcsicmp(v->name,name)) return v;
    }
    if(!create || r->used==VALUES || wcslen(name)>255) return NULL;
    Value *v=r->values+r->used++;
    v->key=key;wcscpy(v->name,name);return v;
}
static void seed(Machine *m,Registry *r,u32 key,const wchar_t *name,const wchar_t *text)
{
    Value *v=value(r,key,name,1);
    v->type=REG_SZ;
    v->bytes=(u32)(wcslen(text)+1)*2;
    v->data=w_copy(m,text,v->bytes);
    if(!v->data) v->bytes=0;
}
static Registry *registry(Machine *m)
{
    u64 slot=m->d.scratch+112,p=GET(slot,8);
    if(p) return (Registry *)M(p,sizeof(Registry));
    p=w_alloc(m,sizeof(Registry));
    if(!p) return NULL;
    PUT(slot,8,p);
    Registry *r=(Registry *)M(p,sizeof(Registry));
    r->count=ROOTS;
    u32 k=subkey(r,2,L"Control Panel\\International",1);
    seed(m,r,k,L"LocaleName",L"en-US");
    seed(m,r,k,L"Locale",L"00000409");
    const WModule *main_image=w_image(m,m->base);
    if(main_image && !_stricmp(main_image->name,"witcher3.exe")){
        k=subkey(r,3,L"Software\\CD Projekt RED\\The Witcher 3",1);
        seed(m,r,k,L"Language",L"EN");
        seed(m,r,k,L"Speech",L"EN");
        seed(m,r,k,L"InstallPath",L"G:\\");
    }
    return r;
}
static int string_type(u32 type)
{
    return type==REG_SZ || type==REG_MULTI_SZ || type==REG_EXPAND_SZ;
}
static u64 store(Machine *m,Registry *r,u32 key,const wchar_t *text,int wide)
{
    u32 type=U(3),n=U(5);
    u64 addr=A(4);
    if(n>(1u<<20) || (!addr && n)) return ERROR_INVALID_PARAMETER;
    const u8 *data=n?R(addr,n):NULL;
    int convert=n && !wide && string_type(type);
    u32 bytes=convert?2u*(u32)MultiByteToWideChar(1252,0,(const char *)data,(int)n,NULL,0):n;
    if(string_type(type) && (bytes&1)) return ERROR_INVALID_DATA;
    u64 copy=bytes?w_alloc(m,bytes):0;
    if(bytes && !copy) return ERROR_OUTOFMEMORY;
    if(convert) MultiByteToWideChar(1252,0,(const char *)data,(int)n,(wchar_t *)M(copy,bytes),(int)bytes/2);
    else if(bytes) memcpy(M(copy,bytes),data,bytes);
    Value *v=value(r,key,text,1);
    if(!v){w_free(m,copy);return ERROR_OUTOFMEMORY;}
    w_free(m,v->data);v->data=copy;v->type=type;v->bytes=bytes;
    return 0;
}
static u64 query(Machine *m,Value *v,int wide,u64 type,u64 out,u64 size)
{
    if(!v) return ERROR_FILE_NOT_FOUND;
    if(!size && out) return ERROR_INVALID_PARAMETER;
    if(type) PUT(type,4,v->type);
    if(!size) return 0;
    u32 bytes=v->bytes,cap=(u32)GET(size,4);
    const u8 *src=bytes?R(v->data,bytes):NULL;
    int convert=bytes && !wide && string_type(v->type);
    if(convert) bytes=(u32)WideCharToMultiByte(1252,0,(LPCWSTR)src,(int)bytes/2,NULL,0,NULL,NULL);
    PUT(size,4,bytes);
    if(!out || !bytes) return 0;
    if(cap<bytes) return ERROR_MORE_DATA;
    if(convert) WideCharToMultiByte(1252,0,(LPCWSTR)src,(int)v->bytes/2,(char *)M(out,bytes),(int)bytes,NULL,NULL);
    else memcpy(M(out,bytes),src,bytes);
    return 0;
}
static u64 enumerate(Machine *m,Registry *r,u32 key,int wide)
{
    u32 ordinal=U(1);
    u64 buf=A(2),size=A(3);
    if(!buf || !size || A(4)) return ERROR_INVALID_PARAMETER;
    for(u32 i=ROOTS;i<r->count;i++){
        Key *k=r->keys+i;
        if(k->parent!=key || ordinal--) continue;
        u32 n=(u32)wcslen(k->name);
        if(GET(size,4)<=n) return ERROR_MORE_DATA;
        if(wide) memcpy(M(buf,2ull*(n+1)),k->name,2ull*(n+1));
        else WideCharToMultiByte(1252,0,k->name,-1,(char *)M(buf,n+1),(int)n+1,NULL,NULL);
        PUT(size,4,n);
        if(A(6)){
            if(A(5) && GET(A(6),4)) PUT(A(5),wide?2:1,0);
            PUT(A(6),4,0);
        }
        if(A(7)) PUT(A(7),8,0);
        return 0;
    }
    return ERROR_NO_MORE_ITEMS;
}
static u64 enum_value(Machine *m,Registry *r,u32 key)
{
    u64 buf=A(2),size=A(3);
    if(!buf || !size || A(4) || (A(6) && !A(7))) return ERROR_INVALID_PARAMETER;
    u32 at=U(1);
    for(u32 j=0;j<r->used;j++){
        Value *v=r->values+j;
        if(v->key!=key || at--) continue;
        u32 n=(u32)wcslen(v->name);
        if(GET(size,4)<=n) return ERROR_MORE_DATA;
        memcpy(M(buf,2ull*n+2),v->name,2ull*n+2);PUT(size,4,n);
        return query(m,v,1,A(5),A(6),A(7));
    }
    return ERROR_NO_MORE_ITEMS;
}
static u64 info(Machine *m,Registry *r,u32 key,int wide)
{
    if(A(3) || (A(1) && !A(2))) return ERROR_INVALID_PARAMETER;
    if(A(2)){
        if(A(1) && !GET(A(2),4)) return ERROR_MORE_DATA;
        if(A(1)) PUT(A(1),wide?2:1,0);
        PUT(A(2),4,0);
    }
    u32 result[7]={0};
    for(u32 j=ROOTS;j<r->count;j++) if(r->keys[j].parent==key){
        result[0]++;
        u32 n=(u32)wcslen(r->keys[j].name);
        if(n>result[1]) result[1]=n;
    }
    for(u32 j=0;j<r->used;j++) if(r->values[j].key==key){
        Value *v=r->values+j;
        result[3]++;
        u32 n=(u32)wcslen(v->name);
        if(n>result[4]) result[4]=n;
        if(v->bytes>result[5]) result[5]=v->bytes;
    }
    for(u32 j=0;j<7;j++) if(A(4+j)) PUT(A(4+j),4,result[j]);
    if(A(11)) PUT(A(11),8,0);
    return 0;
}
static void erase(Machine *m,Registry *r,Value *v)
{
    w_free(m,v->data);
    Value *end=r->values+--r->used;
    memmove(v,v+1,(size_t)(end-v)*sizeof *v);
    memset(end,0,sizeof *end);
}
static u64 drop(Machine *m,Registry *r,u32 key,int tree)
{
    if(key<ROOTS) return ERROR_ACCESS_DENIED;
    for(u32 j=ROOTS;j<r->count;j++) if(r->keys[j].parent==key){
        if(!tree) return ERROR_ACCESS_DENIED;
        drop(m,r,j,1);
    }
    for(u32 j=r->used;j;j--) if(r->values[j-1].key==key) erase(m,r,r->values+j-1);
    for(u32 j=0;j<HANDLES;j++) if(r->handles[j]==key) r->handles[j]=0;
    memset(r->keys+key,0,sizeof(Key));
    while(r->count>ROOTS && !r->keys[r->count-1].parent) r->count--;
    return 0;
}
u64 w_registry(Machine *m,const char *name)
{
    Registry *r=registry(m);
    if(!r) return ERROR_OUTOFMEMORY;
    int connect=IS("RegConnectRegistryW");
    if(connect && A(0) && GET(A(0),2)) return ERROR_BAD_NETPATH;
    u32 root=U(connect?1:0)-0x80000000u;
    u64 slot=A(0)-HANDLE_BASE;
    u32 key=root<ROOTS-1?root+1:slot<HANDLES?r->handles[slot]:0;
    if(!key) return ERROR_INVALID_HANDLE;
    if(IS("RegCloseKey")){
        if(slot<HANDLES) r->handles[slot]=0;
        return 0;
    }
    if(IS("RegFlushKey")) return 0;
    if(IS("RegSaveKeyW") || IS("RegLoadKeyW")) return ERROR_PRIVILEGE_NOT_HELD;
    if(IS("RegQueryInfoKeyW") || IS("RegQueryInfoKeyA")) return info(m,r,key,IS("RegQueryInfoKeyW"));
    if(IS("RegEnumValueW")) return enum_value(m,r,key);
    int wide=name[strlen(name)-1]=='W';
    if(IS("RegEnumKeyExA") || IS("RegEnumKeyExW")) return enumerate(m,r,key,wide);
    wchar_t ansi[1024];
    const wchar_t *text=L"";
    if(!connect && A(1)){
        if(wide) text=w_wide(m,A(1));
        else{
            if(!MultiByteToWideChar(1252,0,STR(A(1)),-1,ansi,1024)) return ERROR_INVALID_PARAMETER;
            text=ansi;
        }
    }
    if(IS("RegSetValueExA") || IS("RegSetValueExW")) return store(m,r,key,text,wide);
    if(IS("RegQueryValueExA") || IS("RegQueryValueExW")) return query(m,value(r,key,text,0),wide,A(3),A(4),A(5));
    if(IS("RegGetValueW")){
        key=subkey(r,key,text,0);
        Value *v=key?value(r,key,A(2)?w_wide(m,A(2)):L"",0):NULL;
        u32 flags=U(3),filter=flags&65535;
        u64 out=A(5),size=A(6);
        u32 cap=size?(u32)GET(size,4):0;
        if(!size && out) return ERROR_INVALID_PARAMETER;
        u32 mask=!v?0:v->type<=REG_DWORD?1u<<v->type:v->type==REG_MULTI_SZ?32:v->type==REG_QWORD?64:0;
        u64 status=ERROR_FILE_NOT_FOUND;
        if(v && filter && filter!=65535 && !(filter&mask)) status=ERROR_UNSUPPORTED_TYPE;
        else if(v && string_type(v->type)){
            u32 end=v->bytes;
            while(end>=2 && !GET(v->data+end-2,2)) end-=2;
            u32 need=end+(v->type==REG_MULTI_SZ?4:2);
            if(size) PUT(size,4,need);
            if(A(4)) PUT(A(4),4,v->type);
            status=out && cap<need?ERROR_MORE_DATA:0;
            if(!status && out){
                if(end) memmove(M(out,end),R(v->data,end),end);
                memset(M(out+end,need-end),0,need-end);
            }
        }else if(v) status=query(m,v,1,A(4),out,size);
        if(status && (flags&RRF_ZEROONFAILURE) && out && cap) memset(M(out,cap),0,cap);
        return status;
    }
    if(IS("RegDeleteValueA") || IS("RegDeleteValueW")){
        Value *v=value(r,key,text,0);
        if(!v) return ERROR_FILE_NOT_FOUND;
        erase(m,r,v);return 0;
    }
    if(IS("RegDeleteKeyW") || IS("RegDeleteKeyExW") || IS("SHDeleteKeyW")){
        u32 k=subkey(r,key,text,0);
        if(!k || k==key) return ERROR_FILE_NOT_FOUND;
        return drop(m,r,k,IS("SHDeleteKeyW"));
    }
    int create=IS("RegCreateKeyW") || IS("RegCreateKeyExA") || IS("RegCreateKeyExW");
    if(!connect && !create && !IS("RegOpenKeyW") && !IS("RegOpenKeyExA") && !IS("RegOpenKeyExW")) return ERROR_CALL_NOT_IMPLEMENTED;
    u64 out=connect || IS("RegOpenKeyW") || IS("RegCreateKeyW")?A(2):create?A(7):A(4);
    if(!out) return ERROR_INVALID_PARAMETER;
    PUT(out,8,0);
    u32 i=0,before=r->count;
    while(i<HANDLES && r->handles[i]) i++;
    if(i==HANDLES) return ERROR_TOO_MANY_OPEN_FILES;
    key=subkey(r,key,text,create);
    if(!key){
        while(r->count>before) memset(&r->keys[--r->count],0,sizeof(Key));
        return create?ERROR_OUTOFMEMORY:ERROR_FILE_NOT_FOUND;
    }
    r->handles[i]=key;PUT(out,8,HANDLE_BASE+i);
    if(create && !IS("RegCreateKeyW") && A(8)) PUT(A(8),4,before==r->count?REG_OPENED_EXISTING_KEY:REG_CREATED_NEW_KEY);
    return 0;
}
