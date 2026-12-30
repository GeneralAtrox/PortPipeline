/* Do not use Windows profile APIs. Even absolute INI paths can be
 * redirected by the host's IniFileMapping. Use the same drive, handles
 * and rewind tape as explicit guest reads and writes. */
enum { INI_LIMIT=65535 };

static int ini_io(u32 path,char *text,u32 *size,int write)
{
    u32 open[]={path,write ? GENERIC_WRITE : GENERIC_READ,FILE_SHARE_READ,0,
                write ? CREATE_ALWAYS : OPEN_EXISTING,0,0};
    u32 alloc[]={0,INI_LIMIT+1},p=w_heap(A_GlobalAlloc,alloc);
    if (!p) return 0;
    u32 file=w_journal(A_CreateFileA,open,w_file);
    int ok=0;
    if (file!=UINT32_MAX) {
        u32 io[]={file,p,write ? *size : INI_LIMIT+1,w_thread->cpu.esp-16,0};
        if (write && *size) memcpy(w_ptr(p,*size,1),text,*size);
        if (w_journal(write ? A_WriteFile : A_ReadFile,io,w_file)) {
            u32 n=rd32(io[3]);
            ok=n<=INI_LIMIT && (!write || *size==n);
            if (ok && !write) {
                if (n) memcpy(text,w_ptr(p,n,0),n);
                *size=n;
            }
        }
        w_close(file);
    } else if (!write && (rd32(w_thread->teb+52)==2 || rd32(w_thread->teb+52)==3)) ok=1;
    w_heap(A_GlobalFree,&p);
    return ok;
}

static char *ini_trim(char *start,char *end)
{
    while (end>start && (end[-1]==' ' || end[-1]=='\t')) --end;
    return end;
}

static int matches(char *start,char *end,const char *name)
{
    size_t n=(size_t)(ini_trim(start,end)-start);
    return strlen(name)==n && !_strnicmp(start,name,n);
}

/* Locate one line or section while preserving unrelated lines verbatim. */
static u32 ini_edit(u32 path,char *data,u32 size,const char *section,const char *key,
                    const char *value,char *result,int write)
{
    char *first=NULL,*last=data+size,*start=last;
    int found=0;
    for (char *line=data;*line;) {
        char *end=line+strcspn(line,"\r\n"),*next=end;
        if (*next=='\r') ++next;
        if (*next=='\n') ++next;
        char *p=line+strspn(line," \t");
        if (*p=='[') {
            if (first) { start=last=line; break; }
            char *close=memchr(p,']',(size_t)(end-p));
            if (close && matches(p+1,close,section)) first=line;
        } else if (first && key && *p!=';') {
            char *eq=memchr(p,'=',(size_t)(end-p));
            if (eq && matches(p,eq,key)) {
                start=line; last=next; found=1;
                if (!write) {
                    p=eq+1+strspn(eq+1," \t");
                    end=ini_trim(p,end);
                    if (end-p>=2 && (*p=='"' || *p=='\'') && end[-1]==*p) { ++p; --end; }
                    *end=0;
                    value=p;
                }
                break;
            }
        }
        line=next;
    }
    if (!write) {
        strcpy_s(result,INI_LIMIT+1,value ? value : "");
        return (u32)strlen(result);
    }
    if (!key || !value) {
        if (!first || (key && !found)) return 1;
        if (!key) start=first;
        *result=0;
    } else {
        const char *nl=start!=data && start[-1]!='\n' && start[-1]!='\r' ? "\r\n" : "";
        int n=snprintf(result,INI_LIMIT+1,"%s%s%s%s%s=%s\r\n",nl,first ? "" : "[",
                       first ? "" : section,first ? "" : "]\r\n",key,value);
        if (n<0 || n>INI_LIMIT) return w_error(111);
    }
    u32 n=(u32)strlen(result),tail=size-(u32)(last-data);
    size=(u32)(start-data)+n+tail;
    if (size>INI_LIMIT) return w_error(111);
    memmove(start+n,last,tail);
    memcpy(start,result,n);
    return (u32)ini_io(path,data,&size,1);
}

u32 w_profile(WApi api,const u32 *a)
{
    int wide=api==A_GetPrivateProfileStringW || api==A_GetPrivateProfileIntW ||
             api==A_WritePrivateProfileStringW;
    int write=api==A_WriteProfileStringA || api==A_WritePrivateProfileStringA || api==A_WritePrivateProfileStringW;
    int number=api==A_GetProfileIntA || api==A_GetPrivateProfileIntA || api==A_GetPrivateProfileIntW;
    int system=api==A_GetProfileIntA || api==A_GetProfileStringA || api==A_WriteProfileStringA;
    u32 path=system ? w_string(GUEST_ROOT "Windows\\win.ini") : a[write || number ? 3 : 5];
    if (!path) return w_error(87);
    if (write && !a[0] && !a[1] && !a[2]) return 1;
    if (!a[0] || (!write && !a[1]) || (!number && !write && (!a[3] || !a[4]))) return w_error(87);
    const char *fields[3]={0};
    char converted[3][1024];
    for (u32 i=0;i<(number ? 2u : 3u);++i) if (a[i]) {
        if (wide && !w_narrow_into(a[i],converted[i])) return w_error(1113);
        fields[i]=wide ? converted[i] : w_str(a[i]);
    }
    if (wide) {
        path=w_narrow(path);
        if (!path) return w_error(1113);
    }
    char *data=malloc(2*(INI_LIMIT+1));
    if (!data) return w_error(8);
    char *result=data+INI_LIMIT+1;
    u32 size=0,n=0;
    if (ini_io(path,data,&size,0)) {
        data[size]=0;
        if (write && strlen(data)!=size) n=w_error(13);
        else n=ini_edit(path,data,size,fields[0],fields[1],fields[2],result,write);
    } else if (!write) {
        strcpy_s(result,INI_LIMIT+1,fields[2] ? fields[2] : "");
        n=(u32)strlen(result);
    }
    if (number) n=n ? strtoul(result,NULL,0) : a[2];
    else if (!write) {
        if (n>=a[4]) n=a[4]-1;
        result[n]=0;
        if (wide) MultiByteToWideChar(1252,0,result,-1,(WCHAR *)w_ptr(a[3],2*n+2,1),(int)n+1);
        else memcpy(w_ptr(a[3],n+1,1),result,n+1);
    }
    free(data);
    return n;
}
