/* WGL pbuffer to the kit presenter. Host objects never enter a checkpoint. */
#define COBJMACROS
#include <d3d11.h>

enum { PACK_BUFFER=0x88eb, DRAW_FB=0x8ca9, COLOR_0=0x8ce0 };
typedef struct Live {
    int tried,mode;
    HANDLE device,object;
    ID3D11Texture2D *texture;
    GLuint fbo,name;
    HANDLE (WINAPI *open)(void *);
    BOOL (WINAPI *close)(HANDLE);
    HANDLE (WINAPI *reg)(HANDLE,void *,GLuint,GLenum,GLenum);
    BOOL (WINAPI *unreg)(HANDLE,HANDLE);
    BOOL (WINAPI *lock)(HANDLE,GLint,HANDLE *);
    BOOL (WINAPI *unlock)(HANDLE,GLint,HANDLE *);
    void (APIENTRY *gen_fb)(GLsizei,GLuint *);
    void (APIENTRY *bind_fb)(GLenum,GLuint);
    void (APIENTRY *attach)(GLenum,GLenum,GLenum,GLuint,GLint);
    void (APIENTRY *delete_fb)(GLsizei,const GLuint *);
    GLenum (APIENTRY *status)(GLenum);
    void (APIENTRY *blit)(GLint,GLint,GLint,GLint,GLint,GLint,GLint,GLint,GLbitfield,GLenum);

    GLuint pbo[3];
    void *sync[3];
    unsigned head,count;
    void (APIENTRY *gen)(GLsizei,GLuint *);
    void (APIENTRY *bind)(GLenum,GLuint);
    void (APIENTRY *data)(GLenum,s64,const void *,GLenum);
    void (APIENTRY *destroy)(GLsizei,const GLuint *);
    void *(APIENTRY *map)(GLenum,GLenum);
    GLboolean (APIENTRY *unmap)(GLenum);
    void *(APIENTRY *fence)(GLenum,GLbitfield);
    GLenum (APIENTRY *wait)(void *,GLbitfield,u64);
    void (APIENTRY *drop)(void *);
} Live;

static int extension(const char *,void *);

/* A seek discards in-flight images without perturbing the context's
   object names. The next blit or DMA overwrites every pixel. */
static void live_reset(Live *v)
{
    for(int j=0;j<3;j++){
        if(v->sync[j]) v->drop(v->sync[j]);
        v->sync[j]=NULL;
    }
    v->head=v->count=0;
}
static void live_close(Live *v)
{
    live_reset(v);
    if(v->pbo[0]) v->destroy(3,v->pbo);
    if(v->fbo) v->delete_fb(1,&v->fbo);
    if(v->object) v->unreg(v->device,v->object);
    if(v->name) glDeleteTextures(1,&v->name);
    if(v->device) v->close(v->device);
    if(v->texture) ID3D11Texture2D_Release(v->texture);
    memset(v,0,sizeof *v);
}

#define LOAD(field,proc) if(!extension(#proc,&v->field)) return 0
static int interop(Live *v,Machine *m)
{
    const char *(WINAPI *extensions)(HDC);
    if(!m->gl_device || !extension("wglGetExtensionsStringARB",&extensions)) return 0;
    const char *list=extensions(wglGetCurrentDC());
    const char *token="WGL_NV_DX_interop2";
    const char *at=list?strstr(list,token):NULL;
    if(!at || (at!=list && at[-1]!=' ') || (at[strlen(token)] && at[strlen(token)]!=' ')) return 0;
    LOAD(open,wglDXOpenDeviceNV);
    LOAD(close,wglDXCloseDeviceNV);
    LOAD(reg,wglDXRegisterObjectNV);
    LOAD(unreg,wglDXUnregisterObjectNV);
    LOAD(lock,wglDXLockObjectsNV);
    LOAD(unlock,wglDXUnlockObjectsNV);
    LOAD(gen_fb,glGenFramebuffers);
    LOAD(bind_fb,glBindFramebuffer);
    LOAD(attach,glFramebufferTexture2D);
    LOAD(delete_fb,glDeleteFramebuffers);
    LOAD(status,glCheckFramebufferStatus);
    LOAD(blit,glBlitFramebuffer);
    v->device=v->open(m->gl_device);
    if(!v->device) return 0;
    ID3D11Device *dev=m->gl_device;
    D3D11_TEXTURE2D_DESC desc={m->d.width,m->d.height,1,1,DXGI_FORMAT_R8G8B8A8_UNORM,
        {1,0},D3D11_USAGE_DEFAULT,D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE,0,0};
    if(FAILED(ID3D11Device_CreateTexture2D(dev,&desc,NULL,&v->texture))) return 0;
    glGenTextures(1,&v->name);
    v->object=v->reg(v->device,v->texture,v->name,GL_TEXTURE_2D,2 /* WRITE_DISCARD */);
    if(!v->object) return 0;
    v->gen_fb(1,&v->fbo);
    return v->fbo!=0;
}

