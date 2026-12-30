/* Single XP SP3 guest profile for PE32, system CRT and hardware detection. */
#include "w32_files.h"
#include <windows.h>

enum { MAJOR_OS=5, MINOR_OS=1, BUILD_OS=2600, SERVICE_PACK=3 };

void w_platform_init(void)
{
    wr32(w_crt_export("_osver"),BUILD_OS);
    wr32(w_crt_export("_winmajor"),MAJOR_OS);
    wr32(w_crt_export("_winminor"),MINOR_OS);
}

static u32 version_info(u32 p,int wide)
{
    u32 base=wide ? 276 : 148;
    if (!p || (rd32(p)!=base && rd32(p)!=base+8)) return w_error(122);
    memset(w_ptr(p+4,rd32(p)-4,1),0,rd32(p)-4);
    wr32(p+4,MAJOR_OS); wr32(p+8,MINOR_OS); wr32(p+12,BUILD_OS); wr32(p+16,VER_PLATFORM_WIN32_NT);
    if (wide) memcpy(w_ptr(p+20,30,1),L"Service Pack 3",30);
    else memcpy(w_ptr(p+20,15,1),"Service Pack 3",15);
    if (rd32(p)>base) {
        wr16(p+base,SERVICE_PACK);
        wr8(p+base+6,VER_NT_WORKSTATION);
    }
    return 1;
}

static int compare(u32 x,u32 y,u32 op)
{
    switch (op) {
    case VER_EQUAL: return x==y;
    case VER_GREATER: return x>y;
    case VER_GREATER_EQUAL: return x>=y;
    case VER_LESS: return x<y;
    case VER_LESS_EQUAL: return x<=y;
    default: return 0;
    }
}

static u32 verify(const u32 *a,int wide)
{
    u32 p=a[0],mask=a[1],base=wide ? 276 : 148;
    if (!p || rd32(p)!=base+8 || !mask || mask>255) return w_error(87);
    u32 actual[]={MINOR_OS,MAJOR_OS,BUILD_OS,2,0,SERVICE_PACK,0,VER_NT_WORKSTATION};
    u32 requested[]={rd32(p+8),rd32(p+4),rd32(p+12),rd32(p+16),rd16(p+base+2),
                     rd16(p+base),rd16(p+base+4),rd8(p+base+6)};
    /* Hierarchical fields compare as a tuple. Equal prefixes defer a strict
     * comparison until the last requested component. */
    const u32 order[]={1,0,5,4,2,3,6,7};
    int decided=0;
    for (u32 i=0;i<8;++i) {
        u32 k=order[i],op=(a[2]>>(3*k))&7;
        if (!(mask&(1u<<k))) continue;
        if (k==6) {
            if (op!=VER_AND && op!=VER_OR) return w_error(87);
            if (requested[k]) return w_error(ERROR_OLD_WIN_VERSION);
            continue;
        }
        if (!op || op>VER_LESS_EQUAL) return w_error(87);
        if (i<4) {
            if (decided) continue;
            if (actual[k]==requested[k] && i<3) {
                u32 j=i+1;
                while (j<4 && !(mask&(1u<<order[j]))) ++j;
                if (j<4) continue;
            }
            decided=1;
        }
        if (!compare(actual[k],requested[k],op)) return w_error(ERROR_OLD_WIN_VERSION);
    }
    return 1;
}

