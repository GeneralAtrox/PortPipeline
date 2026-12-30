#include "driver.h"
#ifdef W64_ICD
static int allocate(Driver *g,VkMemoryRequirements req,u32 mask,VkDeviceMemory *mem)
{
    VkPhysicalDeviceMemoryProperties props;
    vkGetPhysicalDeviceMemoryProperties(g->physical,&props);
    for(u32 i=0;i<props.memoryTypeCount;i++){
        if(!(req.memoryTypeBits&(1u<<i)) || (props.memoryTypes[i].propertyFlags&mask)!=mask) continue;
        VkMemoryAllocateInfo info={VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,NULL,req.size,i};
        if(!vkAllocateMemory(g->device,&info,NULL,mem)) return 1;
    }
    return 0;
}

int vk_images(Machine *m,Chain *v,int create)
{
    Driver *g=m->gpu;
    VkDevice dev=g->device;
    if(!create){
        vkDeviceWaitIdle(dev);
        if(g->pixels) vkUnmapMemory(dev,g->read_mem);
        vkDestroyCommandPool(dev,g->pool,NULL);
        vkDestroyBuffer(dev,g->read,NULL);vkFreeMemory(dev,g->read_mem,NULL);
        for(u32 i=0;i<v->count;i++){
            vkDestroyImage(dev,g->images[i],NULL);vkFreeMemory(dev,g->backing[i],NULL);
            g->images[i]=NULL;g->backing[i]=NULL;drop(g,v->images[i]);
        }
        g->pool=NULL;g->read=NULL;g->read_mem=NULL;g->pixels=NULL;
        return 1;
    }
    VkImageCreateInfo im={0};
    im.sType=VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;im.imageType=VK_IMAGE_TYPE_2D;
    im.format=(VkFormat)v->format;im.extent.width=v->width;im.extent.height=v->height;
    im.extent.depth=1;im.mipLevels=1;im.arrayLayers=1;im.samples=VK_SAMPLE_COUNT_1_BIT;
    im.usage=VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    VkMemoryRequirements req;
    for(u32 i=0;i<v->count;i++){
        if(vkCreateImage(dev,&im,NULL,g->images+i)) return 0;
        vkGetImageMemoryRequirements(dev,g->images[i],&req);
        if(!allocate(g,req,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,g->backing+i) ||
            vkBindImageMemory(dev,g->images[i],g->backing[i],0)) return 0;
        v->images[i]=token(g,(u64)g->images[i],"VkImage");
    }
    VkBufferCreateInfo buf={0};
    buf.sType=VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;buf.size=4ull*v->width*v->height;
    buf.usage=VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    if(vkCreateBuffer(dev,&buf,NULL,&g->read)) return 0;
    vkGetBufferMemoryRequirements(dev,g->read,&req);
    /* The CPU reads every pixel. A write-combined BAR heap can be the
       first coherent type on discrete adapters and is very slow to read. */
    u32 visible=VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    if((!allocate(g,req,visible|VK_MEMORY_PROPERTY_HOST_CACHED_BIT,&g->read_mem) &&
        !allocate(g,req,visible,&g->read_mem)) ||
       vkBindBufferMemory(dev,g->read,g->read_mem,0) ||
       vkMapMemory(dev,g->read_mem,0,buf.size,0,&g->pixels)) return 0;
    VkCommandPoolCreateInfo pool={VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,NULL,
                                  VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,g->family};
    if(vkCreateCommandPool(dev,&pool,NULL,&g->pool)) return 0;
    VkCommandBufferAllocateInfo info={VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,NULL,
                                      g->pool,VK_COMMAND_BUFFER_LEVEL_PRIMARY,1};
    return !vkAllocateCommandBuffers(dev,&info,&g->cmd);
}

int vk_signal(Machine *m,u64 semaphore,u64 fence)
{
    Driver *g=m->gpu;
    VkSemaphore signal=NULL;
    VkFence f=NULL;
    VkSubmitInfo s={0};
    if(!g->queue) return 0;
    if(semaphore){
        if(!vk_valid(m,semaphore,"VkSemaphore")) return 0;
        signal=(VkSemaphore)g->handles[semaphore-VKTOKEN].raw;
        s.signalSemaphoreCount=1;s.pSignalSemaphores=&signal;
    }
    if(fence){
        if(!vk_valid(m,fence,"VkFence")) return 0;
        f=(VkFence)g->handles[fence-VKTOKEN].raw;
    }
    s.sType=VK_STRUCTURE_TYPE_SUBMIT_INFO;
    return !vkQueueSubmit(g->queue,1,&s,f);
}

int vk_pixels(Machine *m,Chain *v,u32 index,u64 p)
{
    Driver *g=m->gpu;
    VkCommandBuffer cmd=g->cmd;
    VkSemaphore waits[16];
    VkPipelineStageFlags stages[16];
    u32 n=(u32)GET(p+16,4);
    if(n>16 || !g->queue) return 0;
    for(u32 j=0;j<n;j++){
        u64 id=GET(GET(p+24,8)+8ull*j,8);
        if(!vk_valid(m,id,"VkSemaphore")) return 0;
        waits[j]=(VkSemaphore)g->handles[id-VKTOKEN].raw;
        stages[j]=VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    }
    VkCommandBufferBeginInfo begin={VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,NULL,
                                     VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,NULL};
    if(vkBeginCommandBuffer(cmd,&begin)) return 0;
    VkMemoryBarrier barrier={VK_STRUCTURE_TYPE_MEMORY_BARRIER,NULL,
                             VK_ACCESS_MEMORY_WRITE_BIT,VK_ACCESS_TRANSFER_READ_BIT};
    vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,
                         0,1,&barrier,0,NULL,0,NULL);
    VkBufferImageCopy copy={0};
    copy.imageSubresource.aspectMask=VK_IMAGE_ASPECT_COLOR_BIT;copy.imageSubresource.layerCount=1;
    copy.imageExtent.width=v->width;copy.imageExtent.height=v->height;copy.imageExtent.depth=1;
    vkCmdCopyImageToBuffer(cmd,g->images[index],VK_IMAGE_LAYOUT_GENERAL,g->read,1,&copy);
    barrier.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;barrier.dstAccessMask=VK_ACCESS_HOST_READ_BIT;
    vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,
                         0,1,&barrier,0,NULL,0,NULL);
    if(vkEndCommandBuffer(cmd)) return 0;
    VkSubmitInfo s={VK_STRUCTURE_TYPE_SUBMIT_INFO,NULL,n,waits,stages,1,&cmd,0,NULL};
    if(vkQueueSubmit(g->queue,1,&s,NULL) || vkQueueWaitIdle(g->queue)) return 0;
    u64 bytes=4ull*v->width*v->height;
    memcpy(M(m->d.framebuffer,bytes),g->pixels,bytes);
    return 1;
}
#endif
