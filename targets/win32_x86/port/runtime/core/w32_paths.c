#include "w32_files.h"
#include "w32_loader.h"
#include <ctype.h>
#include <direct.h>

int w_resolve_file(char path[260],const char *input)
{
    const char *cwd=w_cwd();
    char drive=cwd[0];
    /* Two separators start a network path. After a drive letter Windows reads
     * them as one, as in a root folder joined to a name. */
    if (strspn(input,"/\\")>1) return 0;
    if (input[0] && input[1]==':') {
        drive=(char)toupper((unsigned char)input[0]);
        if (drive!='C' && (drive!='D' || !w_disc_label)) return 0;
        input+=2;
    }
    char temp[260],*ctx=NULL;
    if (strlen(input)>=260 || strchr(input,':')) return 0;
    strcpy_s(path,260,drive!=cwd[0] || *input=='/' || *input=='\\' ? GUEST_ROOT : cwd);
    path[0]=drive;
    strcpy_s(temp,sizeof temp,input);
    for (char *part=strtok_s(temp,"/\\",&ctx);part;part=strtok_s(NULL,"/\\",&ctx)) {
        if (!strcmp(part,".")) continue;
        if (!strcmp(part,"..")) {
            char *last=strrchr(path,'\\');
            if (drive=='D' && !path[3]) return 0;
            if (last==path+2) path[3]=0; else *last=0;
        } else {
            if (strlen(path)+strlen(part)+2>260) return 0;
            if (path[3]) strcat_s(path,260,"\\");
            strcat_s(path,260,part);
        }
    }
    return 1;
}

static WPath roots;
static char optical[MAX_PATH];
const char *w_disc_label;

int w_safe(char *path,int parents)
{
    for (char *p=path+3;;++p) {
        if (*p && *p!='\\') continue;
        char c=*p;
        *p=0;
        DWORD attr=GetFileAttributesA(path);
        if (attr!=INVALID_FILE_ATTRIBUTES && (attr&FILE_ATTRIBUTE_REPARSE_POINT)) return 0;
        if (parents && c && attr==INVALID_FILE_ATTRIBUTES && !CreateDirectoryA(path,NULL)) return 0;
        *p=c;
        if (!c) return 1;
    }
}

static int root(char *dest,const char *path,int volume)
{
    if (!_fullpath(dest,path,MAX_PATH) || dest[1]!=':' || !w_safe(dest,0)) return 0;
    size_t n=strlen(dest);
    while (n>3 && dest[n-1]=='\\') dest[--n]=0;
    return (volume || n>3) && n<MAX_PATH-2;
}

/* Compare long names even if the final save directory has yet to be
 * created. Never create that directory before checking the mount. */
static int separate(const char *disc,const char *save)
{
    char d[MAX_PATH],s[MAX_PATH],parent[MAX_PATH];
    strcpy_s(parent,sizeof parent,save);
    if (GetFileAttributesA(save)==INVALID_FILE_ATTRIBUTES) {
        char *slash=strrchr(parent,'\\');
        if (slash==parent+2) ++slash;
        *slash=0;
    }
    DWORD m=GetLongPathNameA(disc,d,MAX_PATH),n=GetLongPathNameA(parent,s,MAX_PATH);
    if (!m || !n || m>=MAX_PATH || n>=MAX_PATH) return 0;
    if (strlen(parent)<strlen(save)) {
        const char *suffix=save+strlen(parent);
        if (n+strlen(suffix)>=MAX_PATH) return 0;
        strcat_s(s,MAX_PATH,suffix);
        n=(DWORD)strlen(s);
    }
    if (m==3) return _strnicmp(d,s,3)!=0;
    DWORD len=m<n ? m : n;
    return _strnicmp(d,s,len) || (m!=n && d[len]!='\\' && s[len]!='\\');
}

