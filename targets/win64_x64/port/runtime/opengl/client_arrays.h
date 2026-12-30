/* GL 1.1 client arrays. Keep guest addresses in rewindable storage. Install
   real pointers only during a bounded draw and pop them before returning. */
static u32 element_bytes(u32 type)
{
    switch(type){
    case GL_BYTE:case GL_UNSIGNED_BYTE:return 1;
    case GL_SHORT:case GL_UNSIGNED_SHORT:return 2;
    case GL_INT:case GL_UNSIGNED_INT:case GL_FLOAT:return 4;
    case GL_DOUBLE:return 8;
    default:return 0;
    }
}
static int client_command(Machine *m,Driver *g,const char *name)
{
    static const GLenum kind[]={GL_VERTEX_ARRAY,GL_NORMAL_ARRAY,GL_COLOR_ARRAY,GL_TEXTURE_COORD_ARRAY};
    static const char *const pointer_name[]={"glVertexPointer","glNormalPointer","glColorPointer","glTexCoordPointer"};
    int enable=IS("glEnableClientState"),toggle=enable || IS("glDisableClientState");
    int elements=IS("glDrawElements"),arrays=IS("glDrawArrays");
    ClientArray *v=(ClientArray *)M(g->active+256,4*sizeof *v);
    int active=0;
    for(int i=0;i<4;i++){
        if(toggle && U(0)==kind[i]){
            v[i].enabled=(u32)enable;
            if(!enable || !v[i].vbo) glDisableClientState(kind[i]);
            else glEnableClientState(kind[i]);
            return 1;
        }
        if(!elements && !arrays && IS(pointer_name[i])){
            u32 j=i!=1;
            u32 size=j?U(0):3,type=U(j);
            if(size>4 || size<(i==2?3u:i==0?2u:1u) || !element_bytes(type) || U(j+1)>INT_MAX)
                return 1;
            if(i!=2 && type!=GL_SHORT && type!=GL_INT && type!=GL_FLOAT &&
               type!=GL_DOUBLE && !(i==1 && type==GL_BYTE)) return 1;
            v[i].vbo=g->buffers && buffer_bound(0);
            if(v[i].vbo){
                v[i].addr=0;
                if(v[i].enabled) glEnableClientState(kind[i]);
                return 0; /* Generated VBO offset adapter. */
            }
            v[i].addr=A(j+2);v[i].size=size;v[i].stride=U(j+1);v[i].type=type;
            glDisableClientState(kind[i]);return 1;
        }
        if(v[i].enabled && v[i].addr) active=1;
    }
    if(!arrays && !elements) return 0;
    if(elements && g->buffers && buffer_bound(1)) return active; /* Cannot bound CPU reads using GPU indices. */
    if(!active && !elements) return 0;
    if(active && g->buffers && buffer_bound(0)) return 1;
    u32 n=elements?U(1):U(2),last=0;
    if(!n || n>INT_MAX) return 1;
    const u8 *indices=NULL;
    if(elements){
        u32 width=U(2)==GL_UNSIGNED_BYTE?1:U(2)==GL_UNSIGNED_SHORT?2:U(2)==GL_UNSIGNED_INT?4:0;
        indices=w_try_ptr(m,A(3),(u64)n*width,0);
        if(!width || !indices) return 1;
        for(u32 j=0;j<n;j++){
            u32 index=0;memcpy(&index,indices+(u64)width*j,width);
            if(index>last) last=index;
        }
    }else{
        if(U(1)>INT_MAX-n) return 1;
        last=U(1)+n-1;
    }
    const void *data[4]={0};
    for(int i=0;i<4;i++) if(v[i].enabled && v[i].addr){
        u32 bytes=v[i].size*element_bytes(v[i].type);
        u64 span=bytes+(u64)last*(v[i].stride?v[i].stride:bytes);
        data[i]=w_try_ptr(m,v[i].addr,span,0);
        if(!data[i]) return 1;
    }
    glPushClientAttrib(GL_CLIENT_VERTEX_ARRAY_BIT);
    for(int i=0;i<4;i++) if(data[i]){
        GLint size=(GLint)v[i].size,stride=(GLint)v[i].stride;
        GLenum type=v[i].type;
        if(i==0) glVertexPointer(size,type,stride,data[i]);
        if(i==1) glNormalPointer(type,stride,data[i]);
        if(i==2) glColorPointer(size,type,stride,data[i]);
        if(i==3) glTexCoordPointer(size,type,stride,data[i]);
        glEnableClientState(kind[i]);
    }
    ++m->d.draws;
    if(elements) glDrawElements(U(0),(int)n,U(2),indices);
    else glDrawArrays(U(0),(int)U(1),(int)n);
    glPopClientAttrib();
    return 1;
}
