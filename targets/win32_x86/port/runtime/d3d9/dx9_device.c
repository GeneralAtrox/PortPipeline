#include "w32_adapter.h"
#include "dx9.h"
#include "dx9_cursor.h"

static u32 transfer(void *p,u32 va,u32 size,int get)
{
    if (!va || !w_span(va,size,get)) return BAD;
    if (get) memcpy(w_ptr(va,size,1),p,size);
    else n_store(p,w_ptr(va,size,0),size);
    return 0;
}

float *n_transform(u32 state)
{
    if (state>=16 && state<24) return nine.transform[state-16];
    if (state>=257 && state<=259) return nine.world[state-257];
    if (state==256) return nine.ff.matrix[0];
    return state==2 || state==3 ? nine.ff.matrix[state-1] : NULL;
}

static u32 constants(u32 slot,const u32 *a)
{
    FFRegisters *r=nine.regs+(slot>=109);
    u32 k=slot-(slot>=109 ? 109 : 94),limit=k<2 ? (slot>=109 ? 32 : 256) : 16;
    if (a[1]>=limit || a[3]>limit-a[1]) return BAD;
    if (a[3] && !w_span(a[2],a[3]*(k>=4 ? 4 : 16),k&1)) return BAD;
    if (k>=4) {
        for (u32 i=0;i<a[3];++i) {
            u32 *b=r->b[i+a[1]];
            if (k&1) wr32(a[2]+i*4,b[0]);
            else { u32 v=!!rd32(a[2]+i*4); n_store(b,&v,4); }
        }
        return 0;
    }
    if (!a[3]) return 0;
    return transfer(k<2 ? (void *)r->c[a[1]] : (void *)r->i[a[1]],a[2],a[3]*16,k&1);
}

static u32 declaration(u32 p,u32 out)
{
    if (!p || !out) return BAD;
    for (u32 i=0;i<=16;++i) {
        u32 q=p+8*i;
        if (q<p || !w_span(q,8,0)) return BAD;
        if (rd16(q)==255 && rd8(q+4)==17 && i) {
            u32 n=8*(i+1),hr=n_allocate(N_DECL,n,out);
            if (!hr) memcpy(w_ptr(n_obj(rd32(out))->data,n,1),w_ptr(p,n,0),n);
            return hr;
        }
        if (rd16(q)>=16 || rd8(q+4)>16 || rd8(q+5) || rd8(q+6)>13 || rd8(q+7)>15) return UNSUP;
        for (u32 j=0;j<i;++j) if (rd16(p+8*j+6)==rd16(q+6)) return BAD;
    }
    return BAD;
}

static u32 copy(u32 slot,const u32 *a)
{
    u32 dest=a[slot==30 || slot==34 ? 3 : 2];
    if (!a[1] || !dest) return BAD;
    WObject *src=n_obj(a[1]),*dst=n_obj(dest);
    if (slot==31) {
        if (src->type<N_TEX || src->type>N_CUBE || src->locked || dst->locked ||
            src->d3d9.w!=dst->d3d9.w || src->d3d9.h!=dst->d3d9.h || src->d3d9.d!=dst->d3d9.d ||
            src->d3d9.levels!=dst->d3d9.levels) return BAD;
        if (src->type!=dst->type || src->bytes!=dst->bytes || src->d3d9.format!=dst->d3d9.format) return BAD;
        if (!n_sync(src,0) || !n_sync(dst,0)) return BAD;
        memmove(w_ptr(dst->data,dst->bytes,1),w_ptr(src->data,src->bytes,0),src->bytes);
        ++dst->d3d9.generation;
        return 0;
    }
    if (slot==34 && a[5]>2) return UNSUP;
    if (slot==32 && (src->d3d9.w!=dst->d3d9.w || src->d3d9.h!=dst->d3d9.h ||
        src->d3d9.format!=dst->d3d9.format)) return BAD;
    int stretch=slot==34 ? (a[5]==2 ? 2 : 1) : 0;
    return n_copy(src,slot==32 ? 0 : a[2],dst,slot==32 ? 0 : a[4],stretch);
}

