/* No ABI-dependent function pointer casts. Only guest addresses and exact
 * scalar bit patterns cross the registry boundary. */
#include "context.h"

static void *buffer(u32 addr,u64 count,u32 size,int write)
{
    if (!count) return NULL;
    if (count>0x70000000u/size) w_fail("GL buffer extent",addr);
    return w_ptr(addr,(u32)count*size,write);
}

static u32 integer(u32 key);

static u32 components(u32 key)
{
    switch (key) {
    case 0x86a3: return integer(0x86a2); /* compressed texture formats */
    case 0x87ff: return integer(0x87fe); /* program binary formats */
    case 0x8df8: return integer(0x8df9); /* shader binary formats */
    case 0x8129: return 3; /* point distance attenuation */
    case GL_MODELVIEW_MATRIX: case GL_PROJECTION_MATRIX: case GL_TEXTURE_MATRIX: return 16;
    case GL_ACCUM_CLEAR_VALUE: case GL_COLOR_CLEAR_VALUE: case GL_COLOR_WRITEMASK:
    case GL_CURRENT_COLOR: case GL_CURRENT_TEXTURE_COORDS: case GL_CURRENT_RASTER_POSITION:
    case GL_CURRENT_RASTER_COLOR: case GL_CURRENT_RASTER_TEXTURE_COORDS: case GL_FOG_COLOR:
    case GL_LIGHT_MODEL_AMBIENT: case GL_MAP2_GRID_DOMAIN: case GL_SCISSOR_BOX: case GL_VIEWPORT:
    case GL_TEXTURE_BORDER_COLOR: case GL_TEXTURE_ENV_COLOR: case GL_EYE_PLANE: case GL_OBJECT_PLANE:
    case GL_AMBIENT: case GL_DIFFUSE: case GL_SPECULAR: case GL_POSITION: case GL_EMISSION:
    case GL_AMBIENT_AND_DIFFUSE: return 4;
    case GL_CURRENT_NORMAL: case GL_SPOT_DIRECTION: case GL_COLOR_INDEXES: return 3;
    case GL_DEPTH_RANGE: case GL_LINE_WIDTH_RANGE: case GL_MAP1_GRID_DOMAIN:
    case GL_MAP2_GRID_SEGMENTS: case GL_MAX_VIEWPORT_DIMS: case GL_POINT_SIZE_RANGE:
    case GL_POLYGON_MODE: case 0x846d: case 0x846e: return 2;
    default: return 1;
    }
}

static u32 map_size(u32 map)
{
    GLint n=0;
    if (map>=GL_PIXEL_MAP_I_TO_I && map<=GL_PIXEL_MAP_A_TO_A)
        glGetIntegerv(GL_PIXEL_MAP_I_TO_I_SIZE+map-GL_PIXEL_MAP_I_TO_I,&n);
    return (u32)n;
}

static u32 dimension(u32 target)
{
    static const u32 widths[]={4,1,3,1,2,3,4,3,4};
    u32 i=target-(target>=GL_MAP2_COLOR_4 ? GL_MAP2_COLOR_4 : GL_MAP1_COLOR_4);
    return i<9 ? widths[i] : 0;
}

static u64 coefficients(const u32 *a)
{
    GLint order[2]={1,1};
    if (a[1]==GL_ORDER) return a[0]>=GL_MAP2_COLOR_4 ? 2 : 1;
    if (a[1]==GL_DOMAIN) return a[0]>=GL_MAP2_COLOR_4 ? 4 : 2;
    glGetMapiv(a[0],GL_ORDER,order);
    return (u64)order[0]*order[1]*dimension(a[0]);
}

static u64 points(const u32 *a,u32 end)
{
    u64 n=dimension(a[0]);
    for (u32 i=end;i>1;i=end<9 ? 0 : i-(end-1)/2) {
        if (a[i-1]>65536 || a[i-2]>0x10000000u) w_fail("GL evaluator stride",a[i]);
        if (a[i-1]) n+=(u64)(a[i-1]-1)*a[i-2];
    }
    return n;
}

static u32 width(u32 type)
{
    switch (type) {
    case GL_BYTE: case GL_UNSIGNED_BYTE: case 0x8032: case 0x8362: return 1;
    case GL_SHORT: case GL_UNSIGNED_SHORT: case GL_2_BYTES: case 0x8033: case 0x8034:
    case 0x8363: case 0x8364: case 0x8365: case 0x8366: return 2;
    case GL_3_BYTES: return 3;
    case GL_DOUBLE: return 8;
    default: return 4;
    }
}

static void *lists(const u32 *a) { return buffer(a[2],a[0],width(a[1]),0); }

static u32 integer(u32 key)
{
    GLint v=0;
    glGetIntegerv(key,&v);
    return (u32)v;
}

