/* Installation never invokes a guest loader. Commit the assets directory
 * before publishing the launcher's installation record. */
#include "w32_setup.h"

typedef struct {
    char path[MAX_PATH],root[MAX_PATH];
    const PcFile *identity;
    int iso;
} Source;

static const PcFile *anchor(void) { return pc_profile.files+pc_profile.plan[0].file; }

static int identify(Source *s,const char *input,const char *work,int disc)
{
    if (!input || !*input) return 4;
    if (!pc_path(s->path,input)) return 5;
    DWORD attr=GetFileAttributesA(s->path);
    if (attr==INVALID_FILE_ATTRIBUTES) return 4;
    strcpy_s(s->root,sizeof s->root,s->path);
    if (attr&FILE_ATTRIBUTE_DIRECTORY) {
        if (!disc && !pc_join(s->path,s->root,w_exe)) return 5;
    } else if (strrchr(s->path,'.') && !_stricmp(strrchr(s->path,'.'),".iso")) {
        s->iso=1;
        s->identity=disc ? &pc_profile.optical : &pc_profile.iso;
        if (!s->identity->sha) return 5;
    } else {
        char *leaf=strrchr(s->root,'\\');
        if (disc || !leaf || _stricmp(leaf+1,w_exe)) return 5;
        if (leaf==s->root+2) leaf++;
        *leaf=0;
    }
    if (!pc_separate(work,s->root)) return 5;
    if (!disc && !s->iso) s->identity=anchor();
    return s->identity ? pc_hash(s->path,s->identity) : 0;
}

static int stage(const Source *s,const char *dst,int disc)
{
    int code=s->iso ? pc_extract(s->path,s->identity,dst,disc) : pc_stage(s->root,dst,disc);
    if (code || !s->identity) return code;
    return pc_hash(s->path,s->identity);
}

/* Only two canonical receipt forms can be emitted for this edition. Compare
 * bytes to reject duplicate keys, unknown fields and paths without a JSON parser. */
static size_t receipt(char text[2048],int iso)
{
    const PcProfile *p=&pc_profile;
    const char *label=p->label;
    int n=snprintf(text,2048,"{\"schema\":1,\"game\":\"%s\",\"edition\":\"%s\","
        "\"recipeRevision\":\"%s\",\"sourceKind\":\"%s\",\"sourceSha256\":\"%s\","
        "\"manifestSha256\":\"%s\",\"imageSha256\":\"%s\"%s%s%s}\n",
        p->game,p->edition,p->revision,iso ? "iso" : "folder",iso ? p->iso.sha : anchor()->sha,
        p->manifest,p->image,label ? ",\"discRoot\":\"disc\",\"discLabel\":\"" : "",
        label ? label : "",label ? "\"" : "");
    return n>0 && n<2048 ? (size_t)n : 0;
}

static int write_receipt(const char *root,int iso)
{
    char text[2048],path[MAX_PATH];
    size_t n=receipt(text,iso);
    FILE *f=NULL;
    if (!n || !pc_join(path,root,"pc-content.json") || fopen_s(&f,path,"wbx")) return 1;
    int ok=fwrite(text,1,n,f)==n;
    return fclose(f) || !ok ? 1 : 0;
}

int pc_verify(const char *root)
{
    const PcProfile *p=&pc_profile;
    char path[MAX_PATH],text[2048],expected[2048];
    FILE *f=NULL;
    if (!pc_join(path,root,"pc-content.json") || !pc_plain(path) || fopen_s(&f,path,"rb")) return 4;
    size_t len=fread(text,1,sizeof text,f);
    int err=ferror(f);
    fclose(f);
    if (err) return 4;
    if (!len || !((len==receipt(expected,0) && !memcmp(text,expected,len)) ||
        (p->iso.sha && len==receipt(expected,1) && !memcmp(text,expected,len)))) return 5;
    PcFile bundle={"image.bin",p->length,p->image};
    if (!pc_join(path,root,bundle.path)) return 5;
    int code=pc_hash(path,&bundle);
    return code ? code : pc_inventory(root);
}