u32 n_device(WObject *o,u32 slot,const u32 *a)
{
    FFState *f=&nine.ff;
    u32 x=a[1],y=a[2],z=a[3];
    if (!slot) return n_query(o,a);
    if (o->type==N_SWAP) {
        if (slot==3) return n_present();
        if (slot==5 && !x) return n_get(nine.back,z);
        if (slot==7) return n_mode(0,22,x);
        if (slot==8) return n_get(nine.device,x);
        if (slot==9) return transfer(nine.params,x,56,1);
        return UNSUP;
    }
    if ((slot>=94 && slot<=99) || (slot>=109 && slot<=114)) return constants(slot,a);
    if ((slot>=23 && slot<=29) || slot==36) return n_create(slot,a);
    if (slot>=81 && slot<=84) return nine.scene ? n_draw(slot,a) : BAD;
    switch (slot) {
    case 3: case 5: return 0;
    case 4: return W_VIDEO_MEMORY;
    case 6: return n_get(nine.api,x);
    case 7: return n_caps(x);
    case 8:
        if (x || !y) return BAD;
        memcpy(w_ptr(y,8,1),nine.params,8); wr32(y+8,60); wr32(y+12,nine.params[2]); return 0;
    case 10: case 11: case 12: return cursor_method(slot,x,y,z);
    case 14: return x ? BAD : n_get(nine.swap,y);
    case 15: return 1;
    case 16: return n_reset(x);
    case 17: return nine.scene ? BAD : n_present();
    case 18: return x || y ? BAD : n_get(nine.back,a[4]);
    case 21: case 22: return transfer(nine.gamma,slot==21 ? z : y,sizeof nine.gamma,slot==22);
    case 30: case 31: case 32: case 34: return copy(slot,a);
    case 35: return n_fill(x,y,z);
    case 37: {
        if (x || !y) return BAD;
        WObject *rt=w_object(y,N_SURF);
        if (!(rt->d3d9.usage&1) || rt->locked ||
            (rt->d3d9.parent && n_obj(rt->d3d9.parent)->locked)) return BAD;
        n_set(&nine.target,y);
        f->vp[0]=f->vp[1]=0; f->vp[2]=rt->d3d9.w; f->vp[3]=rt->d3d9.h;
        f->min_z=0; f->max_z=1; return 0;
    }
    case 38: return x ? BAD : n_get(nine.target,y);
    case 39:
        if (x && (!(w_object(x,N_SURF)->d3d9.usage&2) || n_obj(x)->locked)) return BAD;
        n_set(&nine.depth,x); return 0;
    case 40: return n_get(nine.depth,x);
    case 41: case 42:
        if (nine.scene==(u32)(slot==41)) return BAD;
        nine.scene=slot==41; return 0;
    case 43: {
        float depth;
        if (x || !n_target()) return BAD;
        memcpy(&depth,a+5,4); n_clear(z,a[4],depth,a[6]); return 0;
    }
    case 44: case 45: {
        float *matrix=n_transform(x);
        return matrix ? transfer(matrix,y,64,slot==45) : UNSUP;
    }
    case 47: case 48:
        if (slot==47 && (!w_span(x,24,0) || !rd32(x+8) || !rd32(x+12))) return BAD;
        return transfer(f->vp,x,24,slot==48);
    case 49: case 50: return transfer(f->material,x,68,slot==50);
    case 51: case 52: return x<8 ? transfer(f->lights+x,y,104,slot==52) : BAD;
    case 53: case 54:
        if (x>=8) return BAD;
        if (slot==53) n_store(f->enabled+x,&y,4); else wr32(y,f->enabled[x]); return 0;
    case 55: case 56: return x<6 ? transfer(nine.planes[x],y,16,slot==56) : BAD;
    case 57: case 58:
        if (x>=256) return BAD;
        if (slot==57) n_store(f->rs+x,&y,4); else wr32(y,f->rs[x]); return 0;
    case 59: case 60: case 61: return n_blocks(slot,x,y);
    case 64: case 65:
        if (x>=16) return BAD;
        if (slot==64) return n_get(nine.tex[x],y);
        if (y && (n_obj(y)->type<N_TEX || n_obj(y)->type>N_CUBE)) return BAD;
        n_bind(nine.tex+x,y); return 0;
    case 66: case 67: case 68: case 69: {
        if (x>=(slot>=68 ? 16u : 8u) || y>=(slot>=68 ? 14u : 33u)) return BAD;
        u32 *v=slot>=68 ? &nine.sampler[x][y] : &f->stage[x][y];
        if (slot&1) n_store(v,&z,4); else wr32(z,*v);
        if (slot==69 && x<8) {
            static const u32 map[]={0,13,14,25,15,16,17,18,19,20,21};
            if (y && y<=10) { u32 value=y==7 ? z+1 : z; n_store(&f->stage[x][map[y]],&value,4); }
        }
        return 0;
    }
    case 70: {
        if (!w_span(x,4,1)) return BAD;
        Image9 rt=n_obj(nine.target)->d3d9;
        if (nine.depth) {
            Image9 depth=n_obj(nine.depth)->d3d9;
            if (depth.w<rt.w || depth.h<rt.h) return BAD;
        }
        for (u32 i=0;i<16;++i) if (nine.tex[i] && nine.tex[i]==rt.parent) return BAD;
        wr32(x,1); return 0;
    }
    case 75: case 76:
        if (!w_span(x,16,slot==76)) return BAD;
        if (slot==75 && ((s32)rd32(x)>(s32)rd32(x+8) || (s32)rd32(x+4)>(s32)rd32(x+12))) return BAD;
        return transfer(nine.scissor,x,16,slot==76);
    case 77: nine.software=x; return 0;
    case 78: return nine.software;
    case 85: return n_process(a);
    case 86: return declaration(x,y);
    case 87: if (x) w_object(x,N_DECL); n_bind(&nine.decl,x); n_store(&nine.fvf,&(u32){0},4); return 0;
    case 88: return n_get(nine.decl,x);
    case 89: n_bind(&nine.decl,0); n_store(&nine.fvf,&x,4); return 0;
    case 90: wr32(x,nine.fvf); return 0;
    case 91: case 106: return n_shader(slot==91 ? N_VS : N_PS,x,y);
    case 92: if (x) w_object(x,N_VS); n_bind(&nine.vs,x); return 0;
    case 93: return n_get(nine.vs,x);
    case 100: case 101: case 102: case 103: {
        if (x>=16) return BAD;
        Stream9 *v=nine.streams+x;
        if (slot==100) {
            if (a[4]>1024 || (y && z>=w_object(y,N_VB)->bytes)) return BAD;
            n_bind(&v->vb,y); n_store(&v->offset,a+3,8); return 0;
        }
        if (slot==101) {
            if (!y || !z || !a[4]) return BAD;
            wr32(z,v->offset); wr32(a[4],v->stride); return n_get(v->vb,y);
        }
        if (slot==103) { if (!y) return BAD; wr32(y,v->freq); return 0; }
        u32 mode=y>>30;
        if (!(y&0x3fffffff) || mode==3 || (mode==1 && x) || (mode==2 && !x)) return BAD;
        n_store(&v->freq,&y,4); return 0;
    }
    case 104: if (x) w_object(x,N_IB); n_bind(&nine.ib,x); return 0;
    case 105: return n_get(nine.ib,x);
    case 107: if (x) w_object(x,N_PS); n_bind(&nine.ps,x); return 0;
    case 108: return n_get(nine.ps,x);
    case 118:
        if (x!=8 && x!=9) return UNSUP;
        if (y) w_create(N_QUERY,y)->flags=x;
        return 0;
    default: return UNSUP;
    }
}
