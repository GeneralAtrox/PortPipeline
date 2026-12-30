/* No host process, thread, signal or exit registrations. Callback addresses
   are guest PCs, including those in the three-pointer onexit ABI. */
#include "ucrt.h"
#include <float.h>

static int add_exit(Machine *m,u64 table,u64 fn)
{
    if(!fn || !uc_range(m,table,24,1)) return 0;
    u64 first=GET(table,8),end=GET(table+8,8),limit=GET(table+16,8);
    if(end<first || end>limit || limit-first>65536 || ((limit|end|first)&7)) return 0;
    if(end==limit){
        u64 n=end-first;
        if(n==65536) return 0;
        u64 cap=n?2*n:128;
        u64 ptr=first?w_resize(m,first,cap):w_alloc(m,cap);
        if(!ptr) return 0;
        PUT(table,8,ptr);PUT(table+16,8,ptr+cap);
        end=ptr+n;
    }
    PUT(end,8,fn);PUT(table+8,8,end+8);
    return 1;
}

static u64 run_exit(Machine *m,u64 table)
{
    if(!uc_range(m,table,24,1)) return BAD64;
    while(!m->stopped){
        u64 first=GET(table,8),end=GET(table+8,8);
        if(end<first || end-first>65536 || ((end-first)&7)) return BAD64;
        if(end==first){
            memset(M(table,24),0,24);
            if(first) uc_heap_release(m,first);
            return 0;
        }
        u64 fn=GET(end-8,8);
        PUT(table+8,8,end-8);
        if(fn) w_call(m,fn,0,0,0,0);
    }
    return 0;
}

static u64 thread(Machine *m,const char *name,UCrt *s)
{
    if(IS("_endthread") || IS("_endthreadex")){
        u32 result=IS("_endthread")?0:U(0);
        if(m->working) m->yielded=2;
        else{m->stopped=1;m->status=(int)result;}
        return result;
    }
    int ex=IS("_beginthreadex");
    u64 fn=A(ex?2:0),arg=A(ex?3:2),out=ex?A(5):0;
    if(!fn || (out && !uc_range(m,out,4,1))) return uc_fail(m,EINVAL,ex?0:BAD64);
    u64 h=w_spawn(m,fn,arg);
    if(!h) return uc_fail(m,EAGAIN,ex?0:BAD64);
    for(u32 i=0;i<WORKERS64;i++) if(m->d.jobs[i].handle==h){
        memset(&s->thread[i+1],0,sizeof(UThread));
        m->d.jobs[i].suspended=ex && (U(4)&4);
        if(out) PUT(out,4,i+2);
        break;
    }
    return h;
}

static u64 control(Machine *m,const char *name,UThread *t)
{
    XbCpu *fp=&m->cpu.fp;
    if(IS("_fpreset")){fp->fcw=0x37f;fp->mxcsr=0x1f80;t->control=0;return 0;}
    if(IS("__fpe_flt_rounds")){
        static const u32 rounding[]={1,3,2,0};
        return rounding[(fp->mxcsr>>13)&3];
    }
    const u32 bits[]={_EM_INVALID,_EM_DENORMAL,_EM_ZERODIVIDE,_EM_OVERFLOW,_EM_UNDERFLOW,_EM_INEXACT};
    if(IS("_clearfp")){
        u32 status=0;
        for(u32 i=0;i<6;i++) if(fp->mxcsr&(1u<<i)) status|=bits[i];
        fp->mxcsr&=~63u;return status;
    }
    int legacy=IS("_controlfp");
    u32 mask=legacy?U(1)&~_EM_DENORMAL:U(2),value=legacy?U(0):U(1),next=(fp->mxcsr>>5)&_MCW_RC;
    if(mask&(_MCW_PC|_MCW_IC)) return uc_error(m,EINVAL);
    for(u32 i=0;i<6;i++) if(fp->mxcsr&(128u<<i)) next|=bits[i];
    next|=t->control&_MCW_DN;
    next=(next&~mask)|(value&mask);
    fp->mxcsr=(fp->mxcsr&63)|((next&_MCW_RC)<<5);
    for(u32 i=0;i<6;i++) if(next&bits[i]) fp->mxcsr|=128u<<i;
    if((next&_MCW_DN)==_DN_FLUSH) fp->mxcsr|=0x8040;
    t->control=next;
    if(legacy) return next;
    if(A(0)) PUT(A(0),4,next);
    return 0;
}

static const char *error_text(int n)
{
    switch(n){
    case 0:return "No error";
    case ENOENT:return "No such file or directory";
    case EBADF:return "Bad file descriptor";
    case ENOMEM:return "Not enough space";
    case EACCES:return "Permission denied";
    case EINVAL:return "Invalid argument";
    case ERANGE:return "Result too large";
    case EDOM:return "Domain error";
    default:return "Unknown error";
    }
}

