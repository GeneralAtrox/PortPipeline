/* Small deterministic command fixture. No shader emulation or ICD dependency. */
#include "bridge.h"
#ifndef W64_ICD
enum {INSTANCE=1,PHYSICAL,DEVICE,QUEUE,IMAGE,COMMAND,POOL,MEMORY,BUFFER,FENCE,SEMAPHORE};
typedef struct Item {
    u64 bytes,addr,image;
    u32 kind,color,state;
} Item;

static Item *item(Machine *m,u64 id,u32 kind)
{
    if(id<VKTOKEN || id>=VKTOKEN+512 || !m->d.target) return NULL;
    Item *t=(Item *)M(m->d.target+(id-VKTOKEN)*sizeof(Item),sizeof(Item));
    return t->kind==kind?t:NULL;
}

static u64 create(Machine *m,u32 kind)
{
    if(!m->d.target) m->d.target=w_alloc(m,512*sizeof(Item));
    for(u32 i=1;i<512;i++){
        Item *t=item(m,VKTOKEN+i,0);
        if(t){memset(t,0,sizeof *t);t->kind=kind;return VKTOKEN+i;}
    }
    return 0;
}

int vk_valid(Machine *m,u64 id,const char *type)
{
    u32 kind=!strcmp(type,"VkInstance")?INSTANCE:!strcmp(type,"VkPhysicalDevice")?PHYSICAL:
             !strcmp(type,"VkDevice")?DEVICE:!strcmp(type,"VkQueue")?QUEUE:0;
    return kind && item(m,id,kind);
}

int vk_images(Machine *m,Chain *v,int allocate)
{
    for(u32 i=0;i<v->count;i++){
        if(allocate) v->images[i]=create(m,IMAGE);
        Item *t=item(m,v->images[i],IMAGE);
        if(!t) return 0;
        if(allocate){
            t->bytes=4ull*v->width*v->height;t->addr=w_alloc(m,t->bytes);
            if(!t->addr) return 0;
        }else{w_free(m,t->addr);t->kind=0;}
    }
    return 1;
}

int vk_signal(Machine *m,u64 sem,u64 fence)
{
    Item *s=item(m,sem,SEMAPHORE),*f=item(m,fence,FENCE);
    if((sem && !s) || (fence && !f)) return 0;
    if(s) s->state=1;
    if(f) f->state=1;
    return 1;
}

int vk_pixels(Machine *m,Chain *v,u32 index,u64 p)
{
    Item *t=item(m,v->images[index],IMAGE);
    if(!t) return 0;
    for(u64 j=0;j<GET(p+16,4);j++){
        Item *s=item(m,GET(GET(p+24,8)+8*j,8),SEMAPHORE);
        if(!s || !s->state) return 0;
        s->state=0;
    }
    memcpy(M(m->d.framebuffer,t->bytes),R(t->addr,t->bytes),t->bytes);return 1;
}

static u64 submit(Machine *m,u64 p)
{
    for(u64 j=0;j<GET(p+16,4);j++){
        Item *s=item(m,GET(GET(p+24,8)+8*j,8),SEMAPHORE);
        if(!s || !s->state) return VKERR;
        s->state=0;
    }
    for(u64 j=0;j<GET(p+40,4);j++){
        Item *cmd=item(m,GET(GET(p+48,8)+8*j,8),COMMAND);
        if(!cmd || cmd->state!=2) return VKERR;
        Item *t=item(m,cmd->image,IMAGE);
        if(!t) return VKERR;
        u32 *pixels=(u32 *)M(t->addr,t->bytes);
        for(u64 k=0;k<t->bytes/4;k++) pixels[k]=cmd->color;
    }
    for(u64 j=0;j<GET(p+56,4);j++)
        if(!vk_signal(m,GET(GET(p+64,8)+8*j,8),0)) return VKERR;
    return 0;
}

static u32 channel(Machine *m,u64 a)
{
    float f;memcpy(&f,R(a,4),4);
    return f>=1?255:f>0?(u32)(f*255+0.5f):0;
}

