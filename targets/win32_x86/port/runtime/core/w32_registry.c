/* Isolated profile namespace. Nodes survive RegCloseKey. Values and handles
 * contain only guest addresses and indices, including across boot replay. */
#include "w32_history.h"
#include "w32_loader.h"
#include <windows.h>

enum { KEYS=128, VALUES=256, BASE_KEY=0x56000000 };
typedef struct { u32 parent; wchar_t name[256]; } Key;
typedef struct { u32 key,type,size,data,wide; wchar_t name[256]; } Value;
static Key keys[KEYS];
static Value values[VALUES];
static u32 opened[KEYS];
#include "w32_hive.h"

void w_state_views(Snapshot *s);
void w_state_symbols(Snapshot *s);
void w_state_registry(Snapshot *s)
{
    SAVE(keys); SAVE(values); SAVE(opened);
    w_state_views(s); w_state_symbols(s);
}

static void discard(Value *v)
{
    if (v->data) w_heap(A_GlobalFree,&v->data);
    *v=(Value){0};
}

static u32 open_key(WApi api,const u32 *a,u32 key,wchar_t *path)
{
    int create=api==A_RegCreateKeyExA || api==A_RegCreateKeyExW;
    int remove=api==A_RegDeleteKeyA || api==A_RegDeleteKeyW;
    u32 out=remove ? 0 : a[create ? 7 : api==A_RegOpenKeyA ? 2 : 4],slot=0;
    if (!remove) {
        if (!out) return 87;
        while (slot<KEYS && opened[slot]) ++slot;
        if (slot==KEYS) return 8;
    }
    wchar_t *ctx=NULL,*part=wcstok_s(path,L"\\",&ctx);
    int fresh=0;
    if (remove && !part) return 87;
    for (;part;part=wcstok_s(NULL,L"\\",&ctx)) {
        u32 i=0,empty=KEYS;
        for (;i<KEYS;++i) {
            if (!keys[i].parent) empty=i;
            if (keys[i].parent==key && !_wcsicmp(keys[i].name,part)) break;
        }
        fresh=i==KEYS;
        if (fresh) {
            if (!create) return 2;
            if (empty==KEYS) return 8;
            i=empty;
            keys[i].parent=key;
            wcscpy_s(keys[i].name,256,part);
        }
        key=i+1;
    }
    if (remove) {
        for (u32 i=0;i<KEYS;++i) if (keys[i].parent==key) return 5;
        for (u32 i=0;i<VALUES;++i) if (values[i].key==key) discard(values+i);
        for (u32 i=0;i<KEYS;++i) if (opened[i]==key) opened[i]=0;
        keys[key-1]=(Key){0};
        publish();
        return 0;
    }
    opened[slot]=key;
    wr32(out,BASE_KEY+slot);
    if (fresh) publish();
    if (create && a[8]) wr32(a[8],fresh ? 1 : 2);
    return 0;
}

static u32 value_data(Value *v,int wide,u32 type,u32 buf,u32 size)
{
    if (type) wr32(type,v->type);
    if (!size) return buf ? 87 : 0;
    u32 cap=rd32(size),bytes=v->size;
    int convert=bytes && v->wide!=(u32)wide && (v->type==REG_SZ || v->type==REG_EXPAND_SZ || v->type==REG_MULTI_SZ);
    if (convert) {
        if (v->wide && bytes%2) return 13;
        if (wide) bytes*=2;
        else bytes=(u32)WideCharToMultiByte(1252,0,(WCHAR *)w_ptr(v->data,bytes,0),(int)bytes/2,NULL,0,NULL,NULL);
    }
    wr32(size,bytes);
    if (!buf || !bytes) return 0;
    if (cap<bytes) return 234;
    u8 *dst=w_ptr(buf,bytes,1),*src=w_ptr(v->data,v->size,0);
    if (!convert) memmove(dst,src,bytes);
    else if (wide) MultiByteToWideChar(1252,0,(char *)src,(int)v->size,(WCHAR *)dst,(int)bytes/2);
    else WideCharToMultiByte(1252,0,(WCHAR *)src,(int)v->size/2,(char *)dst,(int)bytes,NULL,NULL);
    return 0;
}