u64 uc_runtime(Machine *m,const char *name)
{
    if(IS("__intrinsic_setjmpex")){
        if(!uc_range(m,A(0),256,1)) return uc_fail(m,EINVAL,BAD64);
        return w_jump(m,name);
    }
    u64 a=A(0),b=A(1);
    UCrt *s=uc_state(m);
    if(!s) return uc_fail(m,ENOMEM,BAD64);
    UThread *t=&s->thread[m->working];
    if(IS("_errno")) return uc_errno(m);
    if(IS("__doserrno")) return uc_address(m,&t->dos);
    if(IS("system") || IS("_wsystem") || strstr(name,"spawn") || strstr(name,"execv") ||
       IS("_cwait") || IS("_popen") || IS("_wpopen")){
        t->dos=5;return uc_fail(m,EACCES,BAD64);
    }
    if(IS("__p___wargv")){s->wargv=m->d.wargv;return uc_address(m,&s->wargv);}
    if(IS("_configure_narrow_argv") || IS("_configure_wide_argv")) return U(0)<=2?0:uc_error(m,EINVAL);
    if(IS("_set_fmode")){PUT(m->d.scratch+40,4,a);return 0;}
    if(IS("_initterm") || IS("_initterm_e")){
        if(b<a || ((b-a)&7) || (a!=b && !uc_range(m,a,b-a,0))) return uc_fail(m,EINVAL,1);
        for(;a<b && !m->stopped;a+=8){
            u64 fn=GET(a,8);
            if(fn){
                u32 result=(u32)w_call(m,fn,0,0,0,0);
                if(result && IS("_initterm_e")) return result;
            }
        }
        return 0;
    }
    if(IS("_beginthread") || IS("_beginthreadex") || IS("_endthread") || IS("_endthreadex"))
        return thread(m,name,s);
    u64 table=uc_address(m,s->exit_table);
    if(IS("_crt_at_quick_exit")) return add_exit(m,uc_address(m,s->quick),a)?0:BAD64;
    if(IS("_Exit")){m->stopped=1;m->status=(int)a;return 0;}
    if(IS("_resetstkoflw")) return 0; /* No guard-page recovery. */
    if(IS("_controlfp") || IS("_clearfp")) return control(m,name,t);
    if(IS("_initialize_onexit_table")){
        if(!uc_range(m,a,24,1)) return BAD64;
        if(GET(a,8)==GET(a+16,8)) memset(M(a,24),0,24);
        return 0;
    }
    if(IS("_register_onexit_function")) return add_exit(m,a,b)?0:BAD64;
    if(IS("_execute_onexit_table")) return run_exit(m,a);
    if(IS("_register_thread_local_exe_atexit_callback")){s->tls_exit=a;return 0;}
    if(IS("_crt_atexit") || IS("_onexit")){
        int ok=add_exit(m,table,a);
        return IS("_onexit")?(ok?a:0):(ok?0:BAD64);
    }
    if(IS("_cexit") || IS("exit")){
        u64 fn=s->tls_exit;s->tls_exit=0;
        if(fn) w_call(m,fn,0,0,0,0);
        run_exit(m,table);
        if(IS("exit")){m->stopped=1;m->status=(int)a;}
        return 0;
    }
    if(IS("_fpreset") || IS("__fpe_flt_rounds") || IS("_controlfp_s")) return control(m,name,t);
    if(IS("_set_abort_behavior")){
        u32 old=s->abort_flags;s->abort_flags=(old&~U(1))|(U(0)&U(1));return old;
    }
    if(IS("_set_error_mode")){
        u32 old=s->error_mode;if(a!=3) s->error_mode=U(0);return old;
    }
    if(IS("set_terminate") || IS("_set_thread_local_invalid_parameter_handler") ||
       IS("_set_invalid_parameter_handler")){
        u64 *slot=IS("set_terminate")?&s->terminate:IS("_set_invalid_parameter_handler")?&s->invalid:&t->invalid;
        u64 old=*slot;*slot=a;return old;
    }
    if(IS("__sys_nerr")){PUT(m->d.scratch+104,4,48);return m->d.scratch+104;}
    if(IS("__sys_errlist")){
        for(int j=0;j<48;j++) if(!s->errors[j]){
            const char *msg=error_text(j);
            s->errors[j]=w_copy(m,msg,strlen(msg)+1);
        }
        return uc_address(m,s->errors);
    }
    if(IS("strerror_s")){
        if(!a || !b) return uc_error(m,EINVAL);
        const char *msg=error_text((int)A(2));
        size_t len=strlen(msg);
        if(len>=b) len=b-1;
        memcpy(M(a,len+1),msg,len);PUT(a+len,1,0);return 0;
    }
    if(IS("_invalid_parameter_noinfo") || IS("_invalid_parameter_noinfo_noreturn")){
        u64 fn=t->invalid?t->invalid:s->invalid;
        if(fn){w_call(m,fn,0,0,0,0);if(IS("_invalid_parameter_noinfo")) return 0;}
    }
    if(IS("signal") || IS("raise")){
        if(a!=2 && a!=4 && a!=6 && a!=8 && a!=11 && a!=15 && a!=22) return uc_fail(m,EINVAL,BAD64);
        u64 handler=s->signals[a];
        if(IS("signal")){s->signals[a]=b;return handler;}
        if(handler==1) return 0;
        if(handler){
            s->signals[a]=0;
            w_call(m,handler,a,0,0,0);return 0;
        }
    }
    if(IS("terminate") && s->terminate){
        u64 fn=s->terminate;s->terminate=0;w_call(m,fn,0,0,0,0);
    }
    m->stopped=1;m->status=3;return 0;
}