void *gl_pixels(u32 addr,u32 w,u32 h,u32 format,u32 type,int write,u32 depth)
{
    int volume=depth!=0;
    if (!volume) depth=1;
    if (!w || !h) return NULL;
    if (w>65536 || h>65536 || depth>65536) w_fail("GL image extent",addr);
    u32 base=write ? GL_PACK_ROW_LENGTH : GL_UNPACK_ROW_LENGTH;
    u32 length=integer(base),rows=integer(base+1),skip=integer(base+2),align=integer(base+3);
    u32 image=volume ? integer(write ? 0x806c : 0x806e) : 0;
    u32 images=volume ? integer(write ? 0x806b : 0x806d) : 0;
    u32 n=format==GL_RGB || format==GL_BGR_EXT ? 3 : format==GL_RGBA || format==GL_BGRA_EXT ? 4 :
          format==GL_LUMINANCE_ALPHA || format==0x8227 ? 2 : 1;
    if (type>=0x8000) n=1; /* packed pixels */
    u32 bits=type==GL_BITMAP ? 1 : n*width(type)*8;
    u64 row=((u64)(length ? length : w)*bits+7)/8;
    if (!align) align=1;
    row=(row+align-1)&~(u64)(align-1);
    u64 lines=(u64)rows+h-1+((u64)images+depth-1)*(image ? image : h);
    if (row>0x70000000 || lines>0x70000000) w_fail("GL pixel store",addr);
    return buffer(addr,lines*row+(((u64)skip+w)*bits+7)/8,1,write);
}

static void *pixels(u32 addr,u32 w,u32 h,u32 format,u32 type,int write)
{
    return gl_pixels(addr,w,h,format,type,write,0);
}

static void *texels(const u32 *a)
{
    GLint w=0,h=1,d=0;
    glGetTexLevelParameteriv(a[0],(GLint)a[1],GL_TEXTURE_WIDTH,&w);
    glGetTexLevelParameteriv(a[0],(GLint)a[1],GL_TEXTURE_HEIGHT,&h);
    if (a[0]==0x806f) {
        glGetTexLevelParameteriv(a[0],(GLint)a[1],0x8071,&d);
        if (!d) return NULL;
    }
    return gl_pixels(a[4],(u32)w,(u32)h,a[2],a[3],1,(u32)d);
}

static void *client(u32 addr) { return addr ? w_ptr(addr,1,0) : NULL; }

static u32 pointer(u32 key)
{
    void *p=NULL;
    glGetPointerv(key,&p);
    uintptr_t offset=(uintptr_t)p-(uintptr_t)w_ram;
    return offset<0x70000000u ? (u32)offset : 0;
}

static void get_pointer(const u32 *a) { wr32(a[1],pointer(a[0])); }

/* Capture actual client state after interleaving and push/pop. A primitive
 * may use ArrayElement, which forbids querying state inside Begin/End. */
static void capture(GLContext *g)
{
    static const u32 fields[][3]={
        {GL_VERTEX_ARRAY_SIZE,GL_VERTEX_ARRAY_TYPE,GL_VERTEX_ARRAY_STRIDE},
        {0,GL_NORMAL_ARRAY_TYPE,GL_NORMAL_ARRAY_STRIDE},
        {GL_COLOR_ARRAY_SIZE,GL_COLOR_ARRAY_TYPE,GL_COLOR_ARRAY_STRIDE},
        {0,GL_INDEX_ARRAY_TYPE,GL_INDEX_ARRAY_STRIDE},
        {GL_TEXTURE_COORD_ARRAY_SIZE,GL_TEXTURE_COORD_ARRAY_TYPE,GL_TEXTURE_COORD_ARRAY_STRIDE},
        {0,0,GL_EDGE_FLAG_ARRAY_STRIDE}
    };
    /* Each client texture unit owns an independent coordinate array. */
    PROC p=gl_extension("glClientActiveTextureARB");
    void (APIENTRY *select_unit)(GLenum);
    memcpy(&select_unit,&p,sizeof p);
    u32 old=p ? integer(0x84e1) : 0;
    u32 units=p ? integer(0x84e2) : 1;
    if (units>32) w_fail("GL texture units",units);
    g->count=0;
    for (u32 slot=0;slot<5+units;++slot) {
        u32 i=slot<4 ? slot : slot==4 ? 5 : 4;
        if (i==4 && p) select_unit(0x84c0+slot-5);
        if (!glIsEnabled(GL_VERTEX_ARRAY+i)) continue;
        GLArray *v=g->arrays+g->count++;
        const u32 *f=fields[i];
        u32 n=f[0] ? integer(f[0]) : i==1 ? 3 : 1;
        v->size=n*(f[1] ? width(integer(f[1])) : 1);
        v->stride=integer(f[2]);
        if (!v->stride) v->stride=v->size;
        v->address=pointer(GL_VERTEX_ARRAY_POINTER+i);
    }
    if (p) select_unit(old);
}

