/* Synchronous NT file operations use the same sandboxed guest FILE slots. */
#include "w64.h"
#define INVALID_HANDLE_NT 0xc0000008u
#define INVALID_PARAMETER_NT 0xc000000du
#define SHORT_NT 0xc0000004u
#define UNSUPPORTED_NT 0xc00000bbu
#define DENIED_NT 0xc0000022u

static u32 dos_error(u32 status)
{
    switch(status){
    case 0:return 0;
    case INVALID_HANDLE_NT:return 6;
    case INVALID_PARAMETER_NT:return 87;
    case SHORT_NT:return 24;
    case UNSUPPORTED_NT:return 50;
    case DENIED_NT:return 5;
    case 0xc0000003u:return 87;
    case 0xc0000034u:return 2;
    case 0xc000003au:return 3;
    case 0xc0000011u:return 38;
    case 0xc000007fu:return 112;
    case 0x103:return 997;
    default:return 317;
    }
}

static u32 query(Machine *m,FILE *f,u64 *bytes)
{
    u64 out=A(2);
    u32 kind=U(4),n=kind==14?8:kind==5?24:0;
    if(!n) return 0xc0000003u;
    if(U(3)<n) return SHORT_NT;
    if(!w_try_ptr(m,out,n,1)) return INVALID_PARAMETER_NT;
    s64 pos=_ftelli64(f);
    if(pos<0) return INVALID_PARAMETER_NT;
    if(kind==14) PUT(out,8,pos);
    else{
        if(_fseeki64(f,0,SEEK_END)) return INVALID_PARAMETER_NT;
        s64 length=_ftelli64(f);
        if(_fseeki64(f,pos,SEEK_SET) || length<0) return INVALID_PARAMETER_NT;
        PUT(out,8,((u64)length+4095)&~4095ull);PUT(out+8,8,length);PUT(out+16,8,1);
    }
    *bytes=n;return 0;
}
static u32 write_file(Machine *m,FILE *f,u64 *bytes)
{
    if(A(1) || A(2) || A(3) || A(8)) return UNSUPPORTED_NT;
    if(!m->d.writable[(A(0)-m->d.streams)/32]) return DENIED_NT;
    u32 n=U(6);
    const void *data=w_try_ptr(m,A(5),n,0);
    if(n && !data) return INVALID_PARAMETER_NT;
    if(A(7)){
        if(!w_try_ptr(m,A(7),8,0)) return INVALID_PARAMETER_NT;
        s64 off=(s64)GET(A(7),8);
        if(off< -2 || (off!= -2 && _fseeki64(f,off<0?0:off,off<0?SEEK_END:SEEK_SET)))
            return INVALID_PARAMETER_NT;
    }
    *bytes=n?fwrite(data,1,n,f):0;
    return *bytes==n?0:0xc000007fu;
}
u64 w_nt_file(Machine *m,const char *name)
{
    if(IS("NtClose")) return w_core(m,"CloseHandle")?0:INVALID_HANDLE_NT;
    if(IS("NtQueryVirtualMemory")){
        u64 out=A(3),len=A(4),written=A(5);
        if(A(0)!=BAD64) return INVALID_HANDLE_NT;
        if(U(2)) return 0xc0000003u;
        if(len<48) return SHORT_NT;
        if(!w_try_ptr(m,out,48,1) || (written && !w_try_ptr(m,written,8,1))) return INVALID_PARAMETER_NT;
        m->cpu.rcx=A(1);m->cpu.rdx=out;m->cpu.r8=48;
        u64 size=w_virtual(m,"VirtualQuery");
        if(written) PUT(written,8,size);
        return size?0:INVALID_PARAMETER_NT;
    }
    if(IS("NtCreateFile") || IS("NtDeviceIoControlFile")){
        /* Object-manager paths and raw device requests never reach the host. */
        u64 block=A(IS("NtCreateFile")?3:4);
        if(!w_try_ptr(m,block,16,1)) return INVALID_PARAMETER_NT;
        PUT(block,8,UNSUPPORTED_NT);PUT(block+8,8,0);
        return UNSUPPORTED_NT;
    }
    if(IS("RtlNtStatusToDosError")) return dos_error(U(0));
    int write=IS("NtWriteFile");
    u64 io=A(write?4:1),bytes=0;
    if(!w_try_ptr(m,io,16,1)) return INVALID_PARAMETER_NT;
    FILE *f=w_file(m,A(0));
    u32 status=!f || A(0)<m->d.streams+96 || m->d.open[(A(0)-m->d.streams)/32]>2?INVALID_HANDLE_NT:
               write?write_file(m,f,&bytes):query(m,f,&bytes);
    PUT(io,8,status);PUT(io+8,8,bytes);return status;
}