static u32 enumerate_key(WApi api,const u32 *a,u32 key,int wide)
{
    int simple=api==A_RegEnumKeyA || api==A_RegEnumKeyW,children=simple || api==A_RegEnumKeyExA || api==A_RegEnumKeyExW;
    if (!a[2] || !a[3] || (!simple && a[4])) return 87;
    u32 index=a[1];
    for (u32 i=0;i<(u32)(children ? KEYS : VALUES);++i) {
        if ((children ? keys[i].parent : values[i].key)!=key || index--) continue;
        const wchar_t *name=children ? keys[i].name : values[i].name;
        u32 n=(u32)wcslen(name),cap=simple ? a[3] : rd32(a[3]);
        if (cap<=n) return 234;
        if (wide) memcpy(w_ptr(a[2],2*n+2,1),name,2*n+2);
        else WideCharToMultiByte(1252,0,name,-1,(char *)w_ptr(a[2],n+1,1),(int)n+1,NULL,NULL);
        if (simple) return 0;
        wr32(a[3],n);
        if (!children) return value_data(values+i,wide,a[5],a[6],a[7]);
        if (a[5] && a[6] && rd32(a[6])) memset(w_ptr(a[5],wide ? 2 : 1,1),0,wide ? 2 : 1);
        if (a[6]) wr32(a[6],0);
        if (a[7]) memset(w_ptr(a[7],8,1),0,8);
        return 0;
    }
    return 259;
}

u32 w_registry(WApi api,const u32 *a)
{
    u32 key=a[0],index=key-BASE_KEY;
    if (index<KEYS) key=opened[index];
    else if (key-0x80000000u>6) return 6;
    if (!key) return 6;
    if (api==A_RegCloseKey) {
        if (index<KEYS) opened[index]=0;
        return 0;
    }
    if (api==A_RegFlushKey) return 0; /* publish() already journals each mutation */
    if (api==A_RegCreateKeyW || api==A_RegOpenKeyW) {
        u32 args[]={a[0],a[1],0,0,0,0,0,0,0};
        int create=api==A_RegCreateKeyW;
        args[create ? 7 : 4]=a[2];
        return w_registry(create ? A_RegCreateKeyExW : A_RegOpenKeyExW,args);
    }
    if (api==A_RegDeleteKeyExA || api==A_RegDeleteKeyExW) {
        if (a[3] || (a[2] && a[2]!=256 && a[2]!=512)) return 87;
        api=api==A_RegDeleteKeyExW ? A_RegDeleteKeyW : A_RegDeleteKeyA;
    }
    int wide=api==A_RegEnumKeyW || api==A_RegDeleteKeyW || api==A_RegCreateKeyExW || api==A_RegOpenKeyExW || api==A_RegQueryValueExW ||
        api==A_RegDeleteValueW || api==A_RegSetValueExW || api==A_RegEnumKeyExW ||
        api==A_RegEnumValueW || api==A_RegQueryInfoKeyW;
    if (api==A_RegEnumKeyW || api==A_RegEnumKeyA || api==A_RegEnumKeyExA || api==A_RegEnumKeyExW ||
        api==A_RegEnumValueA || api==A_RegEnumValueW) return enumerate_key(api,a,key,wide);
    if (api==A_RegQueryInfoKeyA || api==A_RegQueryInfoKeyW) {
        u32 stats[7]={0};
        if (a[1] && a[2] && rd32(a[2])) memset(w_ptr(a[1],wide ? 2 : 1,1),0,wide ? 2 : 1);
        if (a[2]) wr32(a[2],0);
        for (u32 i=0;i<KEYS;++i) if (keys[i].parent==key) {
            ++stats[0];
            u32 len=(u32)wcslen(keys[i].name);
            if (len>stats[1]) stats[1]=len;
        }
        for (u32 i=0;i<VALUES;++i) if (values[i].key==key) {
            Value *v=values+i;
            u32 len=(u32)wcslen(v->name),bytes=v->size;
            if ((u32)wide!=v->wide && (v->type==1 || v->type==2 || v->type==7)) bytes=wide ? bytes*2 : bytes/2;
            ++stats[3];
            if (len>stats[4]) stats[4]=len;
            if (bytes>stats[5]) stats[5]=bytes;
        }
        for (u32 i=0;i<7;++i) if (a[i+4]) wr32(a[i+4],stats[i]);
        if (a[11]) memset(w_ptr(a[11],8,1),0,8);
        return 0;
    }
    wchar_t name[256]={0};
    if (a[1] && wide) {
        const wchar_t *src=w_utf16(a[1]);
        if (wcslen(src)>=256) return 87;
        wcscpy_s(name,256,src);
    } else if (a[1] && !MultiByteToWideChar(1252,0,w_str(a[1]),-1,name,256)) return 87;
    if (api==A_RegDeleteKeyW || api==A_RegDeleteKeyA || api==A_RegOpenKeyA || api==A_RegOpenKeyExA ||
        api==A_RegOpenKeyExW || api==A_RegCreateKeyExA || api==A_RegCreateKeyExW)
        return open_key(api,a,key,name);

    Value *v=NULL;
    for (u32 i=0;i<VALUES;++i) {
        if (!values[i].key && !v) v=values+i;
        if (values[i].key==key && !_wcsicmp(values[i].name,name)) { v=values+i; break; }
    }
    if (api==A_RegSetValueExA || api==A_RegSetValueExW) {
        if (!v) return 8;
        if (seeding && v->key) return 0;
        if (a[2] || a[5]>65536 || (a[5] && !a[4])) return 87;
        u32 alloc[]={0,a[5]},p=a[5] ? w_heap(A_GlobalAlloc,alloc) : 0;
        if (a[5] && !p) return 8;
        if (p) memcpy(w_ptr(p,a[5],1),w_ptr(a[4],a[5],0),a[5]);
        discard(v);
        v->wide=(u32)wide; v->data=p; v->key=key; v->type=a[3]; v->size=a[5];
        wcscpy_s(v->name,256,name);
        publish();
        return 0;
    }
    if (!v || !v->key) return 2;
    if (api==A_RegDeleteValueW || api==A_RegDeleteValueA) { discard(v); publish(); return 0; }
    return value_data(v,wide,a[3],a[4],a[5]);
}


