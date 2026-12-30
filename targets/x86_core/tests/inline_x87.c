/* Binary vector adapter for test_inline_x87.py. Expose the value, sticky
 * flags, condition codes and the physical stack after each operation. */
#include <stdio.h>
#include <stdlib.h>
#include <io.h>
#include <fcntl.h>
#include "xb_x87_chop.h"

void xb_x87_stop(XbCpu *c,const char *why)
{
    (void)c;
    fprintf(stderr,"%s\n",why);
    exit(2);
}

int main(void)
{
    u64 in[6];
    if (_setmode(_fileno(stdin),_O_BINARY)<0 || _setmode(_fileno(stdout),_O_BINARY)<0) return 1;
    while (fread(in,sizeof in,1,stdin)) {
        XbCpu c={0};
        u32 op=(u32)in[1]&255;
        int pop=(in[1]&256)!=0;
        XbF80 a={in[3],(u32)in[2]},b={in[5],(u32)in[4]};
        c.fcw=(u32)in[0];
        c.fempty=255;
        xb_fpush(&c,b);
        xb_fpush(&c,a);
        c.fsw=XF_C1|XF_C2|XF_ZE;
        u64 word=0;
        if (op>=32) {
            if (op==38) xb_fsqrt_dead(&c);
            else xb_fop_st_dead(&c,op-32,0,1);
            xb_fnclex(&c);
            xb_fxch(&c,1); xb_fxch(&c,1);
        }
        else if (op<=XB_FDIVR) xb_fop_st(&c,op,0,1);
        else if (op==6) xb_fsqrt(&c);
        else if (op==7) xb_fcom_st(&c,1,0);
        else if (op==8) word=xb_fst32(&c);
        else if (op==9) word=xb_fst64(&c);
        else if (op<13) word=xb_fist(&c,16u<<(op-10));
        else if (op>=15) {
            if (op==15) { xb_fstst(&c,0); xb_fstst(&c,1); }
            else if (op==16) xb_fchs(&c);
            else if (op==17) xb_fabs(&c);
            else if (op==18) {
                xb_fpop(&c);
                if (in[1]&512) xb_load_int_inline(&c,(s64)in[5]);
                else xb_fild(&c,(s64)in[5]);
            }
            else if (op==19) xb_fcom_m64(&c,in[5]);
            else if (op<26) xb_fop_m32(&c,op-20,(u32)in[5]);
            else xb_fop_m64(&c,op-26,in[5]);
            word=xb_fnstsw(&c);
        }
        else {
            xb_fpop(&c);
            if (op==13) xb_fld32(&c,(u32)in[3]); else xb_fld64(&c,in[3]);
            xb_fxch(&c,1);
            xb_fxch(&c,1);
        }
        if (pop) xb_fpop(&c);
        XbF80 r=c.st[c.ftop];
        u64 out[]={r.se,r.sig,c.fsw,word,c.ftop,c.fempty};
        if (fwrite(out,sizeof out,1,stdout)!=1) return 3;
    }
    return ferror(stdin)!=0;
}