static int fresh(const char *work)
{
    if (CreateDirectoryA(work,NULL)) return 1;
    if (GetLastError()!=ERROR_ALREADY_EXISTS) return 0;
    char pattern[MAX_PATH];
    if (snprintf(pattern,sizeof pattern,"%s\\*",work)>=MAX_PATH) return 0;
    WIN32_FIND_DATAA fd;
    HANDLE h=FindFirstFileA(pattern,&fd);
    if (h==INVALID_HANDLE_VALUE) return 0;
    int ok=1;
    do {
        if (strcmp(fd.cFileName,".") && strcmp(fd.cFileName,"..")) { ok=0; break; }
    } while (FindNextFileA(h,&fd));
    if (GetLastError()!=ERROR_NO_MORE_FILES) ok=0;
    FindClose(h);
    return ok;
}

static int setup(const char *input,const char *folder)
{
    const PcProfile *p=&pc_profile;
    const char *cd=host_arg("--cdrom"),*label=host_arg("--cdrom-label");
    if ((!p->label && cd) || (label && (!cd || !p->label || strcmp(label,p->label)))) return 5;
    char work[MAX_PATH],pending[MAX_PATH],assets[MAX_PATH],tmp[MAX_PATH];
    if (!pc_path(work,folder) || strlen(work)<=3 || !pc_join(pending,work,"assets.pending") ||
        !pc_join(assets,work,"assets") || !pc_join(tmp,work,"installation.json.tmp")) return 1;
    Source source={0},optical={0};
    int code=identify(&source,input,work,0);
    if (!code && p->label) code=identify(&optical,cd,work,1);
    if (code) return code;

    ULARGE_INTEGER available;
    uint64_t need=p->length+65536ull;
    for (u32 i=0;i<p->count;i++) need+=p->files[i].length+4096;
    if (!fresh(work) || !GetDiskFreeSpaceExA(work,&available,NULL,NULL) ||
        available.QuadPart<need || !CreateDirectoryA(pending,NULL)) return 1;
    code=stage(&source,pending,0);
    if (!code && p->label) code=stage(&optical,pending,1);
    if (!code) code=pc_bundle(pending);
    if (!code) code=write_receipt(pending,source.iso);
    if (!code) code=pc_verify(pending);
    if (!code && !MoveFileExA(pending,assets,MOVEFILE_WRITE_THROUGH)) code=1;
    if (code) { pc_remove(pending); return code; }
    code=port_install_record(work,"assets");
    if (code) {
        DeleteFileA(tmp);
        pc_remove(assets);
    }
    return code;
}

int pc_install(const char *source,const char *work,const char *assets)
{
    const PcProfile *p=&pc_profile;
    if (strcmp(w_loaded_sha,p->image) || strcmp(anchor()->sha,w_sha) ||
        strcmp(anchor()->path+6,w_exe)) return port_install_fail(5,"runner and profile disagree");
    int argc;
    char *const *argv=host_args(&argc);
    unsigned cd=0,label=0;
    for (int i=1;i<argc;i++) {
        if (!strcmp(argv[i],"--cdrom")) cd++;
        else if (!strcmp(argv[i],"--cdrom-label")) label++;
        else continue;
        if (assets || cd>1 || label>1 || i+1==argc || !*argv[i+1] || !strncmp(argv[i+1],"--",2))
            return port_install_fail(5,"invalid optical arguments");
    }
    char root[MAX_PATH];
    int code=assets ? (pc_path(root,assets) ? pc_verify(root) : 5) : setup(source,work);
    if (!code) return 0;
    return port_install_fail(code,"%s",code==4 ? "missing or unreadable required PC content" :
        code==5 ? "unsupported edition, unsafe path or mismatched PC content" :
        "cannot stage PC assets in a fresh local work folder");
}