void w_roots(const char *media,const char *save,const char *disc,const char *label)
{
    if (!root(roots.media,media,0) || !root(roots.save,save,0)) w_fail("invalid media or overlay",0);
    if (disc) {
        if (!root(optical,disc,1)) w_fail("invalid CD-ROM root",0);
        DWORD attr=GetFileAttributesA(optical);
        char volume[]={optical[0],':','\\',0};
        if (attr==INVALID_FILE_ATTRIBUTES || !(attr&FILE_ATTRIBUTE_DIRECTORY) ||
            GetDriveTypeA(volume)==DRIVE_REMOTE || !separate(optical,roots.save))
            w_fail("CD-ROM needs a local directory separate from saves",0);
        w_disc_label=label ? label : strrchr(optical,'\\')+1;
        if (!*w_disc_label) w_disc_label="CDROM";
    }
    size_t m=strlen(roots.media),s=strlen(roots.save),n=m<s ? m : s;
    if (!_strnicmp(roots.media,roots.save,n) && (m==s || roots.media[n]=='\\' || roots.save[n]=='\\'))
        w_fail("overlapping media and overlay",0);
    if ((!CreateDirectoryA(roots.save,NULL) && GetLastError()!=ERROR_ALREADY_EXISTS) ||
        !(GetFileAttributesA(roots.save)&FILE_ATTRIBUTE_DIRECTORY))
        w_fail("create overlay",0);
}

int w_hive_path(char path[MAX_PATH],int temp)
{
    int n=snprintf(path,MAX_PATH,"%s\\.w32-registry%s",roots.save,temp ? ".tmp" : "");
    return n>0 && n<MAX_PATH && w_safe(path,0);
}

/* A pre-existing hard link can alias a file outside the overlay even
 * when every component of its path is an ordinary directory. */
int w_private_file(const char *path)
{
    HANDLE file=CreateFileA(path,0,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
                            NULL,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_BACKUP_SEMANTICS,NULL);
    if (file==INVALID_HANDLE_VALUE) return 0;
    BY_HANDLE_FILE_INFORMATION info;
    int ok=GetFileInformationByHandle(file,&info) && info.nNumberOfLinks==1 &&
           !(info.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT);
    CloseHandle(file);
    return ok;
}

static int device(const char *s)
{
    char stem[16]={0};
    size_t n=strcspn(s,".");
    if (n>=sizeof stem) return 0;
    memcpy(stem,s,n);
    return !_stricmp(stem,"nul") || !_stricmp(stem,"aux") || !_stricmp(stem,"con") ||
           !_stricmp(stem,"prn") || (n==4 && (!_strnicmp(stem,"com",3) || !_strnicmp(stem,"lpt",3)));
}

int w_path(WPath *path,const char *guest,int pattern)
{
    *path=roots;
    const char *cwd=w_cwd();
    char full[260];
    int prefix=!_strnicmp(guest,"LOCAL:",6);
    if (prefix) guest+=6;
    if (w_disc_label && (!_strnicmp(guest,"D:",2) ||
        (cwd[0]=='D' && (!guest[0] || guest[1]!=':')))) {
        if (!w_resolve_file(full,guest)) return 0;
        guest=full+2;
        path->disc=1;
        path->save[0]=0;
        strcpy_s(path->media,MAX_PATH,optical);
    } else if (!prefix && cwd[0]=='C' && cwd[3] && guest[0] && guest[1]!=':' && guest[0]!='/' && guest[0]!='\\') {
        if (!w_resolve_file(full,guest)) return 0;
        guest=full;
    }
    if (strspn(guest,"/\\")>1) return 0;
    if (guest[0] && guest[1]==':' && toupper((unsigned char)guest[0])=='C') guest+=2;
    if (strchr(guest,':') || strlen(guest)>=MAX_PATH) return 0;
    char local[MAX_PATH],*ctx=NULL;
    strcpy_s(local,sizeof local,guest);
    for (char *s=strtok_s(local,"/\\",&ctx);s;s=strtok_s(NULL,"/\\",&ctx)) {
        if (!strcmp(s,".")) continue;
        if (strchr(". ",s[strlen(s)-1]) || device(s) || ((!pattern || *ctx) && strpbrk(s,"*?"))) return 0;
        if (!path->disc && !_strnicmp(s,".w32-registry",13)) return 0;
        {
            size_t stem=strcspn(s,".");
            if ((stem && s[stem-1]==' ') || !_stricmp(s,"CONIN$") || !_stricmp(s,"CONOUT$")) return 0;
        }
        if (strlen(path->media)+strlen(s)+2>MAX_PATH || strlen(path->save)+strlen(s)+2>MAX_PATH) return 0;
        if (path->media[3]) strcat_s(path->media,MAX_PATH,"\\");
        strcat_s(path->media,MAX_PATH,s);
        if (path->disc) continue;
        strcat_s(path->save,MAX_PATH,"\\"); strcat_s(path->save,MAX_PATH,s);
    }
    if (path->disc) {
        if (pattern && !strcmp(path->media,optical)) return 0;
        return w_safe(path->media,0);
    }
    return strcmp(path->media,roots.media) && w_safe(path->save,0) && w_safe(path->media,0);
}
