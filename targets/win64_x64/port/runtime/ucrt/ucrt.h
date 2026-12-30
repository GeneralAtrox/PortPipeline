#ifndef W64_UCRT_H
#define W64_UCRT_H
#include "extensions.h"
#include <errno.h>
#include <wchar.h>

typedef struct UThread {
    u64 token,invalid,mbstate,wide_token;
    wchar_t ctime[26];
    u32 error,dos,control;
} UThread;
typedef struct UCrt {
    UThread thread[WORKERS64+1];
    u64 wargv,wenviron,initial[2],env_block,env_vectors;
    u64 exit_table[3],quick[3],tls_exit,invalid,terminate,new_handler;
    u64 signals[23];
    u64 locale_names[6],zones[2],errors[48];
    u32 daylight,timezone,abort_flags,error_mode,mask,new_mode;
    u32 max_streams,console,mode[64],status[64],push[64],alias[64],alias_serial;
    struct {u64 first,end;u32 owner;} ranges[64];
    u64 locale_lock[4],file_lock[64][4];
    u16 ctype[257];
    char locale[32];
    wchar_t wide_locale[32];
} UCrt;

static inline UCrt *uc_state(Machine *m)
{
    return extension(m,X_UCRT,sizeof(UCrt));
}
static inline u64 uc_address(Machine *m,const void *p)
{
    return ARENA64+(u64)((const u8 *)p-m->ram);
}
static inline u64 uc_errno(Machine *m)
{
    if(!m->working) return m->d.scratch+32;
    UCrt *s=uc_state(m);
    return s?uc_address(m,&s->thread[m->working].error):m->d.scratch+32;
}
static inline u64 uc_fail(Machine *m,int code,u64 result)
{
    PUT(uc_errno(m),4,code);
    return result;
}
static inline u64 uc_error(Machine *m,int code)
{
    return uc_fail(m,code,(u32)code);
}
u64 uc_legacy(Machine *,const char *);
u64 uc_encoding(Machine *,const char *);
u64 uc_classification(Machine *,const char *);
u64 uc_multibyte(Machine *,const char *);
u64 uc_core_math(Machine *,const char *);
u64 uc_math(Machine *,const char *);
u64 uc_string(Machine *,const char *);
u64 uc_convert(Machine *,const char *);
void uc_heap_release(Machine *,u64);
u64 uc_heap(Machine *,const char *);
u64 uc_environment(Machine *,const char *);
u64 uc_locale(Machine *,const char *);
u64 uc_runtime(Machine *,const char *);
u64 uc_path(Machine *,const char *);
u64 uc_lock(Machine *,u64,int);
u64 uc_files(Machine *,const char *);
u64 uc_format(Machine *,const char *);
u64 uc_scan(Machine *,const char *);
int uc_range(Machine *,u64,u64,int);
u64 uc_length(Machine *,u64,u64,u32);
u64 uc_widen(Machine *,u64);
#endif
