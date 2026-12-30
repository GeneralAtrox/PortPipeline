/* GLsync is a driver pointer. Keep only slot liveness in guest memory.
   On restore, finish outstanding commands and recreate completed fences. */
#define SYNC_BASE 0x47010000u
typedef void *(APIENTRY *InsertFence)(GLenum,GLbitfield);
typedef void (APIENTRY *DropFence)(void *);

static int restore_fences(Machine *m)
{
    Driver *g=m->gpu;
    if(!g) return 0;
    memset(&g->state,0,sizeof g->state);
    live_reset(&g->live);m->gl_texture=NULL;m->capture_gpu=NULL;
    if(g->fixed) restore_fixed(m,g);
    InsertFence insert;
    DropFence drop;
    if(!extension("glFenceSync",&insert) || !extension("glDeleteSync",&drop))
        return !memchr(R(g->active,256),1,256);
    for(u32 i=0;i<256;i++){
        if(g->fences[i]) drop(g->fences[i]);
        g->fences[i]=NULL;
        if(GET(g->active+i,1)){
            g->fences[i]=insert(0x9117,0);
            if(!g->fences[i]) return 0;
        }
    }
    glFinish();
    return 1;
}

static u64 fence_command(Machine *m,Driver *g,const char *name,PROC proc)
{
    if(IS("glFenceSync")){
        InsertFence fn;memcpy(&fn,&proc,sizeof fn);
        for(u32 j=0;j<256;j++) if(!g->fences[j]){
            g->fences[j]=fn(U(0),U(1));
            if(!g->fences[j]) return 0;
            PUT(g->active+j,1,1);
            return SYNC_BASE+j;
        }
        return 0;
    }
    u64 i=A(0)-SYNC_BASE;
    if(i>=256 || !g->fences[i]) return IS("glClientWaitSync")?0x911d:0;
    void *fence=g->fences[i];
    if(IS("glDeleteSync")){
        DropFence fn;memcpy(&fn,&proc,sizeof fn);
        fn(fence);g->fences[i]=NULL;PUT(g->active+i,1,0);
    }else if(IS("glIsSync")){
        GLboolean (APIENTRY *fn)(void *);memcpy(&fn,&proc,sizeof fn);
        return fn(fence);
    }else if(IS("glClientWaitSync")){
        GLenum (APIENTRY *fn)(void *,GLbitfield,u64);memcpy(&fn,&proc,sizeof fn);
        return fn(fence,U(1),A(2));
    }else if(IS("glWaitSync")){
        void (APIENTRY *fn)(void *,GLbitfield,u64);memcpy(&fn,&proc,sizeof fn);
        fn(fence,U(1),A(2));
    }else if(IS("glGetSynciv") && U(2)<=CAP64/4){
        void (APIENTRY *fn)(void *,GLenum,GLsizei,GLsizei *,GLint *);
        memcpy(&fn,&proc,sizeof fn);
        fn(fence,U(1),(GLsizei)U(2),A(3)?(GLsizei *)M(A(3),4):NULL,
           (GLint *)M(A(4),4ull*U(2)));
    }
    return 0;
}
