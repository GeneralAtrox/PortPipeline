#include "n64_gbi.h"
#include "present.h"
#include "frame_capture.h"

int screenshot(const char *path) {
    ID3D11Texture2D *stage=NULL;
    ID3D11DeviceContext *ctx=g_gfx.ctx;
    D3D11_TEXTURE2D_DESC d;
    ID3D11Texture2D_GetDesc(g_gfx.frame,&d);
    d.Usage=D3D11_USAGE_STAGING;
    d.BindFlags=d.MiscFlags=0;
    d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    if (FAILED(ID3D11Device_CreateTexture2D(g_gfx.dev,&d,NULL,&stage))) return 0;
    ID3D11Resource *res=(ID3D11Resource *)stage;
    ID3D11DeviceContext_CopyResource(ctx,res,(ID3D11Resource *)g_gfx.frame);
    D3D11_MAPPED_SUBRESOURCE map;
    int ok=0;
    if (SUCCEEDED(ID3D11DeviceContext_Map(ctx,res,0,D3D11_MAP_READ,0,&map))) {
        ok=fcap_write_png(path,d.Width,d.Height,map.pData,map.RowPitch);
        ID3D11DeviceContext_Unmap(ctx,res,0);
    }
    ID3D11Texture2D_Release(stage);
    return ok;
}

void capture_task(const char *path,u32 data,u32 size) {
    FILE *f=fopen(path,"wb");
    u32 hdr[]={0x31494247,data,size,m.ram_size,(u32)f3dex};
    if (f) {
        fwrite(hdr,1,sizeof(hdr),f);
        fwrite(ram,1,m.ram_size,f);
        fwrite(m.vi_reg,sizeof(u32),1,f);
        fclose(f);
    }
}
int replay_task(const char *path) {
    FILE *f=fopen(path,"rb");
    u32 hdr[5];
    if (!f) return 0;
    int ok=fread(hdr,1,sizeof(hdr),f)==sizeof(hdr) && hdr[0]==0x31494247 &&
        hdr[3]<=MAX_RAM && fread(ram,1,hdr[3],f)==hdr[3];
    /* Original GBI1 captures ended after RDRAM and used raw RDP output. */
    if (ok && fread(m.vi_reg,sizeof(u32),1,f)!=1) m.vi_reg[0]=0;
    fclose(f);
    if (!ok) return 0;
    m.ram_size=hdr[3];
    if (hdr[4]>2) return 0;
    f3dex=(int)hdr[4];
    gbi(hdr[1],hdr[2]);
    gbi_end_vi();
    return frame.count!=0;
}
