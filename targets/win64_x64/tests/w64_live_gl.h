/* An unshown Win32 drawable only bootstraps WGL. Render into a pbuffer. */
#define COBJMACROS
#include <windows.h>
#include <GL/gl.h>
#include <d3d11.h>
#include "driver.h"

static void unused_post(Machine *m,void *t){(void)m;(void)t;abort();}

static void verify_texture(Machine *m,ID3D11DeviceContext *dc)
{
    ID3D11Texture2D *t=m->gl_texture,*stage=NULL;
    ID3D11Device *dev=m->gl_device;
    D3D11_TEXTURE2D_DESC d;
    ID3D11Texture2D_GetDesc(t,&d);
    d.Usage=D3D11_USAGE_STAGING;d.BindFlags=0;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    assert(SUCCEEDED(ID3D11Device_CreateTexture2D(dev,&d,NULL,&stage)));
    ID3D11DeviceContext_CopyResource(dc,(ID3D11Resource *)stage,(ID3D11Resource *)t);
    D3D11_MAPPED_SUBRESOURCE map;
    assert(SUCCEEDED(ID3D11DeviceContext_Map(dc,(ID3D11Resource *)stage,0,D3D11_MAP_READ,0,&map)));
    for(UINT y=0;y<d.Height;y++){
        const u32 *row=(const u32 *)((const u8 *)map.pData+y*map.RowPitch);
        for(UINT x=0;x<d.Width;x++) assert((row[x]&0xffffff)==(y<12?0xff0000u:0xffu));
    }
    ID3D11DeviceContext_Unmap(dc,(ID3D11Resource *)stage,0);
    ID3D11Texture2D_Release(stage);
}

static void pattern(void)
{
    glDisable(GL_SCISSOR_TEST);
    glClearColor(0,0,1,1);glClear(GL_COLOR_BUFFER_BIT);
    glEnable(GL_SCISSOR_TEST);glScissor(0,0,32,12);
    glClearColor(1,0,0,1);glClear(GL_COLOR_BUFFER_BIT);
}

static void offscreen_test(Machine *m)
{
    HWND window=CreateWindowExW(0,L"STATIC",L"",WS_POPUP,0,0,32,24,NULL,NULL,NULL,NULL);
    assert(window && !IsWindowVisible(window));
    m->host_hwnd=window;
    if(!gl_open(m)){
        DestroyWindow(window);m->host_hwnd=NULL;
        assert(!getenv("W64_REQUIRE_PBO"));
        puts("No WGL pbuffer ICD");return;
    }
    printf("WGL %s\n",(const char *)glGetString(GL_RENDERER));
    m->post_gpu=unused_post;
    u32 *buf=(u32 *)M(m->d.framebuffer,3072),exact[768];
    pattern();
    assert(gl_present(m) && !m->capture_gpu && !m->gl_texture);
    memcpy(exact,buf,sizeof exact);
    assert((exact[0]&0xffffff)==255 && (exact[767]&0xffffff)==0xff0000);
    memset(buf,0,sizeof exact);
    m->live_gl=1;
    glPixelStorei(GL_PACK_ALIGNMENT,8);
    for(int i=0;i<6;i++){
        assert(gl_present(m) && !m->gl_texture);
        glFinish(); /* deterministic completion for this test only */
        if(!i) assert(!buf[0]);
        else assert(!memcmp(buf,exact,sizeof exact));
    }
    GLint align,pack;
    glGetIntegerv(GL_PACK_ALIGNMENT,&align);glGetIntegerv(0x88ed,&pack);
    assert(align==8 && !pack && m->capture_gpu);
    u32 len=w_size(m);
    u8 *saved=malloc(len);
    assert(saved && w_checkpoint(m,saved,0));
    for(int j=0;j<2;j++){
        glDisable(GL_SCISSOR_TEST);glClearColor(0,1,0,1);glClear(GL_COLOR_BUFFER_BIT);
        assert(gl_present(m));
        assert(w_restore(m,saved,len) && !memcmp(exact,buf,sizeof exact));
        assert(!m->capture_gpu && !m->gl_texture);
        pattern();
        assert(gl_present(m) && !memcmp(exact,buf,sizeof exact));
    }
    free(saved);
    puts("PBO and restore passed");
    m->release(m);
    ID3D11Device *dev=NULL;
    ID3D11DeviceContext *dc=NULL;
    if(SUCCEEDED(D3D11CreateDevice(NULL,D3D_DRIVER_TYPE_HARDWARE,NULL,0,NULL,0,7,&dev,NULL,&dc))){
        m->gl_device=dev;
        assert(gl_open(m));
        pattern();
        assert(gl_present(m) && glIsEnabled(GL_SCISSOR_TEST));
        if(m->gl_texture){
            verify_texture(m,dc);
            puts("DX interop2 passed");
        }else puts("DX interop2 unavailable");
        m->release(m);
        ID3D11DeviceContext_Release(dc);ID3D11Device_Release(dev);
    }
    m->live_gl=0;m->gl_device=m->host_hwnd=NULL;m->post_gpu=NULL;
    DestroyWindow(window);
}
