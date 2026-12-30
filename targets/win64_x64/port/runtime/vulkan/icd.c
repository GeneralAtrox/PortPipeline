#include "driver.h"
#ifdef W64_ICD
typedef struct Call {
    Machine *machine;
    u64 pos;
    int failed;
    u32 chains;
    struct {u64 addr,size;void *copy;} chain[32];
} Call;

int vk_valid(Machine *m,u64 id,const char *type)
{
    Driver *g=m->gpu;
    u64 i=id-VKTOKEN;
    return g && i<g->used && g->handles[i].raw && !strcmp(type,g->handles[i].type);
}

static u64 object(Call *ctx,u64 id,const char *type)
{
    Driver *g=ctx->machine->gpu;
    if(!id) return 0;
    if(!vk_valid(ctx->machine,id,type)){ctx->failed=1;return 0;}
    return g->handles[id-VKTOKEN].raw;
}

u64 token(Driver *g,u64 raw,const char *type)
{
    if(!raw) return 0;
    u32 index=g->used;
    for(u32 i=0;i<g->used;i++){
        Slot *s=g->handles+i;
        if(!s->raw) index=i;
        else if(s->raw==raw && !strcmp(type,s->type)) return VKTOKEN+i;
    }
    if(index>=VKN) abort();
    if(index==g->used) ++g->used;
    g->handles[index].raw=raw;g->handles[index].type=type;
    return VKTOKEN+index;
}

void drop(Driver *g,u64 id)
{
    if(id-VKTOKEN<g->used) memset(g->handles+(id-VKTOKEN),0,sizeof(Slot));
}

static void *temp(Call *ctx,u64 count,u64 stride)
{
    Driver *g=ctx->machine->gpu;
    if(!count) return NULL;
    if(count>(sizeof g->scratch-ctx->pos)/stride){ctx->failed=1;return NULL;}
    void *p=g->scratch+ctx->pos;
    ctx->pos+=(count*stride+7)&~7ull;
    return p;
}

static void *copy_in(Call *ctx,u64 addr,u64 count,u64 stride)
{
    Machine *m=ctx->machine;
    if(!addr || !count) return NULL;
    void *p=temp(ctx,count,stride);
    if(p) memcpy(p,R(addr,count*stride),count*stride);
    return p;
}

static void *output(Call *ctx,u64 addr,u64 count,u64 stride)
{
    Machine *m=ctx->machine;
    if(count>CAP64/stride){ctx->failed=1;return NULL;}
    return M(addr,count*stride);
}

static void *objects(Call *ctx,u64 addr,u64 count,const char *type)
{
    u64 *p=copy_in(ctx,addr,count,8);
    if(p) for(u64 i=0;i<count;i++) p[i]=object(ctx,p[i],type);
    return p;
}

static const char *string(Call *ctx,u64 a){return a?w_string(ctx->machine,a):NULL;}

static const char *const *strings(Call *ctx,u64 addr,u64 count)
{
    const char **p=copy_in(ctx,addr,count,8);
    if(p) for(u64 i=0;i<count;i++) p[i]=string(ctx,(u64)p[i]);
    return p;
}

static float fp_arg(Machine *m,u32 i)
{
    float x;
    memcpy(&x,&m->cpu.ymm[i],4);return x;
}

/* Only copy extension structures whose payload consists entirely of values.
   Unknown feature nodes stay disabled. Never forward the guest pNext. */