static u32 drive(WApi api,const u32 *a)
{
    int wide=api==A_GetDriveTypeW || api==A_GetVolumeInformationW ||
             api==A_GetDiskFreeSpaceW || api==A_GetDiskFreeSpaceExW;
    u32 p=a[0],ch=p ? (wide ? rd16(p) : rd8(p)) : 0;
    u32 next=ch ? (wide ? rd16(p+2) : rd8(p+1)) : 0;
    int disc=w_disc_label && (next==':' ? (ch|32)=='d' : w_cwd()[0]=='D');
    int invalid=(!disc && next==':' && (ch|32)!='c') || (ch=='\\' && next=='\\');
    if (api==A_GetDriveTypeA || api==A_GetDriveTypeW) return invalid ? DRIVE_NO_ROOT_DIR : disc ? DRIVE_CDROM : DRIVE_FIXED;
    if (invalid) return w_error(ERROR_INVALID_DRIVE);
    /* 32 GiB disk, 16 GiB + 1 GiB free. Keep a positive low DWORD for
     * callers using legacy 32-bit byte counts. */
    /* 700 MiB logical disc. Capacity never depends on the host volume. */
    const u32 free_clusters=disc ? 0 : 17u<<18,total_clusters=disc ? 700u<<9 : 32u<<18;
    if (api==A_GetDiskFreeSpaceA || api==A_GetDiskFreeSpaceW) {
        u32 fields[]={disc ? 1u : 8u,disc ? 2048u : 512u,free_clusters,total_clusters};
        for (u32 i=0;i<4;++i) if (a[i+1]) wr32(a[i+1],fields[i]);
    } else if (api==A_GetDiskFreeSpaceExA || api==A_GetDiskFreeSpaceExW) {
        for (u32 i=1;i<=3;++i) if (a[i]) {
            u64 bytes=(u64)(i==2 ? total_clusters : free_clusters)*(disc ? 2048u : 4096u);
            memcpy(w_ptr(a[i],8,1),&bytes,8);
        }
    } else {
        const char *label=disc ? w_disc_label : "GAME";
        if ((a[1] && a[2]<=strlen(label)) || (a[6] && a[7]<5)) return w_error(122);
        for (u32 i=1;i<=6;i+=5) if (a[i]) {
            const char *text=i==1 ? label : disc ? "CDFS" : "NTFS";
            u32 n=(u32)strlen(text)+1;
            if (wide) for (u32 j=0;j<n;++j) wr16(a[i]+2*j,(u8)text[j]);
            else memcpy(w_ptr(a[i],n,1),text,n);
        }
        if (a[3]) wr32(a[3],disc ? 2 : 1);
        if (a[4]) wr32(a[4],255);
        if (a[5]) wr32(a[5],disc ? FILE_READ_ONLY_VOLUME|6 : 6);
    }
    return 1;
}

u32 w_platform(WApi api,const u32 *a)
{
    u32 p=a[0];
    switch (api) {
    case A_GetVersion: return (BUILD_OS<<16)|(MINOR_OS<<8)|MAJOR_OS;
    case A_GetVersionExA: case A_GetVersionExW: return version_info(p,api==A_GetVersionExW);
    case A_VerifyVersionInfoA: case A_VerifyVersionInfoW: return verify(a,api==A_VerifyVersionInfoW);
    case A_VerSetConditionMask:
        w_thread->cpu.edx=a[1]; /* ULONGLONG result in EDX:EAX */
        for (u32 i=0;i<8;++i) if (a[2]&(1u<<i)) {
            p|=(a[3]&7)<<(3*i);
            break;
        }
        return p;
    case A_IsProcessorFeaturePresent: {
        u32 regs[4];
        xb_cpuid(p==PF_3DNOW_INSTRUCTIONS_AVAILABLE ? 0x80000001 : 1,0,regs);
        switch (p) {
        case PF_COMPARE_EXCHANGE_DOUBLE: return (regs[3]>>8)&1;
        case PF_MMX_INSTRUCTIONS_AVAILABLE: return (regs[3]>>23)&1;
        case PF_XMMI_INSTRUCTIONS_AVAILABLE: return (regs[3]>>25)&1;
        case PF_XMMI64_INSTRUCTIONS_AVAILABLE: return (regs[3]>>26)&1;
        case PF_3DNOW_INSTRUCTIONS_AVAILABLE: return regs[3]>>31;
        case PF_RDTSC_INSTRUCTION_AVAILABLE: return (regs[3]>>4)&1;
        default: return 0;
        }
    }
    case A_GetSystemInfo: {
        u32 info[]={0,4096,65536,W_LIMIT-1,1,1,PROCESSOR_INTEL_PENTIUM,65536,0x08010006};
        memcpy(w_ptr(p,36,1),info,36); return 0;
    }
    case A_GlobalMemoryStatus: case A_GlobalMemoryStatusEx: {
        /* 1 GiB physical, 3/4 free. VM is the actual 0x30000000..W_LIMIT arena. */
        u32 mb=1u<<20,info[]={32,25,1024*mb,768*mb,1536*mb,1152*mb,W_LIMIT,W_LIMIT-0x30000000u};
        if (api==A_GlobalMemoryStatus) { memcpy(w_ptr(p,32,1),info,32); return 0; }
        if (!p || rd32(p)!=64) return w_error(87);
        wr32(p+4,info[1]);
        for (u32 i=0;i<7;++i) {
            wr32(p+8+i*8,i<6 ? info[2+i] : 0); wr32(p+12+i*8,0);
        }
        return 1;
    }
    default: return drive(api,a);
    }
}
