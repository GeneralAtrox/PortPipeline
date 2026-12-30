#include "dx7.h"

void dx_drop_device(WObject *o)
{
    (void)o;
    dx_drop_blocks();
    for (int k=0;k<2;++k) dx_ref(dx.texture+k,DX_SURFACE,0);
    dx_ref(&dx.target,DX_SURFACE,0);
    dx.scene=dx.device=0;
    ff_frame_close();
}

static u32 transfer(u32 p,void *state,u32 bytes,int get)
{
    if (!p) return DX_INVALID;
    if (get) memcpy(w_ptr(p,bytes,1),state,bytes);
    else dx_store(state,w_ptr(p,bytes,0),bytes);
    return 0;
}

static void mul(const float *a,const float *b,float *out)
{
    float m[16]={0};
    for (int i=0;i<4;++i) for (int j=0;j<4;++j)
        for (int k=0;k<4;++k) m[4*i+j]+=a[4*i+k]*b[4*k+j];
    memcpy(out,m,sizeof m);
}

u32 dx_device(WObject *o,u32 slot,const u32 *a)
{
    FFState *s=&dx.ff;
    u32 k=a[1],v=a[2];
    switch (slot) {
    case 0: return w_query(o,a,w_guid(k,dx_ids[ID_DEVICE]));
    case 3: return dx_caps(k,(int)o->flags);
    case 4: return dx_formats(k,v,0);
    case 5:
        if (dx.scene) return 0x887602f8u;
        dx.scene=1; return 0;
    case 6:
        if (!dx.scene) return 0x887602f9u;
        ff_flush(); dx.scene=0; return 0;
    case 10: {
        float z;
        if (k) return 0x80004001u; /* no partial clears */
        memcpy(&z,a+5,4);
        if (!ff_begin(w_frames,dx.depth)) return DX_FAIL;
        ff_clear(a[3],a[4],z,a[6]); return 0;
    }
    case 11: case 12: case 14: {
        if (!k || k>3 || !v) return DX_INVALID;
        if (slot==14) {
            float m[16];
            memcpy(m,w_ptr(v,64,0),64);
            mul(m,s->matrix[k-1],s->matrix[k-1]);
            dx_dirty|=FF_CONSTANTS;
            return 0;
        }
        return transfer(v,s->matrix[k-1],64,slot==12);
    }
    case 13: case 15:
        if (slot==13 && (!rd32(k+8) || !rd32(k+12))) return DX_INVALID;
        return transfer(k,s->vp,24,slot==15);
    case 16: case 17: return transfer(k,s->material,68,slot==17);
    case 18: case 19:
        if (k>=8) return DX_INVALID;
        return transfer(v,s->lights+k,104,slot==19);
    case 20: case 21:
        if (k>=160) return DX_INVALID;
        if (slot==20) {
            if (dx.recording || s->rs[k]!=v) dx_store(s->rs+k,&v,4);
        }
        else wr32(v,s->rs[k]);
        return 0;
    case 22: case 23: case 39: case 40: case 41: return dx_blocks(slot,k);
    case 25: case 26: case 31: case 32:
        if (!dx.scene) return DX_INVALID;
        return dx_draw(slot,a);
    case 27: case 28: return transfer(k,dx.clip,32,slot==28);
    case 34: case 35:
        if (k>=2) return DX_INVALID;
        if (slot==34) {
            if (dx.texture[k]) ++w_object(dx.texture[k],DX_SURFACE)->refs;
            wr32(v,dx.texture[k]);
        } else if (dx.recording || dx.texture[k]!=v) dx_texture(k,v);
        return 0;
    case 36: case 37:
        if (k>=8 || v>=32) return DX_INVALID;
        if (slot==36) wr32(a[3],s->stage[k][v]);
        else {
            if (!dx.recording && v!=12 && s->stage[k][v]==a[3]) return 0;
            const u32 each[]={a[3],a[3],a[3]}; /* ADDRESS sets U and V too */
            dx_store(s->stage[k]+v,each,v==12 ? 12 : 4);
        }
        return 0;
    case 38: /* Every stage setting the device accepts draws in one pass. */
        if (!w_span(k,4,1)) return DX_INVALID;
        wr32(k,1); return 0;
    case 44: case 45:
        if (k>=8) return DX_INVALID;
        if (slot==44) dx_store(s->enabled+k,&v,4);
        else wr32(v,s->enabled[k]);
        return 0;
    default: return DX_INVALID;
    }
}