/* Absolute PE32 security descriptors have 32-bit guest SID and ACL
 * pointers. The virtual user belongs to Everyone and BUILTIN\Users.
 * Tokens have no host privileges or OS handles. */
static u32 sid_size(u32 addr)
{
    if (!addr || !w_span(addr,8,0) || rd8(addr)!=1 || rd8(addr+1)>15) return 0;
    u32 n=8+rd8(addr+1)*4;
    return w_span(addr,n,0) ? n : 0;
}

static int member(u32 sid)
{
    u32 n=sid_size(sid);
    if (n<12 || rd32(sid+2) || rd8(sid+6)) return 0;
    u32 auth=rd8(sid+7),rid=rd32(sid+8);
    return (n==12 && ((auth==1 && !rid) || (auth==5 && rid==11))) ||
           (n==16 && auth==5 && rid==32 && rd32(sid+12)==545);
}

static u32 walk_acl(u32 acl,u32 *access)
{
    if (!w_span(acl,8,0) || rd8(acl)!=2) return 0;
    u32 bytes=rd16(acl+2),n=rd16(acl+4),off=8;
    if (bytes<8 || !w_span(acl,bytes,0)) return 0;
    for (u32 i=0;i<n;++i) {
        if (bytes-off<16) return 0;
        u32 p=acl+off,size=rd16(p+2);
        if (rd8(p) || size>bytes-off || size<20 || !sid_size(p+8) || sid_size(p+8)+8!=size) return 0;
        if (access && member(p+8)) *access|=rd32(p+4);
        off+=size;
    }
    return off;
}

static int valid_sd(u32 p)
{
    if (!w_span(p,20,0) || rd8(p)!=1 || rd16(p+2)&0x8000) return 0;
    for (u32 i=4;i<=8;i+=4) if (rd32(p+i) && !sid_size(rd32(p+i))) return 0;
    return !(rd16(p+2)&4) || !rd32(p+16) || walk_acl(rd32(p+16),NULL)!=0;
}

u32 w_security(WApi api,const u32 *a)
{
    u32 p=a[0],q=a[1],r=a[2];
    switch (api) {
    case A_OpenThreadToken: return w_error(1008);
    case A_OpenProcessToken:
        if (p!=UINT32_MAX || !r) return w_error(6);
        wr32(r,w_new(W_TOKEN,NULL)); return 1;
    case A_DuplicateToken:
        if (!w_handle(p,W_TOKEN) || q>3 || !r) return w_error(6);
        wr32(r,w_new(W_TOKEN,NULL)); return 1;
    case A_GetLengthSid: return sid_size(p);
    case A_FreeSid: return w_heap(A_GlobalFree,a);
    case A_AllocateAndInitializeSid: {
        if (q>8 || !a[10]) return w_error(87);
        u32 alloc[]={0,8+4*q},sid=w_heap(A_GlobalAlloc,alloc);
        if (!sid) return 0;
        wr8(sid,1); wr8(sid+1,q);
        memcpy(w_ptr(sid+2,6,1),w_ptr(p,6,0),6);
        if (q) memcpy(w_ptr(sid+8,4*q,1),a+2,4*q);
        wr32(a[10],sid); return 1;
    }
    case A_InitializeAcl:
        if (q<8 || q>65535 || r!=2) return w_error(87);
        memset(w_ptr(p,8,1),0,8); wr8(p,2); wr16(p+2,q); return 1;
    case A_AddAccessAllowedAce: {
        u32 used=walk_acl(p,NULL),size=sid_size(a[3]);
        if (!used || !size || q!=2) return w_error(87);
        if (used+8+size>rd16(p+2)) return w_error(1344);
        wr32(p+used,(8+size)<<16); wr32(p+used+4,r);
        memmove(w_ptr(p+used+8,size,1),w_ptr(a[3],size,0),size);
        wr16(p+4,rd16(p+4)+1); return 1;
    }
    case A_InitializeSecurityDescriptor:
        if (q!=1) return w_error(1305);
        memset(w_ptr(p,20,1),0,20); wr8(p,1); return 1;
    case A_IsValidSecurityDescriptor: return (u32)valid_sd(p);
    default: break;
    }
    if (!valid_sd(p)) return w_error(1338);
    u32 flags=rd16(p+2);
    if (api==A_SetSecurityDescriptorDacl) {
        if (q && r && !walk_acl(r,NULL)) return w_error(1336);
        wr32(p+16,q ? r : 0);
        wr16(p+2,(flags&~12u)|(q ? 4 : 0)|(a[3] ? 8 : 0)); return 1;
    }
    if (api==A_SetSecurityDescriptorGroup || api==A_SetSecurityDescriptorOwner) {
        if (q && !sid_size(q)) return w_error(1337);
        u32 bit=api==A_SetSecurityDescriptorGroup ? 2 : 1;
        wr32(p+4*bit,q); wr16(p+2,(flags&~bit)|(r ? bit : 0)); return 1;
    }
    if (!w_handle(q,W_TOKEN) || !a[5] || !a[6] || !a[7]) return w_error(6);
    if (!a[4] || rd32(a[5])<8) { wr32(a[5],8); return w_error(122); }
    memset(w_ptr(a[4],8,1),0,8); wr32(a[5],8);
    u32 grant=UINT32_MAX;
    if ((flags&4) && rd32(p+16)) {
        grant=0;
        if (!walk_acl(rd32(p+16),&grant)) return w_error(1336);
    }
    int ok=(r&grant)==r;
    wr32(a[6],ok ? r : 0); wr32(a[7],(u32)ok);
    return 1;
}

