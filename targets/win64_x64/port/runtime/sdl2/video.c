/* SDL2 x64 guest structures. Texture storage follows the same checked pixel layout. */
#include "w64.h"
#define XRGB 0x16161804u
#define ARGB 0x16362004u
#define INDEX8 0x13000801u

static u64 surface(Machine *m,u32 w,u32 h,u32 depth,u32 pitch,u64 pixels)
{
    if(!w || !h || w>4096 || h>4096 || (depth!=8 && depth!=32)) return 0;
    if(!pitch) pitch=(w*depth/8+3)&~3u;
    if(pitch<w*depth/8 || pitch>16384) return 0;
    u64 s=w_alloc(m,96),f=w_alloc(m,56);
    PUT(s,4,pixels?1:0);
    PUT(s+8,8,f); PUT(s+16,4,w); PUT(s+20,4,h); PUT(s+24,4,pitch);
    if(!pixels) pixels=w_alloc(m,pitch*h);
    if(!pixels) return 0;
    PUT(s+32,8,pixels); PUT(s+72,4,w);PUT(s+76,4,h);PUT(s+88,4,1);
    PUT(f,4,depth==8?INDEX8:ARGB); PUT(f+16,1,depth);PUT(f+17,1,depth/8);
    if(depth==8){
        u64 palette=w_alloc(m,24);
        PUT(f+8,8,palette);PUT(palette,4,256);PUT(palette+8,8,w_alloc(m,1024));
    }else{
        PUT(f+20,4,0xff0000);PUT(f+24,4,0xff00);PUT(f+28,4,255);PUT(f+32,4,0xff000000);
        PUT(f+40,4,0x18000810);
    }
    return s;
}

static void release(Machine *m,u64 s)
{
    if(!s) return;
    u64 f=GET(s+8,8),p=GET(f+8,8);
    if(p){w_free(m,GET(p+8,8));w_free(m,p);}
    if(!GET(s,4)) w_free(m,GET(s+32,8));
    w_free(m,f);w_free(m,s);
}

typedef struct Rect {s32 x,y,w,h;} Rect;

static int blit(Machine *m,u64 src,u64 from,u64 dest,u64 to,int scale)
{
    if(!src || !dest) return -1;
    s32 sw=(s32)GET(src+16,4),sh=(s32)GET(src+20,4),dw=(s32)GET(dest+16,4),dh=(s32)GET(dest+20,4);
    Rect r={0,0,sw,sh},d={0,0,dw,dh};
    if(from) memcpy(&r,R(from,16),16);
    if(to) memcpy(&d,R(to,16),16);
    if(!scale){d.w=r.w;d.h=r.h;}
    if(r.x<0 || r.y<0 || r.w<=0 || r.h<=0 || r.x>sw-r.w || r.y>sh-r.h ||
       d.w<=0 || d.h<=0 || d.w>8192 || d.h>8192 || dw>4096 || dh>4096 || sw>4096 || sh>4096) return -1;
    u64 sf=GET(src+8,8),df=GET(dest+8,8),pal=GET(sf+8,8);
    u32 sb=(u32)GET(sf+17,1),db=(u32)GET(df+17,1);
    if((sb!=1 && sb!=4) || (db!=4 && !(db==1 && sb==1))) return -1;
    u8 *colors=pal?R(GET(pal+8,8),1024):NULL;
    for(int y=0;y<d.h;y++){
        s64 dy=(s64)d.y+y;
        if(dy<0 || dy>=dh) continue;
        u64 sy=(u64)(r.y+y*r.h/d.h);
        u8 *in=R(GET(src+32,8)+sy*GET(src+24,4),sb*(u32)sw);
        u8 *out=M(GET(dest+32,8)+(u64)dy*GET(dest+24,4),db*(u32)dw);
        for(int x=0;x<d.w;x++){
            s64 dx=(s64)d.x+x;
            if(dx<0 || dx>=dw) continue;
            u8 *v=in+sb*(r.x+x*r.w/d.w);
            if(sb==db) memcpy(out+dx*db,v,db);
            else if(colors){
                u8 *rgb=colors+4u*(*v);
                u32 pixel=((u32)rgb[0]<<16)|((u32)rgb[1]<<8)|rgb[2];
                memcpy(out+dx*4,&pixel,4);
            }
        }
    }
    return 0;
}

static void fill(Machine *m,u64 s,u64 rect,u32 color)
{
    s32 w=(s32)GET(s+16,4),h=(s32)GET(s+20,4);
    Rect r={0,0,w,h};
    if(rect) memcpy(&r,R(rect,16),16);
    u32 n=(u32)GET(GET(s+8,8)+17,1);
    if((n!=1 && n!=4) || w>4096 || h>4096) abort();
    for(int y=0;y<h;y++) if(y>=r.y && y<(s64)r.y+r.h){
        u8 *p=M(GET(s+32,8)+y*GET(s+24,4),n*w);
        for(int x=0;x<w;x++) if(x>=r.x && x<(s64)r.x+r.w) memcpy(p+x*n,&color,n);
    }
}

