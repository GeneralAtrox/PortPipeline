/* PE names are exact. Core calls below share the same guest state whenever
   the link plan includes a UCRT extension. No pointer is saved in host TLS. */
#include "ucrt.h"

Service uc_shared(const char *name)
{
    if(!strncmp(name,"__stdio_common_",15)) return uc_format;
    if(IS("getenv") || IS("_wgetenv") || IS("_putenv") || IS("_putenv_s") ||
       IS("__p__environ") || IS("_initialize_narrow_environment")) return uc_environment;
    if(IS("signal") || IS("terminate") || IS("_errno") || IS("__doserrno") || IS("_onexit") || IS("_crt_atexit") ||
       IS("_initialize_onexit_table") || IS("_register_onexit_function") ||
       IS("_execute_onexit_table") || IS("_register_thread_local_exe_atexit_callback") ||
       IS("_cexit") || IS("exit") || IS("_set_invalid_parameter_handler") ||
       IS("_initterm") || IS("_initterm_e") || IS("_beginthreadex") || IS("_endthreadex") ||
       IS("_configure_narrow_argv") || IS("_set_fmode") || IS("__sys_nerr")) return uc_runtime;
    if(IS("setlocale")) return uc_locale;
    if(IS("sin") || IS("cos") || IS("tan") || IS("asin") || IS("acos") || IS("atan") ||
       IS("atan2") || IS("pow") || IS("exp") || IS("log") || IS("sqrt") || IS("fmod") ||
       IS("floor") || IS("ceil") || IS("frexp") || IS("log10") || IS("sqrtf")) return uc_core_math;
    if(IS("_aligned_malloc") || IS("_aligned_free") || IS("_set_new_mode") ||
       IS("malloc") || IS("calloc") || IS("free") || IS("realloc")) return uc_heap;
    if(IS("wcscpy_s") || IS("strlen") || IS("wcslen") || IS("strcmp") ||
       IS("memmove") || IS("memcpy") || IS("memset") || IS("memcmp")) return uc_string;
    if(IS("strtod") || IS("strtol") || IS("strtoll") || IS("strtoul") || IS("strtoull")) return uc_convert;
    if(IS("fgetc") || IS("getc") || IS("ungetc") || IS("fgets") || IS("fflush")) return uc_files;
    if(IS("_open") || IS("_wopen") || IS("_close") || IS("_read") || IS("_write") ||
       IS("fopen") || IS("_wfopen") || IS("fclose") || IS("fseek") || IS("_fseeki64") ||
       IS("feof") || IS("ferror") || IS("clearerr") || IS("rewind") || IS("fread") || IS("fwrite")) return uc_files;
    return NULL;
}

u64 w_ucrt(Machine *m,const char *name)
{
    /* Only exact private exports are admitted by the generator. */
    int facade=!strncmp(name,"_o_",3);
    if(facade) name+=3;
    static const struct {const char *symbol;Service handler;} table[]={
#define UC(group,symbol,fn) {#symbol,uc_##fn},
#include "api.inc"
#undef UC
    };
    for(size_t j=0;j<sizeof table/sizeof *table;j++)
        if(!strcmp(name,table[j].symbol)) return table[j].handler(m,name);
    if(facade) return w_core(m,name);
    return uc_fail(m,EINVAL,BAD64);
}

/* Probe before parsing guest-controlled sizes and va_list slots. Accesses
   still use the core map for permission enforcement and dirty-page marks. */
int uc_range(Machine *m,u64 a,u64 n,int write)
{
    if(!a) return 0;
    if(a>=ARENA64 && a<m->d.brk && n<=m->d.brk-a){
        if(m->d.restricted)
            for(u64 p=(a-ARENA64)&~4095ull;p<a-ARENA64+n;p+=4096)
                if(!w_permits(m,p,write)) return 0;
        return 1;
    }
    u64 off=a-m->base;
    if(off>=m->p->length || n>m->p->length-off) return 0;
    if(!write && off+n<=4096) return 1;
    for(u32 i=0;i<m->p->nsec;i++){
        const WSection *s=m->p->sections+i;
        if(off>=s->start && off<s->end && n<=s->end-off &&
           (s->flags&(write?0x80000000u:0x40000000u))) return 1;
    }
    return 0;
}

u64 uc_length(Machine *m,u64 a,u64 limit,u32 step)
{
    for(u64 i=0;i<limit;i++){
        if(!uc_range(m,a+i*step,step,0)) return BAD64;
        if(!GET(a+i*step,step)) return i;
    }
    return limit;
}