u64 vk_backend(Machine *m,const char *name)
{
    u64 a=A(0),b=A(1),c=A(2);
    if(IS("vkEnumerateInstanceVersion")){PUT(a,4,0x401000);return 0;}
    if(IS("vkCreateInstance") && !b && c){PUT(c,8,create(m,INSTANCE));return 0;}
    if(IS("vkEnumeratePhysicalDevices") && item(m,a,INSTANCE)){
        if(c && !GET(b,4)) return 5;
        if(c) PUT(c,8,create(m,PHYSICAL));
        PUT(b,4,1);return 0;
    }
    if(IS("vkCreateDevice") && item(m,a,PHYSICAL)){PUT(A(3),8,create(m,DEVICE));return 0;}
    if(IS("vkQueueSubmit") && item(m,a,QUEUE)){
        for(u32 i=0;i<U(1);i++) if(submit(m,c+72ull*i)) return VKERR;
        return vk_signal(m,0,A(3))?0:VKERR;
    }
    Item *cmd=item(m,a,COMMAND);
    if(cmd){
        if(IS("vkBeginCommandBuffer")){cmd->state=1;cmd->image=0;return 0;}
        if(cmd->state!=1) return VKERR;
        if(IS("vkEndCommandBuffer")){cmd->state=2;return 0;}
        if(IS("vkCmdPipelineBarrier")) return 0;
        if(IS("vkCmdClearColorImage") && item(m,b,IMAGE)){
            u64 rgba=A(3);
            cmd->image=b;cmd->color=(channel(m,rgba+12)<<24)|(channel(m,rgba)<<16)|
                                    (channel(m,rgba+4)<<8)|channel(m,rgba+8);return 0;
        }
    }
    if(IS("vkGetPhysicalDeviceMemoryProperties") && item(m,a,PHYSICAL)){
        memset(M(b,520),0,520);PUT(b,4,1);PUT(b+4,4,7);PUT(b+260,4,1);PUT(b+264,8,m->capacity);
        return 0;
    }
    if(!item(m,a,DEVICE)) return VKERR;
    if(IS("vkGetDeviceQueue")){PUT(A(3),8,create(m,QUEUE));return 0;}
    if(IS("vkCreateCommandPool") || IS("vkCreateFence") || IS("vkCreateSemaphore")){
        u32 kind=IS("vkCreateCommandPool")?POOL:IS("vkCreateFence")?FENCE:SEMAPHORE;
        u64 id=create(m,kind);if(!id) return VKERR;
        if(kind==FENCE) item(m,id,FENCE)->state=(u32)GET(b+16,4)&1;
        PUT(A(3),8,id);return 0;
    }
    if(IS("vkAllocateCommandBuffers") && item(m,GET(b+16,8),POOL)){
        for(u64 i=0;i<GET(b+28,4);i++){
            u64 h=create(m,COMMAND);if(!h) return VKERR;
            PUT(c+8*i,8,h);
        }
        return 0;
    }
    if(IS("vkAllocateMemory") || IS("vkCreateBuffer")){
        u32 kind=IS("vkAllocateMemory")?MEMORY:BUFFER;
        u64 h=create(m,kind);Item *t=item(m,h,kind);
        if(!t) return VKERR;
        t->bytes=GET(b+(kind==MEMORY?16:24),8);
        if(kind==MEMORY){t->addr=w_alloc(m,t->bytes);if(!t->addr) return VKERR;}
        PUT(A(3),8,h);return 0;
    }
    if(IS("vkGetBufferMemoryRequirements") || IS("vkBindBufferMemory") || IS("vkDestroyBuffer")){
        Item *buf=item(m,b,BUFFER);
        if(!buf) return VKERR;
        if(IS("vkDestroyBuffer")){buf->kind=0;return 0;}
        if(IS("vkGetBufferMemoryRequirements")){
            PUT(c,8,buf->bytes);PUT(c+8,8,16);PUT(c+16,4,1);return 0;
        }
        Item *mem=item(m,c,MEMORY);
        if(!mem || A(3)>mem->bytes || buf->bytes>mem->bytes-A(3)) return VKERR;
        buf->addr=mem->addr+A(3);return 0;
    }
    if(IS("vkMapMemory")){
        Item *mem=item(m,b,MEMORY);
        if(!mem || c>=mem->bytes || (A(3)!=BAD64 && A(3)>mem->bytes-c)) return VKERR;
        PUT(A(5),8,mem->addr+c);return 0;
    }
    if(IS("vkUnmapMemory") || IS("vkDeviceWaitIdle")) return 0;
    if(IS("vkFreeMemory") && item(m,b,MEMORY)){
        Item *mem=item(m,b,MEMORY);w_free(m,mem->addr);mem->kind=0;return 0;
    }
    return VKERR;
}
#endif
