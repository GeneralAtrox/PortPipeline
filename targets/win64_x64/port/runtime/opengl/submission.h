/* Only cache setters whose validity follows from their arguments. Object
   names can be deleted or relinked and texture state is unit-specific.
   Never consume glGetError or suppress calls between glBegin and glEnd. */
enum Setter {
    SET_Enable,SET_Disable,SET_DepthFunc,SET_BlendFunc,SET_Viewport,SET_Scissor,
    SET_DepthMask,SET_CullFace,SET_FrontFace,
    CAP_BLEND,CAP_CULL,CAP_DEPTH,CAP_DITHER,CAP_SCISSOR,CAP_STENCIL,SET_COUNT
};
typedef struct Submission {
    u32 valid,immediate;
    u32 values[SET_COUNT][4];
} Submission;

static int redundant(Submission *s,unsigned key,const X64Cpu *cpu)
{
    if(s->immediate) return 0;
    u32 a=(u32)cpu->rcx,b=(u32)cpu->rdx,c=(u32)cpu->r8,d=(u32)cpu->r9;
    unsigned n=1;
    switch(key){
    case SET_Enable:case SET_Disable:{
        unsigned on=key==SET_Enable;
        switch(a){
        case GL_BLEND:key=CAP_BLEND;break;
        case GL_CULL_FACE:key=CAP_CULL;break;
        case GL_DEPTH_TEST:key=CAP_DEPTH;break;
        case GL_DITHER:key=CAP_DITHER;break;
        case GL_SCISSOR_TEST:key=CAP_SCISSOR;break;
        case GL_STENCIL_TEST:key=CAP_STENCIL;break;
        default:return 0;
        }
        a=on;break;
    }
    case SET_DepthFunc:if(a<GL_NEVER || a>GL_ALWAYS) return 0;break;
    case SET_DepthMask:a=(u8)a;break;
    case SET_CullFace:if(a!=GL_FRONT && a!=GL_BACK && a!=GL_FRONT_AND_BACK) return 0;break;
    case SET_FrontFace:if(a!=GL_CW && a!=GL_CCW) return 0;break;
    case SET_Viewport:case SET_Scissor:
        if(c>INT_MAX || d>INT_MAX) return 0;
        n=4;break;
    case SET_BlendFunc:
        /* Other factors may be legal extensions. Let the driver decide. */
        if((a>1 && (a<GL_SRC_ALPHA || a>GL_ONE_MINUS_DST_COLOR)) ||
           (b>1 && (b<GL_SRC_COLOR || b>GL_ONE_MINUS_DST_ALPHA))){
            s->valid&=~(1u<<key);return 0;
        }
        n=2;break;
    }
    u32 bit=1u<<key,args[4]={a,b,c,d};
    if((s->valid&bit) && !memcmp(s->values[key],args,n*sizeof(u32))) return 1;
    memcpy(s->values[key],args,n*sizeof(u32));
    s->valid|=bit;
    return 0;
}