/* Play-only BWSetup defaults, shared by both hives. The host window and
 * saved registry values are independent of this first-run display mode. */
static u32 display_mode[4]={800,600,16,0};

int w_game_size(const char *value)
{
    u32 mode[4]={0,0,16,0};
    if (!value) return 0;
    for (int i=0;i<2;i++) {
        if (*value<'0' || *value>'9') return 0;
        char *end;
        unsigned long n=strtoul(value,&end,10);
        if (!n || n>65535 || (!i && *end!='x')) return 0;
        mode[i]=n;
        value=end+(!i);
    }
    if (!strcmp(value,"x32")) mode[2]=32;
    else if (*value && strcmp(value,"x16")) return 0;
    memcpy(display_mode,mode,sizeof mode);
    return 1;
}

static void profile_defaults(u32 out)
{
    static const char *const names[]={"ScreenW","ScreenH","ScreenD","FullScreen"};
    u32 player[]={rd32(out),w_string("FirstPlayerName"),0,1,w_string("Player"),7};
    u32 create[]={rd32(out),w_string("BWSetup"),0,0,0,0,0,out,0};
    if (w_registry(A_RegSetValueExA,player) || w_registry(A_RegCreateKeyExA,create)) w_fail("profile key",0);
    w_registry(A_RegCloseKey,player);
    for (u32 i=0;i<4;++i) {
        wr32(out+4,display_mode[i]);
        u32 set[]={rd32(out),w_string(names[i]),0,4,out+4,4};
        if (w_registry(A_RegSetValueExA,set)) w_fail("display settings",i);
    }
    u32 child=rd32(out);
    w_registry(A_RegCloseKey,&child);
}

/* An opt-in, guest-only English install record. No activation or EULA values. */
static void seed_install(const char *key)
{
    u32 out=w_alloc(8),create[]={0x80000002,w_string(key),0,0,0,0,0,out,0};
    if (w_registry(A_RegCreateKeyExA,create)) w_fail("install key",0);
    if (!_stricmp(key,"Software\\Lionhead Studios Ltd\\Black & White")) {
        profile_defaults(out);
        create[0]=0x80000001; /* LHLogR defaults to HKEY_CURRENT_USER */
        if (w_registry(A_RegCreateKeyExA,create)) w_fail("profile hive",0);
        profile_defaults(out);
        return;
    }
    u32 install=rd32(out);
    if (!_stricmp(key,"Software\\Electronic Arts\\Black and White 2")) {
        u32 locale[]={rd32(out),w_string("Locale"),0,1,w_string("en_US"),6};
        if (w_registry(A_RegSetValueExA,locale)) w_fail("install locale",0);
        w_registry(A_RegCloseKey,&install);
        return;
    }
    wr32(out+4,1033);
    u32 path[]={rd32(out),w_string("SetupPath"),0,1,w_string(GUEST_ROOT),4};
    u32 lang[]={rd32(out),w_string("LangID"),0,4,out+4,4};
    if (w_registry(A_RegSetValueExA,path) || w_registry(A_RegSetValueExA,lang)) w_fail("install values",0);
    w_registry(A_RegCloseKey,&install);
}

void w_install(const char *key)
{
    seeding=1;
    seed_install(key);
    seeding=0;
}
