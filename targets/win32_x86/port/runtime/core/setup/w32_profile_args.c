/* Official play derives all guest and media defaults from the signed runner. */
#include "w32_setup.h"
#include "host.h"

static int clean_options(const char *save,const char *data)
{
    int argc;
    char *const *argv=host_args(&argc);
    unsigned saves=0,discs=0,assets=0,logs=0;
    for (int i=1;i<argc;i++) {
        const char *a=argv[i],*v=i+1<argc ? argv[i+1] : NULL;
        if (!strcmp(a,"--image") || !strcmp(a,"--media") || !strcmp(a,"--save") ||
            !strcmp(a,"--cdrom") || !strcmp(a,"--cdrom-label") || !strcmp(a,"--sim-hz")) return 0;
        if (!strcmp(a,"--log")) {
            char path[MAX_PATH],expected[MAX_PATH];
            if (++logs>1 || !pc_path(path,v) || !pc_join(expected,data,"logs/port.log") ||
                _stricmp(path,expected)) return 0;
        }
        if (!strcmp(a,"--assets") && (!v || ++assets>1)) return 0;
        if (!strcmp(a,"--disc") && ++discs>1) return 0; /* host's synthetic image */
        if (!strcmp(a,"--save-dir")) {
            char candidate[MAX_PATH];
            if (++saves>1 || !pc_path(candidate,v) || _stricmp(candidate,save)) return 0;
        }
        if (!strcmp(a,"--install-key") && (!v || strcmp(v,pc_profile.key))) return 0;
        if (!strcmp(a,"--guest-args") && (!v || strcmp(v,pc_profile.tail))) return 0;
        if (!strcmp(a,"--addons") && (!v || strcmp(v,"off"))) return 0;
    }
    return assets==1;
}

/* Called before the host creates its data directory or rotates any logs. */
int port_content_paths(const char *assets,const char *data)
{
    char a[MAX_PATH],b[MAX_PATH],logs[MAX_PATH],checked[MAX_PATH];
    return pc_path(a,assets) && pc_path(b,data) && pc_separate(a,b) &&
        pc_join(logs,b,"logs") && pc_path(checked,logs);
}

int pc_play(PcPlay *play)
{
    char path[MAX_PATH],root[MAX_PATH],data[MAX_PATH];
    DWORD n=GetModuleFileNameA(NULL,path,MAX_PATH);
    if (!n || n>=MAX_PATH) return 0;
    char *leaf=strrchr(path,'\\');
    if (!leaf || (size_t)(leaf+1-path)+sizeof "guest-args.txt">MAX_PATH) return 0;
    strcpy_s(leaf+1,MAX_PATH-(size_t)(leaf+1-path),"guest-args.txt");
    if (GetFileAttributesA(path)!=INVALID_FILE_ATTRIBUTES || GetLastError()!=ERROR_FILE_NOT_FOUND) return 0;
    if (!pc_path(root,host_arg("--assets")) || !pc_path(data,host_data_folder()) ||
        !pc_separate(root,data) || !pc_join(play->save,data,"saves") || !pc_path(path,play->save) ||
        !clean_options(play->save,data) || !pc_join(play->image,root,"image.bin") ||
        !pc_join(play->media,root,"media") || !pc_join(play->disc,root,"disc") ||
        pc_verify(root)) return 0;
    if (!CreateDirectoryA(data,NULL) && GetLastError()!=ERROR_ALREADY_EXISTS) return 0;
    play->label=pc_profile.label;
    return 1;
}
