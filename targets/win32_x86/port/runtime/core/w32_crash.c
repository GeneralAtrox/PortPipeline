/* Last-chance diagnostics only. No per-call work or checkpoint state.
 * Preserve the base host's exception filter for dumps and the stopped screen. */
#include <windows.h>
#include "w32.h"
#include "host.h"

static LPTOP_LEVEL_EXCEPTION_FILTER previous;
static volatile LONG reporting;
static wchar_t destination[MAX_PATH];

static void append(const char *line,DWORD length)
{
    /* A local absolute path, normalized before creating any directories.
     * Don't traverse junctions or follow a link at the final component. */
    wchar_t path[MAX_PATH];
    if (!destination[0]) return;
    memcpy(path,destination,sizeof path);
    for (wchar_t *s=path+3;*s;++s) {
        if (*s!=L'\\') continue;
        *s=0;
        DWORD attr=GetFileAttributesW(path);
        if (attr==INVALID_FILE_ATTRIBUTES) {
            if (!CreateDirectoryW(path,NULL) && GetLastError()!=ERROR_ALREADY_EXISTS) return;
            attr=GetFileAttributesW(path);
        }
        if (!(attr&FILE_ATTRIBUTE_DIRECTORY) || (attr&FILE_ATTRIBUTE_REPARSE_POINT)) return;
        *s=L'\\';
    }
    HANDLE file=CreateFileW(path,FILE_APPEND_DATA,FILE_SHARE_READ|FILE_SHARE_WRITE,NULL,
                            OPEN_ALWAYS,FILE_FLAG_OPEN_REPARSE_POINT,NULL);
    if (file==INVALID_HANDLE_VALUE) return;
    BY_HANDLE_FILE_INFORMATION info;
    if (GetFileType(file)==FILE_TYPE_DISK && GetFileInformationByHandle(file,&info) &&
        !(info.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT)) {
        DWORD written;
        WriteFile(file,line,length,&written,NULL);
        FlushFileBuffers(file);
    }
    CloseHandle(file);
}

void w_diagnostic(const char *why,u32 va,u32 code)
{
    if (InterlockedExchange(&reporting,1)) return;
    const WThread *t=w_thread;
    char line[768];
    int n=snprintf(line,sizeof line,
        "W32 fault %.320s VA=%08x slot/token=%08x caller=%08x target=%08x thread=%u ESP=%08x"
        " ms=%u frames=%u fault_pc=%08x ret=%08x code=%08x\n",
        why ? why : "unknown",va,t ? t->token : 0,t ? t->site : 0,t ? t->target : 0,
        t ? t->tid : 0,t ? t->cpu.esp : 0,w_ms,w_frames,t ? t->fault_pc : 0,t ? t->ret : 0,code);
    if (n<=0 || n>=(int)sizeof line) return;
    for (int i=0;i<n-1;++i) if ((unsigned char)line[i]<32) line[i]=' ';
    /* Do not wait on a CRT stream lock held by a faulting thread. */
    DWORD written;
    WriteFile(GetStdHandle(STD_ERROR_HANDLE),line,(DWORD)n,&written,NULL);
    append(line,(DWORD)n);
}

static LONG WINAPI unhandled(EXCEPTION_POINTERS *ep)
{
    const WThread *t=w_thread;
    u32 va=t ? (t->fault_pc ? t->fault_pc : t->target) : 0;
    w_diagnostic("unhandled host exception",va,ep->ExceptionRecord->ExceptionCode);
    return previous ? previous(ep) : EXCEPTION_CONTINUE_SEARCH;
}

void w_crash_init(void)
{
    previous=SetUnhandledExceptionFilter(unhandled);
    char fallback[4*MAX_PATH];
    const char *name=host_arg("--crash-log");
    if (!name) {
        int n=snprintf(fallback,sizeof fallback,"%s\\logs\\w32_crash.log",host_data_folder());
        if (n<=0 || n>=(int)sizeof fallback) return;
        name=fallback;
    }
    wchar_t path[MAX_PATH];
    if (!*name || !MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,name,-1,path,MAX_PATH)) return;
    DWORD n=GetFullPathNameW(path,MAX_PATH,destination,NULL);
    if (n<4 || n>=MAX_PATH || destination[1]!=L':' || destination[2]!=L'\\' ||
        wcschr(destination+3,L':')) destination[0]=0;
}

void w_fail(const char *why,u32 va)
{
    w_diagnostic(why,va,3);
    exit(3);
}
