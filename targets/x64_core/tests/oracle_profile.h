/* A hybrid CPU can change the otherwise undefined multi-bit OF when
   Windows migrates the thread. Prefer an Intel performance core. */
static int pin_profile(void)
{
    DWORD_PTR allowed,system;
    int regs[4];
    if(!GetProcessAffinityMask(GetCurrentProcess(),&allowed,&system)) abort();
    __cpuid(regs,0);
    if(regs[0]<0x1a || regs[1]!=0x756e6547) return 0;
    for(DWORD_PTR bits=allowed;bits;bits&=bits-1){
        if(!SetThreadAffinityMask(GetCurrentThread(),bits&(~bits+1))) continue;
        __cpuidex(regs,0x1a,0);
        if(((unsigned)regs[0]>>24)==0x40) return 1;
    }
    return 0;
}
