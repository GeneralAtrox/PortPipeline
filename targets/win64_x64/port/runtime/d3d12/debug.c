/* W64_D3D12_DEBUG=1 writes the host debug layer's errors to stderr with the
   guest address that made the call. The guest never sees the layer. */
#include "bridge.h"
#include <d3d12sdklayers.h>

static int wanted(void)
{
    char text[4]={0};
    return GetEnvironmentVariableA("W64_D3D12_DEBUG",text,sizeof text) && text[0]=='1';
}
void d12_debug_layer(void)
{
    ID3D12Debug *debug=NULL;
    if(!wanted() || FAILED(D3D12GetDebugInterface(&IID_ID3D12Debug,(void **)&debug))) return;
    ID3D12Debug_EnableDebugLayer(debug);
    DROP(debug);
}
static void __stdcall message(D3D12_MESSAGE_CATEGORY category,D3D12_MESSAGE_SEVERITY severity,
                              D3D12_MESSAGE_ID id,const char *text,void *context)
{
    static volatile LONG count;
    (void)category;
    if(severity>D3D12_MESSAGE_SEVERITY_ERROR || InterlockedIncrement(&count)>400) return;
    fprintf(stderr,"d3d12 %s %d at guest %llx: %s\n",severity?"error":"corruption",(int)id,
            (unsigned long long)((Machine *)context)->cpu.rip,text);
}
void d12_debug_log(Machine *m)
{
    ID3D12InfoQueue1 *queue=NULL;
    DWORD cookie=0;
    if(!wanted() || FAILED(ID3D12Device_QueryInterface(DEV,&IID_ID3D12InfoQueue1,(void **)&queue))) return;
    ID3D12InfoQueue1_RegisterMessageCallback(queue,message,D3D12_MESSAGE_CALLBACK_FLAG_NONE,m,&cookie);
    DROP(queue);
}