static int share(Live *v,int w,int h)
{
    GLint draw=0;
    if(!v->lock(v->device,1,&v->object)) return 0;
    glGetIntegerv(0x8ca6,&draw);
    v->bind_fb(DRAW_FB,v->fbo);
    v->attach(DRAW_FB,COLOR_0,GL_TEXTURE_2D,v->name,0);
    int ok=v->status(DRAW_FB)==0x8cd5;
    if(ok){
        GLboolean clip=glIsEnabled(GL_SCISSOR_TEST),srgb=glIsEnabled(0x8db9);
        if(clip) glDisable(GL_SCISSOR_TEST);
        if(srgb) glDisable(0x8db9);
        v->blit(0,0,w,h,0,h,w,0,GL_COLOR_BUFFER_BIT,GL_NEAREST);
        if(srgb) glEnable(0x8db9);
        if(clip) glEnable(GL_SCISSOR_TEST);
    }
    v->bind_fb(DRAW_FB,(GLuint)draw);
    return v->unlock(v->device,1,&v->object) && ok;
}

static int ring_open(Live *v,s64 size)
{
    LOAD(gen,glGenBuffers);
    LOAD(bind,glBindBuffer);
    LOAD(data,glBufferData);
    LOAD(destroy,glDeleteBuffers);
    LOAD(map,glMapBuffer);
    LOAD(unmap,glUnmapBuffer);
    LOAD(fence,glFenceSync);
    LOAD(wait,glClientWaitSync);
    LOAD(drop,glDeleteSync);
    v->gen(3,v->pbo);
    if(!v->pbo[0]) return 0;
    for(int j=0;j<3;j++){
        v->bind(PACK_BUFFER,v->pbo[j]);
        v->data(PACK_BUFFER,size,NULL,0x88e1); /* STREAM_READ */
    }
    v->bind(PACK_BUFFER,0);
    return 1;
}
#undef LOAD

/* Poll only older transfers. Never map an unsignaled slot or wait for
   a full queue. The presenter repeats its previous pixels under load. */
static int ring_step(Live *v,u32 *dst,int w,int h)
{
    if(v->count){
        unsigned i=v->head;
        GLenum ready=v->wait(v->sync[i],0,0);
        if(ready==0x911a || ready==0x911c){
            v->bind(PACK_BUFFER,v->pbo[i]);
            const u32 *src=v->map(PACK_BUFFER,0x88b8);
            if(!src) return 0;
            for(int y=0;y<h;y++) memcpy(dst+y*w,src+(h-1-y)*w,4ull*w);
            if(!v->unmap(PACK_BUFFER)) return 0;
            v->drop(v->sync[i]);v->sync[i]=NULL;
            v->head=(i+1)%3;v->count--;
        }else if(ready!=0x911b) return 0;
    }
    if(v->count<3){
        unsigned i=(v->head+v->count)%3;
        v->bind(PACK_BUFFER,v->pbo[i]);
        glReadPixels(0,0,w,h,0x80e1 /* BGRA */,GL_UNSIGNED_BYTE,NULL);
        v->sync[i]=v->fence(0x9117,0);
        if(!v->sync[i]) return 0;
        v->count++;
        glFlush();
    }
    return 1;
}

static int live_present(Live *v,Machine *m)
{
    int w=(int)m->d.width,h=(int)m->d.height;
    if(!v->tried){
        if(interop(v,m)) v->mode=2;
        else live_close(v);
    }
    if(v->mode==2){
        if(share(v,w,h)){v->tried=1;m->gl_texture=v->texture;return 1;}
        live_close(v);
    }
    if(!v->tried){
        v->mode=ring_open(v,4ll*w*h);
        v->tried=1;
    }
    if(!v->mode) return 0;
    GLint align;
    glGetIntegerv(GL_PACK_ALIGNMENT,&align);
    glPixelStorei(GL_PACK_ALIGNMENT,4);
    int ok=ring_step(v,(u32 *)M(m->d.framebuffer,4ull*w*h),w,h);
    v->bind(PACK_BUFFER,0);
    glPixelStorei(GL_PACK_ALIGNMENT,align);
    if(!ok){live_close(v);v->tried=1;}
    return ok;
}