static void *features(Call *ctx,u64 addr,int record)
{
    Machine *m=ctx->machine;
    VkBaseOutStructure *first=NULL,**tail=&first;
    for(int i=0;addr && i<32;i++){
        u64 size=0;
        switch(GET(addr,4)){
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2:size=sizeof(VkPhysicalDeviceFeatures2);break;
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES:size=sizeof(VkPhysicalDeviceVulkan11Features);break;
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES:size=sizeof(VkPhysicalDeviceVulkan12Features);break;
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES:size=sizeof(VkPhysicalDeviceVulkan13Features);break;
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_PROPERTIES:size=sizeof(VkPhysicalDeviceSubgroupProperties);break;
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PUSH_DESCRIPTOR_PROPERTIES_KHR:
            size=sizeof(VkPhysicalDevicePushDescriptorPropertiesKHR);break;
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES:size=sizeof(VkPhysicalDeviceDriverProperties);break;
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FLOAT16_INT8_FEATURES:
            size=sizeof(VkPhysicalDeviceShaderFloat16Int8Features);break;
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_INDEXING_FEATURES:
            size=sizeof(VkPhysicalDeviceDescriptorIndexingFeatures);break;
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_SIZE_CONTROL_FEATURES:
            size=sizeof(VkPhysicalDeviceSubgroupSizeControlFeatures);break;
        default:break;
        }
        if(size){
            VkBaseOutStructure *node=copy_in(ctx,addr,1,size);
            if(!node) return NULL;
            node->pNext=NULL;*tail=node;tail=&node->pNext;
            if(record){
                u32 j=ctx->chains++;
                ctx->chain[j].addr=addr;ctx->chain[j].size=size;ctx->chain[j].copy=node;
            }
        }
        addr=GET(addr+8,8);
    }
    if(addr) ctx->failed=1;
    return first;
}

static VkImageLayout layout(VkImageLayout v)
{
    return v==VK_IMAGE_LAYOUT_PRESENT_SRC_KHR?VK_IMAGE_LAYOUT_GENERAL:v;
}

#include "vk_types.inc"

static u64 dispatch(Call *ctx,const char *name)
{
    Machine *m=ctx->machine;
    Driver *g=m->gpu;
    VkResult result=VK_SUCCESS;
#include "vk_calls.inc"
    return VKERR;
}

static u64 extensions(Machine *m,int device)
{
    /* Advertise only extensions for which the bridge has a call path. */
    const char *const names[]={"VK_KHR_surface","VK_KHR_win32_surface","VK_KHR_get_physical_device_properties2",
                               "VK_KHR_swapchain","VK_KHR_push_descriptor"};
    u64 count=A(device+1),dest=A(device+2);
    if(!count || A(device)) return VKERR;
    u32 cap=dest?(u32)GET(count,4):0,used=0;
    VkExtensionProperties props[512];
    u32 n=512;
    VkResult rc;
    if(device){
        if(!vk_valid(m,A(0),"VkPhysicalDevice")) return VKERR;
        Driver *g=m->gpu;
        VkPhysicalDevice phys=(VkPhysicalDevice)g->handles[A(0)-VKTOKEN].raw;
        rc=vkEnumerateDeviceExtensionProperties(phys,NULL,&n,props);
    }else rc=vkEnumerateInstanceExtensionProperties(NULL,&n,props);
    if(rc!=VK_SUCCESS) return (u32)rc;
    for(u32 i=0;i<n;i++) for(u32 j=device?3:0;j<(device?5u:3u);j++){
        if(strcmp(props[i].extensionName,names[j])) continue;
        if(dest && used==cap){PUT(count,4,used);return VK_INCOMPLETE;}
        if(dest) memcpy(M(dest+sizeof(*props)*used,sizeof *props),props+i,sizeof *props);
        ++used;
    }
    PUT(count,4,used);return 0;
}

static u64 mapping(Machine *m,int map)
{
    Driver *g=m->gpu;
    if(!vk_valid(m,A(0),"VkDevice") || !vk_valid(m,A(1),"VkDeviceMemory")) return VKERR;
    Slot *s=g->handles+(A(1)-VKTOKEN);
    if(map){
        u64 off=A(2),len=A(3)==BAD64?s->size-off:A(3);
        if(s->mapped || off>=s->size || !len || len>s->size-off || !A(5)) return VKERR;
        u64 shadow=w_alloc(m,len);
        if(!shadow) return (u32)VK_ERROR_OUT_OF_HOST_MEMORY;
        VkResult rc=vkMapMemory(g->device,(VkDeviceMemory)s->raw,off,len,0,&s->mapped);
        if(rc){w_free(m,shadow);return (u32)rc;}
        s->shadow=shadow;s->length=len;
        memcpy(M(shadow,len),s->mapped,len);
        PUT(A(5),8,shadow);
    }else if(s->mapped){
        memcpy(s->mapped,R(s->shadow,s->length),s->length);
        vkUnmapMemory(g->device,(VkDeviceMemory)s->raw);
        w_free(m,s->shadow);s->shadow=0;s->mapped=NULL;
    }
    return 0;
}

