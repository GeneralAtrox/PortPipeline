/* Virtual WSI over the shared host. Neither a native window nor a driver handle
   is exposed to the guest. Swapchain images use ordinary offscreen storage. */
#include "bridge.h"

static const char *const extra[]={
    "vkGetInstanceProcAddr","vkGetDeviceProcAddr","vkEnumerateInstanceVersion",
    "vkGetPhysicalDeviceFeatures2","vkGetPhysicalDeviceProperties2",
    "vkGetPhysicalDeviceSurfaceSupportKHR","vkGetPhysicalDeviceSurfaceCapabilitiesKHR",
    "vkGetPhysicalDeviceSurfaceCapabilities2KHR","vkGetPhysicalDeviceSurfaceFormatsKHR",
    "vkGetPhysicalDeviceSurfacePresentModesKHR","vkDestroySurfaceKHR",
    "vkCreateSwapchainKHR","vkDestroySwapchainKHR","vkGetSwapchainImagesKHR",
    "vkAcquireNextImageKHR","vkQueuePresentKHR","vkCmdBindPipeline",
    "vkCmdPushConstants","vkCmdDrawIndexedIndirect","vkCmdPushDescriptorSetKHR",
    "vkCreateWin32SurfaceKHR","vkGetPhysicalDeviceWin32PresentationSupportKHR",
    "vkEnumeratePhysicalDevices","vkCreateDevice","vkGetDeviceQueue"
};

static u64 lookup(Machine *m,const char *symbol)
{
    for(u32 i=0;i<m->p->count;i++){
        const WImport *imp=m->p->imports+i;
        if(imp->service==m->vk_service && !strcmp(symbol,imp->name)) return IMPORT64+8ull*i;
    }
    for(u32 i=0;i<sizeof extra/sizeof *extra;i++){
        if(strcmp(symbol,extra[i])) continue;
        m->procs[i]=extra[i];return PROC64+8ull*i;
    }
    return 0;
}

static u64 list(Machine *m,u64 count,u64 out,const void *rows,u32 n,u32 stride)
{
    if(!count) return VKERR;
    u32 take=out?(u32)GET(count,4):n;
    if(take>n) take=n;
    if(take && out) memcpy(M(out,take*stride),rows,take*stride);
    PUT(count,4,take);return take<n?5:0;
}

static u64 present(Machine *m,Chain *v,u64 p)
{
    Device *d=&m->d;
    if(!v || !p || GET(p+32,4)!=1 || GET(GET(p+40,8),8)!=VKSWAP) return VKERR;
    u32 index=(u32)GET(GET(p+48,8),4);
    if(index>=v->count || !(v->acquired&(1u<<index))) return VKERR;
    if(!vk_pixels(m,v,index,p)) return VKERR;
    if(GET(p+56,8)) PUT(GET(p+56,8),4,0);
    v->acquired&=~(1u<<index);
    d->frames++;
    u32 min_ms=(u32)(d->frames*1000ull/60);
    if(d->ms<min_ms) d->ms=min_ms;
    if(m->mix_frame) m->mix_frame(m);
    if(m->present) m->present(m);
    m->posted=1;
    return 0;
}

static u64 swap(Machine *m,const char *name)
{
    Device *d=&m->d;
    u64 a=A(0),b=A(1),c=A(2);
    Chain *v=d->vk?(Chain *)M(d->vk,sizeof(Chain)):NULL;
    if(IS("vkQueuePresentKHR")) return vk_valid(m,a,"VkQueue")?present(m,v,b):VKERR;
    if(!vk_valid(m,a,"VkDevice")) return VKERR;
    if(IS("vkCreateSwapchainKHR")){
        if(!d->surface || GET(b+24,8)!=d->surface || !A(3)) return VKERR;
        u32 count=(u32)GET(b+32,4),format=(u32)GET(b+36,4);
        u32 w=(u32)GET(b+44,4),h=(u32)GET(b+48,4);
        if(!w || !h || w>8192 || h>8192 || count<2 || count>8 || (format!=44 && format!=50)) return VKERR;
        if(v){vk_images(m,v,0);w_free(m,d->framebuffer);}
        else d->vk=w_alloc(m,sizeof(Chain));
        if(!d->vk) return VKERR;
        v=(Chain *)M(d->vk,sizeof(Chain));
        memset(v,0,sizeof *v);v->width=w;v->height=h;v->count=count;v->format=format;v->device=a;
        d->width=w;d->height=h;d->framebuffer=w_alloc(m,4ull*w*h);
        if(!d->framebuffer || !vk_images(m,v,1)) return VKERR;
        PUT(A(3),8,VKSWAP);return 0;
    }
    if(!v || b!=VKSWAP || a!=v->device) return VKERR;
    if(IS("vkDestroySwapchainKHR")){
        vk_images(m,v,0);w_free(m,d->vk);w_free(m,d->framebuffer);
        d->vk=d->framebuffer=0;return 0;
    }
    if(IS("vkGetSwapchainImagesKHR")) return list(m,c,A(3),v->images,v->count,8);
    for(u32 i=0;i<v->count;i++){
        u32 j=v->next++%v->count;
        if(v->acquired&(1u<<j)) continue;
        if(!vk_signal(m,A(3),A(4))) return VKERR;
        PUT(A(5),4,j);v->acquired|=1u<<j;return 0;
    }
    return c?2:1;
}

