/* Private token decoding for the SM1/2 HLSL emitter. */
#ifndef DX9_OPERANDS_H
#define DX9_OPERANDS_H

/* Keep a replicated a0 component in the two reserved bits of the local
 * operand copy. The guest stream and the cache key remain unchanged. */
static int relative(u32 *src,u32 addr)
{
    u32 lane=(addr>>16)&3;
    if (addr!=(0xb0000000u|(lane*0x550000u)) || (*src&0xc000)) return 0;
    *src|=lane<<14;
    return 1;
}

/* Debug records may separate the RGB instruction from its co-issued alpha. */
static int coissue(u32 p,u32 i)
{
    while (i<16384 && p<=UINT32_MAX-4*i && w_span(p+4*i,4,0)) {
        u32 token=rd32(p+4*i);
        if ((token&65535)!=65534) return !!(token&0x40000000);
        i+=1+((token>>16)&32767);
    }
    return 0;
}

static u32 kind(u32 token) { return ((token>>28)&7)|((token>>8)&24); }

static int reg(Lower *l,u32 token,char *s,int dest)
{
    u32 k=kind(token),n=token&2047;
    if (!(token>>31)) return 0;
    if (k==0 && n<(l->vertex ? 32u : 12u)) snprintf(s,64,"r[%u]",n);
    else if (k==1 && !dest && n<(l->vertex ? 16u : 2u)) snprintf(s,64,"v[%u]",n);
    else if (k==2 && !dest && n<(l->vertex ? 256u : 32u)) {
        if (token&8192) snprintf(s,64,"readConst(clamp(%u+(int)addr.%c,0,255))",n,"xyzw"[token>>14&3]);
        else snprintf(s,64,l->defs[n] ? "def%u" : "C[%u]",n);
    } else if (k==3 && !l->vertex && n<8) snprintf(s,64,"t[%u]",n);
    else if (k==3 && !n && l->vertex) strcpy_s(s,64,"addr");
    else if (k==4 && !n && l->vertex) { strcpy_s(s,64,"o.p"); l->written=1; }
    else if (k==4 && n==1 && l->vertex) strcpy_s(s,64,"fogOut");
    else if (k==4 && n==2 && l->vertex) strcpy_s(s,64,"pointSize");
    else if (k==5 && n<2 && l->vertex) strcpy_s(s,64,n ? "o.specular" : "o.diffuse");
    else if (k==6 && n<8 && l->vertex) snprintf(s,64,"t[%u]",n);
    else if (k==7 && n<16 && !dest) snprintf(s,64,l->ints&(1u<<n) ? "int%u" : "float4(I[%u])",n);
    else if (k==8 && !n && !l->vertex) { strcpy_s(s,64,"colorOut"); l->written=1; }
    else if (k==9 && !n && !l->vertex && dest && l->version==512) {
        strcpy_s(s,64,"depthOut"); l->depthOut=1;
    }
    else if (k==14 && n<16 && !dest) snprintf(s,64,l->bools&(1u<<n) ? "bool%u" : "float4(B[%u].xxxx)",n);
    else return 0;
    return 1;
}

static int operand(Lower *l,u32 token,char s[160])
{
    char name[64],sw[5]={0};
    if (!reg(l,token,name,0)) return 0;
    for (u32 j=0;j<4;++j) sw[j]="xyzw"[(token>>(16+2*j))&3];
    static const char *formats[]={"%s.%s","(-%s.%s)","(%s.%s-.5)","(.5-%s.%s)",
        "(2*%s.%s-1)","(1-2*%s.%s)","(1-%s.%s)","(2*%s.%s)","(-2*%s.%s)",
        NULL,NULL,"abs(%s.%s)","(-abs(%s.%s))","(!%s.%s)"};
    u32 mod=(token>>24)&15;
    if (mod==9 || mod==10) {
        snprintf(s,160,"(%s.%s/%s.%c)",name,sw,name,mod==9 ? 'z' : 'w');
        return 1;
    }
    if (mod>=14 || !formats[mod]) return 0;
    snprintf(s,160,formats[mod],name,sw);
    return 1;
}

static int arity(u32 op,u32 version)
{
    switch (op) {
    case 0: case 39: case 42: case 43: case 44: case 0xfffd: return 0;
    case 38: case 40: case 65: return 1;
    case 41: case 45: case 47: return 2;
    case 64: case 66: return version>=512 ? 3 : version==260 ? 2 : 1;
    case 1: case 6: case 7: case 14: case 15: case 16: case 19: case 31: case 35: case 36: case 46:
    case 67: case 68: case 69: case 70: case 71: case 72: case 73: case 74: case 77:
    case 78: case 79: case 82: case 83: case 85: case 86: case 91: case 92: return 2;
    case 4: case 18: case 37: case 80: case 88: case 90: return 4;
    case 48: case 81: return 5;
    default: return 3;
    }
}

#endif