static void gl_range(GLContext *g,u32 first,u32 last)
{
    if (!g->primitive) capture(g);
    for (u32 i=0;i<g->count;++i) {
        GLArray *v=g->arrays+i;
        if (!v->size) continue;
        u64 end=v->address+(u64)last*v->stride+v->size;
        if (!v->address || end>0x70000000 || first>last) w_fail("GL client array",v->address);
        u32 start=v->address+first*v->stride;
        w_ptr(start,(u32)end-start,0);
    }
}

static void arrays(GLContext *g,const u32 *a)
{
    if (a[2] && (int)a[2]>0) gl_range(g,a[1],a[1]+a[2]-1);
    glDrawArrays(a[0],(GLint)a[1],(GLsizei)a[2]);
}

const void *gl_indices(GLContext *g,u32 count,u32 type,u32 addr)
{
    u32 size=width(type);
    const u8 *p=buffer(addr,count,size,0);
    if (!count || (type!=GL_UNSIGNED_BYTE && type!=GL_UNSIGNED_SHORT && type!=GL_UNSIGNED_INT)) return p;
    u32 lo=UINT32_MAX,hi=0;
    for (u32 i=0;i<count;++i) {
        u32 x=0;
        memcpy(&x,p+i*size,size);
        if (x>hi) hi=x;
        if (x<lo) lo=x;
    }
    gl_range(g,lo,hi);
    return p;
}

static void draw_elements(GLContext *g,const u32 *a)
{
    glDrawElements(a[0],(GLsizei)a[1],a[2],gl_indices(g,a[1],a[2],a[3]));
}

static void element(GLContext *g,u32 index)
{
    gl_range(g,index,index);
    glArrayElement((GLint)index);
}

static void begin_primitive(GLContext *g,u32 mode)
{
    if (!g->primitive && g->client) capture(g);
    glBegin(mode);
    if (mode<=GL_POLYGON) g->primitive=1;
}

static void end_primitive(GLContext *g)
{
    glEnd();
    g->primitive=0;
}

static u32 strings(GLContext *g,u32 key)
{
    const char *value=(const char *)glGetString(key);
    if (!value || key<GL_VENDOR || key>GL_EXTENSIONS) return 0;
    u32 *slot=g->strings+(key-GL_VENDOR);
    if (!*slot) *slot=w_string(key==GL_EXTENSIONS ? gl_capabilities() : value);
    return *slot;
}

/* The offscreen drawable has one physical plane. Guest queries still
 * describe the double-buffered window format and its logical back plane. */
static void set_buffer(u32 *logical,u32 mode,int read)
{
    u32 physical=mode;
    if (mode==GL_BACK || mode==GL_BACK_LEFT) physical=GL_FRONT;
    if (read) glReadBuffer(physical);
    else glDrawBuffer(physical);
    if (mode==GL_FRONT || mode==GL_BACK || mode==GL_FRONT_LEFT || mode==GL_BACK_LEFT ||
        (!read && (mode==GL_NONE || mode==GL_FRONT_AND_BACK))) *logical=mode;
}

static int logical_query(GLContext *g,WApi api,const u32 *a)
{
    if (a[0]!=GL_DOUBLEBUFFER && a[0]!=GL_READ_BUFFER && a[0]!=GL_DRAW_BUFFER) return 0;
    u32 v=a[0]==GL_DOUBLEBUFFER ? 1 : a[0]==GL_DRAW_BUFFER ? g->draw : g->read;
    switch (api) {
    case A_glGetBooleanv: wr8(a[1],v!=0); break;
    case A_glGetIntegerv: wr32(a[1],v); break;
    case A_glGetFloatv: { float f=(float)v; memcpy(w_ptr(a[1],4,1),&f,4); break; }
    case A_glGetDoublev: { double d=(double)v; memcpy(w_ptr(a[1],8,1),&d,8); break; }
    default: return 0;
    }
    return 1;
}

u32 w_gl(WApi api,const u32 *a)
{
    GLContext *g=gl_current();
    if (!g) return 0;
    if (!g->primitive && logical_query(g,api,a)) return 0;
    if (api==A_glGetLevelParameterfv) api=A_glGetTexLevelParameterfv;
    if (api==A_glGetLevelParameteriv) api=A_glGetTexLevelParameteriv;
    if (api==A_glEnableClientState || api==A_glInterleavedArrays || api==A_glPopClientAttrib) g->client=1;
    switch (api) {
#define GL_CALL(name,words,call) case A_##name: { call; } break;
#include "gl11.inc"
#undef GL_CALL
    default: return gl_extensions(g,api,a);
    }
    return 0;
}
