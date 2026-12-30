/* Only synthetic shaders are submitted. The extracted PSOs are created,
   released and (one of each kind) rebuilt during sparse restore. */
#include "bridge.h"
#include <assert.h>
#include <d3dcompiler.h>
GfxState g_gfx;
int g_work_on;
u64 g_work_now[WC_N];
void gfx_lock(void){}
void gfx_unlock(void){}
typedef struct Case {
    D3D12_SHADER_BYTECODE code[6];
    UINT offset,bits,layout;
    HRESULT classic,stream;
} Case;
typedef struct Batch {
    UINT count,sm,wave,native16,rt,mesh;
    Case cases[1];
} Batch;
static u64 prepare(Machine *m)
{
    FILE *f=fopen("dxil.bin","rb");
    UINT n=0;
    if(f) assert(fread(&n,4,1,f)==1 && n==356);
    u64 size=offsetof(Batch,cases)+(n+2)*sizeof(Case);
    u64 a=w_alloc(m,size);
    Batch *batch=(Batch *)M(a,size);
    batch->count=n+2;
    const char *profiles[]={"vs_5_0","ps_5_0","cs_5_0"};
    const char *src[]={
        "float4 main(uint i:SV_VertexID):SV_Position{return float4(i==1?3:-1,i==2?3:-1,0,1);}",
        "float4 main():SV_Target{return float4(1,0,0,1);}",
        "[numthreads(1,1,1)] void main(){}"};
    for(UINT i=0;i<3;i++){
        ID3DBlob *b=NULL;
        assert(SUCCEEDED(D3DCompile(src[i],strlen(src[i]),NULL,NULL,NULL,"main",profiles[i],0,0,&b,NULL)));
        D3D12_SHADER_BYTECODE *code=&batch->cases[i==2].code[i==2?5:i];
        code->BytecodeLength=ID3D10Blob_GetBufferSize(b);
        code->pShaderBytecode=(void *)w_copy(m,ID3D10Blob_GetBufferPointer(b),code->BytecodeLength);
        DROP(b);
    }
    for(UINT i=2;i<n+2;i++){
        Case *p=&batch->cases[i];
        UINT lengths[6];
        assert(fread(&p->offset,4,3,f)==3 && fread(lengths,4,6,f)==6);
        for(UINT j=0;j<6;j++){
            UINT len=lengths[j];
            if(!len) continue;
            u64 addr=w_alloc(m,len);
            assert(addr && fread(M(addr,len),1,len,f)==len);
            p->code[j].BytecodeLength=len;p->code[j].pShaderBytecode=(void *)addr;
        }
    }
    if(f){assert(fgetc(f)==EOF);fclose(f);}
    return a;
}
static void results(Machine *m,u64 a)
{
    Batch *batch=OUT12(Batch,a);
    printf("SM %x wave %u native16 %u RT %u mesh %u\n",batch->sm,batch->wave,batch->native16,batch->rt,batch->mesh);
    UINT accepted[2]={0},count[2]={0};
    for(UINT i=2;i<batch->count;i++){
        Case *p=&batch->cases[i];
        UINT k=p->code[5].BytecodeLength!=0;
        count[k]++;
        if(FAILED(p->classic) || FAILED(p->stream))
            printf("%08x features %x classic %08x stream %08x\n",p->offset,p->bits,(UINT)p->classic,(UINT)p->stream);
        assert(p->classic==p->stream);
        if(SUCCEEDED(p->stream)) accepted[k]++;
    }
    printf("DXIL classic and stream graphics %u/%u compute %u/%u\n",accepted[0],count[0],accepted[1],count[1]);
    fflush(stdout);
    if(batch->sm>=0x66 && batch->wave && batch->native16)
        assert(accepted[0]==count[0] && accepted[1]==count[1]);
}
static void run(Machine *m,int pause)
{
    int checked=0;
    for(UINT i=0;i<2000000 && !m->cpu.trap && m->cpu.rip;i++){
        if(pause && m->cpu.rip==DX12PROC+8*10 && d12_find(m,m->cpu.rcx,QUEUE)) return;
        if(!pause && !checked && m->d.frames==1 && m->d.width==8){
            checked=1;
            for(UINT j=0;j<64;j++)
                assert(GET(m->d.framebuffer+4*j,4)==(j%8<4?0xffff0000u:0xff0000ffu));
        }
        w_step(m);
    }
    if(!checked || pause || m->cpu.trap || m->cpu.rip || m->cpu.rax){
        fprintf(stderr,"DXIL guest pc %llx line %llu trap %d\n",m->cpu.rip,m->cpu.rax,(int)m->cpu.trap);
        exit(2);
    }
}
int main(void)
{
    Machine machine,*m=&machine;
    u8 *image=malloc(program.length);
    FILE *f=fopen("image.bin","rb");
    assert(f && image && fread(image,1,program.length,f)==program.length);
    fclose(f);assert(w_load(m,&program,image,program.base));free(image);
    assert(SUCCEEDED(D3D11CreateDevice(NULL,D3D_DRIVER_TYPE_WARP,NULL,0,NULL,0,7,&g_gfx.dev,NULL,&g_gfx.ctx)));
    w_boot(m);
    u64 a=prepare(m);
    m->cpu.rcx=a;
    run(m,1);
    results(m,a);
    u32 len=w_size(m),end=0;
    u8 *snap=malloc(len),*reference=NULL;
    assert(m->capacity==CAP64 && m->d.brk-ARENA64>(3ull<<30) && snap && len && len<(128u<<20));
    w_snapshot(m,snap,0);assert(!m->cpu.trap);
    for(UINT pass=0;pass<2;pass++){
        run(m,0);
        assert(m->d.frames==1 && m->d.draws==2);
        u32 bytes=w_size(m);
        u8 *final=malloc(bytes);
        assert(bytes && final);w_snapshot(m,final,0);assert(!m->cpu.trap);
        if(!pass){
            reference=final;end=bytes;
            assert(w_restore(m,snap,len));
        }else{
            assert(bytes==end && !memcmp(reference,final,bytes));
            printf("sparse %u -> %u byte-exact\n",len,bytes);
            free(final);
        }
    }
    free(reference);free(snap);w_destroy(m);
    DROP(g_gfx.ctx);DROP(g_gfx.dev);
    return 0;
}
