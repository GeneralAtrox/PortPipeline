/* D3DX9_25 scalars are IEEE float argument words on x86 and float
 * registers on x64. Marshal each signature before entering the SDK. */
#include "dxmath.h"
#include "xb_x87.h"

static float number(u32 v) { float f; memcpy(&f,&v,4); return f; }

u32 w_x_math(WApi api,const u32 *a)
{
    switch (api) {
    case A_D3DXFloat16To32Array: {
        typedef void *(*Fn)(void *,void *,u32);
        Fn fn;
        if (!a[2]) return a[0];
        if (a[2]>0x1fffffff || !x_symbol("D3DXFloat16To32Array",&fn)) return 0;
        fn(w_ptr(a[0],4*a[2],1),w_ptr(a[1],2*a[2],0),a[2]); return a[0];
    }
    case A_D3DXMatrixAffineTransformation: {
        typedef void * (*Fn)(void *,float,void *,void *,void *);
        Fn fn;
        if (!x_symbol("D3DXMatrixAffineTransformation",&fn)) return 0;
        void * result=fn(w_ptr(a[0],64,1),
            number(a[1]),
            a[2] ? w_ptr(a[2],12,0) : NULL,
            a[3] ? w_ptr(a[3],16,0) : NULL,
            a[4] ? w_ptr(a[4],12,0) : NULL);
        return result ? a[0] : 0;
    }
    case A_D3DXMatrixDeterminant: {
        typedef float (*Fn)(void *);
        Fn fn;
        if (!x_symbol("D3DXMatrixDeterminant",&fn)) return 0;
        float result=fn(w_ptr(a[0],64,0));
        u32 bits; memcpy(&bits,&result,4); xb_fld32(&w_thread->cpu,bits); return 0;
    }
    case A_D3DXMatrixInverse: {
        typedef void * (*Fn)(void *,void *,void *);
        Fn fn;
        if (!x_symbol("D3DXMatrixInverse",&fn)) return 0;
        void * result=fn(w_ptr(a[0],64,1),
            a[1] ? w_ptr(a[1],4,1) : NULL,
            w_ptr(a[2],64,0));
        return result ? a[0] : 0;
    }
    case A_D3DXMatrixLookAtLH: {
        typedef void * (*Fn)(void *,void *,void *,void *);
        Fn fn;
        if (!x_symbol("D3DXMatrixLookAtLH",&fn)) return 0;
        void * result=fn(w_ptr(a[0],64,1),
            w_ptr(a[1],12,0),
            w_ptr(a[2],12,0),
            w_ptr(a[3],12,0));
        return result ? a[0] : 0;
    }
    case A_D3DXMatrixMultiply: {
        typedef void * (*Fn)(void *,void *,void *);
        Fn fn;
        if (!x_symbol("D3DXMatrixMultiply",&fn)) return 0;
        void * result=fn(w_ptr(a[0],64,1),
            w_ptr(a[1],64,0),
            w_ptr(a[2],64,0));
        return result ? a[0] : 0;
    }
    case A_D3DXMatrixOrthoLH: {
        typedef void * (*Fn)(void *,float,float,float,float);
        Fn fn;
        if (!x_symbol("D3DXMatrixOrthoLH",&fn)) return 0;
        void * result=fn(w_ptr(a[0],64,1),
            number(a[1]),
            number(a[2]),
            number(a[3]),
            number(a[4]));
        return result ? a[0] : 0;
    }
    case A_D3DXMatrixOrthoOffCenterLH: {
        typedef void * (*Fn)(void *,float,float,float,float,float,float);
        Fn fn;
        if (!x_symbol("D3DXMatrixOrthoOffCenterLH",&fn)) return 0;
        void * result=fn(w_ptr(a[0],64,1),
            number(a[1]),
            number(a[2]),
            number(a[3]),
            number(a[4]),
            number(a[5]),
            number(a[6]));
        return result ? a[0] : 0;
    }
    case A_D3DXMatrixPerspectiveFovLH: {
        typedef void * (*Fn)(void *,float,float,float,float);
        Fn fn;
        if (!x_symbol("D3DXMatrixPerspectiveFovLH",&fn)) return 0;
        void * result=fn(w_ptr(a[0],64,1),
            number(a[1]),
            number(a[2]),
            number(a[3]),
            number(a[4]));
        return result ? a[0] : 0;
    }
    case A_D3DXMatrixRotationQuaternion: {
        typedef void * (*Fn)(void *,void *);
        Fn fn;
        if (!x_symbol("D3DXMatrixRotationQuaternion",&fn)) return 0;
        void * result=fn(w_ptr(a[0],64,1),
            w_ptr(a[1],16,0));
        return result ? a[0] : 0;
    }
    case A_D3DXMatrixRotationX: {
        typedef void * (*Fn)(void *,float);
        Fn fn;
        if (!x_symbol("D3DXMatrixRotationX",&fn)) return 0;
        void * result=fn(w_ptr(a[0],64,1),
            number(a[1]));
        return result ? a[0] : 0;
    }
    case A_D3DXMatrixRotationY: {
        typedef void * (*Fn)(void *,float);
        Fn fn;
        if (!x_symbol("D3DXMatrixRotationY",&fn)) return 0;
        void * result=fn(w_ptr(a[0],64,1),
            number(a[1]));
        return result ? a[0] : 0;
    }
    case A_D3DXMatrixRotationZ: {
        typedef void * (*Fn)(void *,float);
        Fn fn;
        if (!x_symbol("D3DXMatrixRotationZ",&fn)) return 0;
        void * result=fn(w_ptr(a[0],64,1),
            number(a[1]));
        return result ? a[0] : 0;
    }
    case A_D3DXMatrixScaling: {
        typedef void * (*Fn)(void *,float,float,float);
        Fn fn;
        if (!x_symbol("D3DXMatrixScaling",&fn)) return 0;
        void * result=fn(w_ptr(a[0],64,1),
            number(a[1]),
            number(a[2]),
            number(a[3]));
        return result ? a[0] : 0;
    }
    case A_D3DXMatrixTranslation: {
        typedef void * (*Fn)(void *,float,float,float);
        Fn fn;
        if (!x_symbol("D3DXMatrixTranslation",&fn)) return 0;
        void * result=fn(w_ptr(a[0],64,1),
            number(a[1]),
            number(a[2]),
            number(a[3]));
        return result ? a[0] : 0;
    }
    case A_D3DXMatrixTranspose: {
        typedef void * (*Fn)(void *,void *);
        Fn fn;
        if (!x_symbol("D3DXMatrixTranspose",&fn)) return 0;
        void * result=fn(w_ptr(a[0],64,1),
            w_ptr(a[1],64,0));
        return result ? a[0] : 0;
    }
    case A_D3DXQuaternionInverse: {
        typedef void * (*Fn)(void *,void *);
        Fn fn;
        if (!x_symbol("D3DXQuaternionInverse",&fn)) return 0;
        void * result=fn(w_ptr(a[0],16,1),
            w_ptr(a[1],16,0));
        return result ? a[0] : 0;
    }
    case A_D3DXQuaternionMultiply: {
        typedef void * (*Fn)(void *,void *,void *);
        Fn fn;
        if (!x_symbol("D3DXQuaternionMultiply",&fn)) return 0;
        void * result=fn(w_ptr(a[0],16,1),
            w_ptr(a[1],16,0),
            w_ptr(a[2],16,0));
        return result ? a[0] : 0;
    }
    case A_D3DXQuaternionNormalize: {
        typedef void * (*Fn)(void *,void *);
        Fn fn;
        if (!x_symbol("D3DXQuaternionNormalize",&fn)) return 0;
        void * result=fn(w_ptr(a[0],16,1),
            w_ptr(a[1],16,0));
        return result ? a[0] : 0;
    }
    case A_D3DXQuaternionRotationMatrix: {
        typedef void * (*Fn)(void *,void *);
        Fn fn;
        if (!x_symbol("D3DXQuaternionRotationMatrix",&fn)) return 0;
        void * result=fn(w_ptr(a[0],16,1),
            w_ptr(a[1],64,0));
        return result ? a[0] : 0;
    }
    case A_D3DXQuaternionRotationYawPitchRoll: {
        typedef void * (*Fn)(void *,float,float,float);
        Fn fn;
        if (!x_symbol("D3DXQuaternionRotationYawPitchRoll",&fn)) return 0;
        void * result=fn(w_ptr(a[0],16,1),
            number(a[1]),
            number(a[2]),
            number(a[3]));
        return result ? a[0] : 0;
    }
    case A_D3DXQuaternionSlerp: {
        typedef void * (*Fn)(void *,void *,void *,float);
        Fn fn;
        if (!x_symbol("D3DXQuaternionSlerp",&fn)) return 0;
        void * result=fn(w_ptr(a[0],16,1),
            w_ptr(a[1],16,0),
            w_ptr(a[2],16,0),
            number(a[3]));
        return result ? a[0] : 0;
    }
    case A_D3DXVec2Normalize: {
        typedef void * (*Fn)(void *,void *);
        Fn fn;
        if (!x_symbol("D3DXVec2Normalize",&fn)) return 0;
        void * result=fn(w_ptr(a[0],8,1),
            w_ptr(a[1],8,0));
        return result ? a[0] : 0;
    }
    case A_D3DXVec3Hermite: {
        typedef void * (*Fn)(void *,void *,void *,void *,void *,float);
        Fn fn;
        if (!x_symbol("D3DXVec3Hermite",&fn)) return 0;
        void * result=fn(w_ptr(a[0],12,1),
            w_ptr(a[1],12,0),
            w_ptr(a[2],12,0),
            w_ptr(a[3],12,0),
            w_ptr(a[4],12,0),
            number(a[5]));
        return result ? a[0] : 0;
    }
    case A_D3DXVec3Normalize: {
        typedef void * (*Fn)(void *,void *);
        Fn fn;
        if (!x_symbol("D3DXVec3Normalize",&fn)) return 0;
        void * result=fn(w_ptr(a[0],12,1),
            w_ptr(a[1],12,0));
        return result ? a[0] : 0;
    }
    case A_D3DXVec3Project: {
        typedef void * (*Fn)(void *,void *,void *,void *,void *,void *);
        Fn fn;
        if (!x_symbol("D3DXVec3Project",&fn)) return 0;
        void * result=fn(w_ptr(a[0],12,1),
            w_ptr(a[1],12,0),
            a[2] ? w_ptr(a[2],24,0) : NULL,
            a[3] ? w_ptr(a[3],64,0) : NULL,
            a[4] ? w_ptr(a[4],64,0) : NULL,
            a[5] ? w_ptr(a[5],64,0) : NULL);
        return result ? a[0] : 0;
    }
    case A_D3DXVec3Transform: {
        typedef void * (*Fn)(void *,void *,void *);
        Fn fn;
        if (!x_symbol("D3DXVec3Transform",&fn)) return 0;
        void * result=fn(w_ptr(a[0],16,1),
            w_ptr(a[1],12,0),
            w_ptr(a[2],64,0));
        return result ? a[0] : 0;
    }
    case A_D3DXVec3TransformCoord: {
        typedef void * (*Fn)(void *,void *,void *);
        Fn fn;
        if (!x_symbol("D3DXVec3TransformCoord",&fn)) return 0;
        void * result=fn(w_ptr(a[0],12,1),
            w_ptr(a[1],12,0),
            w_ptr(a[2],64,0));
        return result ? a[0] : 0;
    }
    case A_D3DXVec3Unproject: {
        typedef void * (*Fn)(void *,void *,void *,void *,void *,void *);
        Fn fn;
        if (!x_symbol("D3DXVec3Unproject",&fn)) return 0;
        void * result=fn(w_ptr(a[0],12,1),
            w_ptr(a[1],12,0),
            a[2] ? w_ptr(a[2],24,0) : NULL,
            a[3] ? w_ptr(a[3],64,0) : NULL,
            a[4] ? w_ptr(a[4],64,0) : NULL,
            a[5] ? w_ptr(a[5],64,0) : NULL);
        return result ? a[0] : 0;
    }
    case A_D3DXVec4Normalize: {
        typedef void * (*Fn)(void *,void *);
        Fn fn;
        if (!x_symbol("D3DXVec4Normalize",&fn)) return 0;
        void * result=fn(w_ptr(a[0],16,1),
            w_ptr(a[1],16,0));
        return result ? a[0] : 0;
    }
    case A_D3DXVec4Transform: {
        typedef void * (*Fn)(void *,void *,void *);
        Fn fn;
        if (!x_symbol("D3DXVec4Transform",&fn)) return 0;
        void * result=fn(w_ptr(a[0],16,1),
            w_ptr(a[1],16,0),
            w_ptr(a[2],64,0));
        return result ? a[0] : 0;
    }
    default: return 0;
    }
}