static void sync_views(Machine *m,int download)
{
    Driver *g=m->gpu;
    for(u32 i=0;i<g->used;i++){
        Slot *s=g->handles+i;
        if(!s->mapped) continue;
        if(download) memcpy(M(s->shadow,s->length),s->mapped,s->length);
        else{
            /* Multiple live mappings may share a page. Consume the dirty
               bits only after every shadow has been visited. */
            u64 offset=s->shadow-ARENA64,end=offset+s->length;
            for(u64 pos=offset;pos<end;){
                u64 next=(pos|4095ull)+1;
                if(next>end) next=end;
                if(g->dirty[pos>>12] || (pos>offset && g->dirty[(pos>>12)-1]))
                    memcpy((u8 *)s->mapped+(pos-offset),m->ram+pos,next-pos);
                pos=next;
            }
        }
    }
    if(!download) memset(g->dirty,0,sizeof g->dirty);
}

static int restore(Machine *m)
{
    Driver *g=m->gpu;
    if(g->device && vkDeviceWaitIdle(g->device)) return 0;
    for(u32 i=0;i<g->used;i++){
        Slot *s=g->handles+i;
        if(s->mapped && (s->shadow>=m->d.brk || s->length>m->d.brk-s->shadow)) return 0;
    }
    /* Snapshot restore copies RAM outside w_ptr. Republish every shadow. */
    memset(g->dirty,1,sizeof g->dirty);
    sync_views(m,0);return 1;
}

static void release(Machine *m)
{
    Driver *g=m->gpu;
    if(g->device){
        vkDeviceWaitIdle(g->device);
        if(m->d.vk) vk_images(m,(Chain *)M(m->d.vk,sizeof(Chain)),0);
        vkDestroyDevice(g->device,NULL);
    }
    for(u32 i=0;i<g->used;i++) if(vk_valid(m,VKTOKEN+i,"VkInstance"))
        vkDestroyInstance((VkInstance)g->handles[i].raw,NULL);
    free(g);
}

u64 vk_backend(Machine *m,const char *name)
{
    if(!m->gpu){
        m->gpu=calloc(1,sizeof(Driver));if(!m->gpu) return VKERR;
        m->dirty_pages=((Driver *)m->gpu)->dirty;
        m->release=release;m->restore_gpu=restore;
    }
    if(IS("vkEnumerateInstanceExtensionProperties")) return extensions(m,0);
    if(IS("vkEnumerateDeviceExtensionProperties")) return extensions(m,1);
    if(IS("vkMapMemory") || IS("vkUnmapMemory")) return mapping(m,IS("vkMapMemory"));
    if(IS("vkQueueSubmit") || IS("vkFlushMappedMemoryRanges")) sync_views(m,0);
    Call ctx={0};ctx.machine=m;
    u64 rc=dispatch(&ctx,name);
    if(!rc && !strncmp(name,"vkCmdDraw",9)) ++m->d.draws;
    if(!rc) for(u32 i=0;i<ctx.chains;i++){
        u64 n=ctx.chain[i].size-16;
        memcpy(M(ctx.chain[i].addr+16,n),(u8 *)ctx.chain[i].copy+16,n);
    }
    if(ctx.failed){m->cpu.trap=1;fprintf(stderr,"invalid Vulkan arguments for %s\n",name);}
    if(!rc && IS("vkInvalidateMappedMemoryRanges")) sync_views(m,1);
    return rc;
}
#endif