u64 w_vulkan(Machine *m,const char *name)
{
    Device *d=&m->d;
    u64 a=A(0),b=A(1),c=A(2);
    if(IS("SDL_Vulkan_LoadLibrary")) return !a || w_module(m,a)==VKLIB64;
    if(IS("SDL_Vulkan_GetVkGetInstanceProcAddr")) return lookup(m,"vkGetInstanceProcAddr");
    if(IS("SDL_Vulkan_GetInstanceExtensions")){
        if(!d->extensions){
            d->extensions=w_alloc(m,16);
            PUT(d->extensions,8,w_copy(m,"VK_KHR_surface",15));
            PUT(d->extensions+8,8,w_copy(m,"VK_KHR_win32_surface",21));
        }
        if(a) PUT(a,4,2);
        return d->extensions;
    }
    if(IS("SDL_Vulkan_CreateSurface")){
        if(!a || a!=d->window || !vk_valid(m,b,"VkInstance") || c || !A(3)) return 0;
        d->surface=VKSURFACE;PUT(A(3),8,d->surface);return 1;
    }
    if(IS("vkCreateWin32SurfaceKHR")){
        /* VkWin32SurfaceCreateInfoKHR carries a guest HWND at offset 32.
           Never forward the guest window or HINSTANCE to the host ICD. */
        if(!vk_valid(m,a,"VkInstance") || !w_try_ptr(m,b,40,0) || c ||
           !w_try_ptr(m,A(3),8,1) || GET(b,4)!=1000009000 || GET(b+8,8) || GET(b+16,4)) return VKERR;
        u64 hwnd=GET(b+32,8);
        if(!hwnd) return VKERR;
        for(u32 j=0;j<16;j++){
            GuestWindow *w=d->windows+j;
            if(w->hwnd!=hwnd) continue;
            s32 at[2];w_client(d,hwnd,at);
            u32 edge=(u32)at[0]-w->x,top=(u32)at[1]-w->y;
            if(w->width<=edge*2 || w->height<=top+edge) return VKERR;
            d->ww=w->width-2*edge;d->wh=w->height-top-edge;
            d->surface=VKSURFACE;PUT(A(3),8,d->surface);return 0;
        }
        return VKERR;
    }
    if(IS("vkGetPhysicalDeviceWin32PresentationSupportKHR"))
        return vk_valid(m,a,"VkPhysicalDevice") && !b;
    if(IS("vkDestroySurfaceKHR")){if(b==VKSURFACE) d->surface=0;return 0;}
    if(IS("lookup") || IS("vkGetInstanceProcAddr") || IS("vkGetDeviceProcAddr")){
        if(!b || (IS("vkGetDeviceProcAddr") && !vk_valid(m,a,"VkDevice"))) return 0;
        if(IS("vkGetInstanceProcAddr") && a && !vk_valid(m,a,"VkInstance")) return 0;
        return lookup(m,STR(b));
    }
    if(strstr(name,"Swapchain") || IS("vkAcquireNextImageKHR") || IS("vkQueuePresentKHR")) return swap(m,name);
    if(!strncmp(name,"vkGetPhysicalDeviceSurface",26)){
        if(!vk_valid(m,a,"VkPhysicalDevice") || !d->surface) return VKERR;
        if(IS("vkGetPhysicalDeviceSurfaceSupportKHR")){
            if(c!=d->surface) return VKERR;
            PUT(A(3),4,1);return 0;
        }
        if(IS("vkGetPhysicalDeviceSurfaceCapabilities2KHR")){b=GET(b+16,8);c+=16;}
        if(b!=d->surface) return VKERR;
        u32 caps[]={2,8,d->ww,d->wh,1,1,8192,8192,1,1,1,1,0x13};
        const u32 formats[]={44,0,50,0},modes[]={2,0};
        if(IS("vkGetPhysicalDeviceSurfaceFormatsKHR")) return list(m,c,A(3),formats,2,8);
        if(IS("vkGetPhysicalDeviceSurfacePresentModesKHR")) return list(m,c,A(3),modes,2,4);
        memcpy(M(c,sizeof caps),caps,sizeof caps);return 0;
    }
    return vk_backend(m,name);
}
