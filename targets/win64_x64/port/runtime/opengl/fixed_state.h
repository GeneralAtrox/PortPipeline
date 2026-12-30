/* Save the compatibility profile only for statically imported GL 1.1.
   The SDL shader path keeps its own context and live presentation policy. */
typedef struct FixedState {
    GLfloat model[16],projection[16],texture[16],color[4],clear[4],factor,units,alpha_ref;
    GLdouble depth;
    GLint alpha_func,mode,viewport[4],scissor[4],poly[2],face,cull,src,dst,depth_func,stencil,mask;
    GLint read,draw,pack,unpack,texture2d,texture3d,volume;
    GLboolean rgba[4],write,enabled[12];
} FixedState;
static const GLenum capabilities[]={GL_ALPHA_TEST,GL_BLEND,GL_CULL_FACE,GL_DEPTH_TEST,
    GL_DITHER,GL_SCISSOR_TEST,GL_STENCIL_TEST,GL_TEXTURE_2D,GL_POLYGON_OFFSET_FILL,
    GL_POLYGON_OFFSET_LINE,GL_POLYGON_OFFSET_POINT,GL_LIGHTING};

static int capture_fixed(Machine *m)
{
    Driver *g=m->gpu;
    FixedState *f=(FixedState *)M(g->fixed,sizeof *f);
    glGetIntegerv(GL_ALPHA_TEST_FUNC,&f->alpha_func);
    glGetFloatv(GL_ALPHA_TEST_REF,&f->alpha_ref);
    glGetFloatv(GL_MODELVIEW_MATRIX,f->model);
    glGetFloatv(GL_PROJECTION_MATRIX,f->projection);
    glGetFloatv(GL_TEXTURE_MATRIX,f->texture);
    glGetFloatv(GL_COLOR_CLEAR_VALUE,f->clear);
    glGetFloatv(GL_CURRENT_COLOR,f->color);
    glGetFloatv(GL_POLYGON_OFFSET_FACTOR,&f->factor);
    glGetFloatv(GL_POLYGON_OFFSET_UNITS,&f->units);
    glGetDoublev(GL_DEPTH_CLEAR_VALUE,&f->depth);
    glGetIntegerv(GL_MATRIX_MODE,&f->mode);
    glGetIntegerv(GL_VIEWPORT,f->viewport);
    glGetIntegerv(GL_SCISSOR_BOX,f->scissor);
    glGetIntegerv(GL_POLYGON_MODE,f->poly);
    glGetIntegerv(GL_FRONT_FACE,&f->face);
    glGetIntegerv(GL_CULL_FACE_MODE,&f->cull);
    glGetIntegerv(GL_BLEND_SRC,&f->src);
    glGetIntegerv(GL_BLEND_DST,&f->dst);
    glGetIntegerv(GL_DEPTH_FUNC,&f->depth_func);
    glGetIntegerv(GL_STENCIL_CLEAR_VALUE,&f->stencil);
    glGetIntegerv(GL_STENCIL_WRITEMASK,&f->mask);
    glGetIntegerv(GL_READ_BUFFER,&f->read);
    glGetIntegerv(GL_DRAW_BUFFER,&f->draw);
    glGetIntegerv(GL_PACK_ALIGNMENT,&f->pack);
    glGetIntegerv(GL_UNPACK_ALIGNMENT,&f->unpack);
    glGetIntegerv(GL_TEXTURE_BINDING_2D,&f->texture2d);
    if(g->volumes){glGetIntegerv(0x806a,&f->texture3d);f->volume=glIsEnabled(0x806f);} /* GL_TEXTURE_3D */
    glGetBooleanv(GL_COLOR_WRITEMASK,f->rgba);
    glGetBooleanv(GL_DEPTH_WRITEMASK,&f->write);
    for(u32 j=0;j<sizeof capabilities/sizeof *capabilities;j++) f->enabled[j]=glIsEnabled(capabilities[j]);
    return 1;
}

static void restore_fixed(Machine *m,Driver *g)
{
    const FixedState *f=(const FixedState *)R(g->fixed,sizeof *f);
    glAlphaFunc((GLenum)f->alpha_func,f->alpha_ref);
    glMatrixMode(GL_MODELVIEW);glLoadMatrixf(f->model);
    glMatrixMode(GL_PROJECTION);glLoadMatrixf(f->projection);
    glMatrixMode(GL_TEXTURE);glLoadMatrixf(f->texture);
    glMatrixMode((GLenum)f->mode);
    glColor4fv(f->color);
    glClearColor(f->clear[0],f->clear[1],f->clear[2],f->clear[3]);
    glPolygonOffset(f->factor,f->units);glClearDepth(f->depth);
    glViewport(f->viewport[0],f->viewport[1],f->viewport[2],f->viewport[3]);
    glScissor(f->scissor[0],f->scissor[1],f->scissor[2],f->scissor[3]);
    glPolygonMode(GL_FRONT,(GLenum)f->poly[0]);glPolygonMode(GL_BACK,(GLenum)f->poly[1]);
    glFrontFace((GLenum)f->face);glCullFace((GLenum)f->cull);
    glBlendFunc((GLenum)f->src,(GLenum)f->dst);glDepthFunc((GLenum)f->depth_func);
    glClearStencil(f->stencil);glStencilMask((GLuint)f->mask);
    glReadBuffer((GLenum)f->read);glDrawBuffer((GLenum)f->draw);
    glPixelStorei(GL_PACK_ALIGNMENT,f->pack);glPixelStorei(GL_UNPACK_ALIGNMENT,f->unpack);
    glBindTexture(GL_TEXTURE_2D,(GLuint)f->texture2d);
    if(g->volumes){
        glBindTexture(0x806f,(GLuint)f->texture3d);
        if(f->volume) glEnable(0x806f);else glDisable(0x806f);
    }
    glColorMask(f->rgba[0],f->rgba[1],f->rgba[2],f->rgba[3]);glDepthMask(f->write);
    for(u32 j=0;j<sizeof capabilities/sizeof *capabilities;j++){
        if(f->enabled[j]) glEnable(capabilities[j]);else glDisable(capabilities[j]);
    }
    m->capture_gpu=capture_fixed;
}
