/* The same list drives ABI registration and typed dispatch. */
#define GL_CALL(name,words,call) API(opengl32, name, words, gl)
#include "gl11.inc"
#undef GL_CALL
/* Two legacy loader spellings omit Tex. Retain the canonical exports too. */
API(opengl32, glGetLevelParameterfv, 4, gl)
API(opengl32, glGetLevelParameteriv, 4, gl)
API(opengl32, wglCopyContext, 3, wgl)
API(opengl32, wglCreateContext, 1, wgl)
API(opengl32, wglCreateLayerContext, 2, wgl)
API(opengl32, wglDeleteContext, 1, wgl)
API(opengl32, wglDescribeLayerPlane, 5, wgl)
API(opengl32, wglGetCurrentContext, 0, wgl)
API(opengl32, wglGetCurrentDC, 0, wgl)
API(opengl32, wglGetLayerPaletteEntries, 5, wgl)
API(opengl32, wglGetProcAddress, 1, wgl)
API(opengl32, wglMakeCurrent, 2, wgl)
API(opengl32, wglRealizeLayerPalette, 3, wgl)
API(opengl32, wglSetLayerPaletteEntries, 5, wgl)
API(opengl32, wglShareLists, 2, wgl)
API(opengl32, wglSwapLayerBuffers, 2, wgl)
API(opengl32, wglUseFontBitmapsA, 4, wgl)
API(opengl32, wglUseFontOutlinesA, 8, wgl)
API(opengl32, wglChoosePixelFormat, 2, gl_format)
API(opengl32, wglDescribePixelFormat, 4, gl_format)
API(opengl32, wglGetPixelFormat, 1, gl_format)
API(opengl32, wglSetPixelFormat, 3, gl_format)
API(opengl32, wglSwapBuffers, 1, gl_format)
API(opengl32, wglSwapIntervalEXT, 1, wgl)
API(opengl32, wglGetSwapIntervalEXT, 0, wgl)
API(opengl32, wglGetExtensionsStringARB, 1, wgl)
API(opengl32, wglGetExtensionsStringEXT, 0, wgl)
#define GL_EXT(name,words,signature,args) API(opengl32, name, words, gl)
#include "extensions.inc"
#undef GL_EXT
/* GL-only programs can still resolve GDI's pixel-format API dynamically. */
#if defined(W32_REGISTER) && !defined(W32_HAS_GDI)
API(gdi32, ChoosePixelFormat, 2, gl_format)
API(gdi32, DescribePixelFormat, 4, gl_format)
API(gdi32, SetPixelFormat, 3, gl_format)
API(gdi32, GetPixelFormat, 1, gl_format)
API(gdi32, SwapBuffers, 1, gl_format)
#endif
