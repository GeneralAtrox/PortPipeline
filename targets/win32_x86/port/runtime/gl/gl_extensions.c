#include "context.h"

/* Never return a driver address to the guest. A failed ICD lookup may
 * return a sentinel instead of NULL. */
PROC gl_extension(const char *name)
{
    if (!strcmp(name,"glPointParametersfEXT")) name="glPointParameterfEXT";
    PROC p=wglGetProcAddress(name);
    return (uintptr_t)p<=3 || (uintptr_t)p==UINTPTR_MAX ? NULL : p;
}

const char *gl_capabilities(void)
{
    static char result[256];
    const char *host=(const char *)glGetString(GL_EXTENSIONS);
    strcpy_s(result,sizeof result,"WGL_EXT_swap_control ");
    if (!host) return result;
    if (gl_extension("glActiveTextureARB") && gl_extension("glClientActiveTextureARB") &&
        gl_extension("glMultiTexCoord2fARB")) strcat_s(result,sizeof result,"GL_ARB_multitexture ");
    if (gl_extension("glPointParameterfEXT") && gl_extension("glPointParameterfvEXT"))
        strcat_s(result,sizeof result,"GL_EXT_point_parameters ");
    if (gl_extension("glColorTableEXT") && strstr(host,"GL_EXT_paletted_texture") &&
        strstr(host,"GL_EXT_shared_texture_palette"))
        strcat_s(result,sizeof result,"GL_EXT_paletted_texture GL_EXT_shared_texture_palette ");
    if (strstr(host,"GL_EXT_bgra")) strcat_s(result,sizeof result,"GL_EXT_bgra ");
    return result;
}

u32 gl_extensions(GLContext *g,WApi api,const u32 *a)
{
    switch (api) {
#define GL_EXT(name,words,signature,args) case A_##name: { \
        PROC p=gl_extension(#name); \
        void (APIENTRY *fn) signature; \
        if (!p) return w_error(127); \
        memcpy(&fn,&p,sizeof fn); \
        fn args; return 0; }
#include "extensions.inc"
#undef GL_EXT
    default: return w_error(127);
    }
}