u64 w_video(Machine *m,const char *name)
{
    Device *d=&m->d;
    u64 a=A(0),b=A(1),c=A(2);
    if(IS("SDL_CreateWindow")){
        d->ww=U(3);d->wh=U(4);d->flags=U(5)|4|0x200|0x400;
        d->screen=surface(m,320,200,32,0,0);return d->screen;
    }
    if(IS("SDL_CreateRenderer") || IS("SDL_GetWindowSurface")) return d->screen;
    if(IS("SDL_GetWindowID") || IS("SDL_GetNumVideoDisplays")) return 1;
    if(IS("SDL_GetWindowFlags")) return d->flags;
    if(IS("SDL_SetWindowSize")){d->ww=U(1);d->wh=U(2);return 0;}
    if(IS("SDL_GetWindowSize") || IS("SDL_GetRendererOutputSize")){
        if(b) PUT(b,4,d->ww);
        if(c) PUT(c,4,d->wh);
        return 0;
    }
    if(IS("SDL_GetRendererInfo")){
        memset(M(b,88),0,88);PUT(b,8,d->scratch+128);PUT(b+8,4,10);PUT(b+12,4,1);
        PUT(b+16,4,ARGB);PUT(b+80,4,4096);PUT(b+84,4,4096);return 0;
    }
    if(IS("SDL_GetCurrentDisplayMode") || IS("SDL_GetDisplayBounds")){
        int mode=IS("SDL_GetCurrentDisplayMode");
        memset(M(b,mode?24:16),0,mode?24:16);
        if(mode){PUT(b,4,XRGB);PUT(b+12,4,60);}
        PUT(b+(mode?4:8),4,1280);PUT(b+(mode?8:12),4,960);return 0;
    }
    if(IS("SDL_CreateRGBSurface")) return surface(m,U(1),U(2),U(3),0,0);
    if(IS("SDL_CreateRGBSurfaceWithFormatFrom")){
        u32 depth=U(5)==INDEX8?8:32;
        u64 s=surface(m,U(1),U(2),depth,U(4),a);
        if(s && !a){
            // A preallocated surface may acquire a different texture buffer on every lock.
            w_free(m,GET(s+32,8));PUT(s+32,8,0);PUT(s,4,1);
        }
        return s;
    }
    if(IS("SDL_CreateRGBSurfaceFrom"))
        return surface(m,U(1),U(2),U(3),U(4),a);
    if(IS("SDL_SetPaletteColors")){
        if(c>256 || A(3)>256-c) return BAD64;
        memcpy(M(GET(a+8,8)+4*c,4*A(3)),R(b,4*A(3)),4*A(3));return 0;
    }
    if(IS("SDL_CreateTexture")) return surface(m,U(3),U(4),32,0,0);
    if(IS("SDL_CreateTextureFromSurface")){
        u64 t=surface(m,(u32)GET(b+16,4),(u32)GET(b+20,4),32,0,0);
        return blit(m,b,0,t,0,0)?0:t;
    }
    if(IS("SDL_LockTexture")){
        u64 pixels=GET(a+32,8),pitch=GET(a+24,4);
        if(b) pixels+=GET(b+4,4)*pitch+4*GET(b,4);
        PUT(c,8,pixels);PUT(A(3),4,pitch);return 0;
    }
    if(IS("SDL_FreeSurface") || IS("SDL_DestroyTexture")){release(m,a);return 0;}
    if(IS("SDL_FillRect")){fill(m,a,b,(u32)c);return 0;}
    if(IS("SDL_UpperBlit") || IS("SDL_LowerBlit")) return (u32)blit(m,a,b,c,A(3),0);
    if(IS("SDL_SetRenderTarget")){d->target=b;return 0;}
    if(IS("SDL_SetRenderDrawColor")){d->color=(U(1)<<16)|(U(2)<<8)|U(3);return 0;}
    u64 target=d->target?d->target:d->screen;
    if(IS("SDL_RenderClear")){fill(m,target,0,d->color);return 0;}
    if(IS("SDL_RenderCopy")) return (u32)blit(m,b,c,target,A(3),1);
    if(IS("SDL_RenderPresent") || IS("SDL_UpdateWindowSurface") || IS("SDL_UpdateWindowSurfaceRects")){
        d->frames++;d->ms=(d->frames*1000u)/35u>d->ms?(d->frames*1000u)/35u:d->ms;
        w_mix(m,d->rate/35);
        if(m->present) m->present(m);
        m->posted=1;
    }
    return 0;
}
