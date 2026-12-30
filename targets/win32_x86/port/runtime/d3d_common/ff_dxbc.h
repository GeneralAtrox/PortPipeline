/* Optional host cache. Key the complete generated HLSL including the shared
 * prelude and specialization, entry point and shader profile. Cache failures
 * are misses. Only publish complete files, including a payload digest. */
#ifndef W32_FF_DXBC_H
#define W32_FF_DXBC_H
#include "region_guard.h"
#include <d3dcompiler.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static ID3DBlob *ff_cached_blob(const char *path)
{
    FILE *file=NULL;
    if (fopen_s(&file,path,"rb")) return NULL;
    ID3DBlob *blob=NULL;
    char expected[65],actual[65];
    if (!fseek(file,0,SEEK_END)) {
        long end=ftell(file);
        if (end>69 && end<=16777216 && !fseek(file,0,SEEK_SET) &&
            fread(expected,1,sizeof expected,file)==sizeof expected) {
            size_t size=(size_t)end-sizeof expected;
            if (SUCCEEDED(D3DCreateBlob(size,&blob))) {
                void *data=ID3D10Blob_GetBufferPointer(blob);
                if (fread(data,1,size,file)!=size || memcmp(data,"DXBC",4) ||
                    !port_sha256_hex(data,size,actual) || memcmp(expected,actual,sizeof actual)) FF_DROP(blob);
            }
        }
    }
    fclose(file);
    return blob;
}

static HRESULT ff_compile(const char *code,size_t size,const char *name,const char *entry,
                          const char *profile,ID3DBlob **blob,ID3DBlob **errors)
{
    char dir[MAX_PATH],key[65],path[MAX_PATH]={0};
    DWORD n=GetEnvironmentVariableA("W32_DXBC_CACHE",dir,sizeof dir);
    if (n && n<sizeof dir && port_sha256_hex(code,size,key)) {
        int len=snprintf(path,sizeof path,"%s\\%s-%s-%s.dxbc",dir,entry,profile,key);
        if (len<0 || (size_t)len>=sizeof path) path[0]=0;
        else if ((*blob=ff_cached_blob(path))!=NULL) return S_OK;
    }
    HRESULT hr=D3DCompile(code,size,name,NULL,NULL,entry,profile,0,0,blob,errors);
    if (SUCCEEDED(hr) && *path) {
        void *data=ID3D10Blob_GetBufferPointer(*blob);
        size_t bytes=ID3D10Blob_GetBufferSize(*blob);
        char tmp[MAX_PATH+32];
        snprintf(tmp,sizeof tmp,"%s.%lu.tmp",path,GetCurrentProcessId());
        CreateDirectoryA(dir,NULL);
        FILE *file=NULL;
        if (port_sha256_hex(data,bytes,key) && !fopen_s(&file,tmp,"wb")) {
            int ok=fwrite(key,1,sizeof key,file)==sizeof key && fwrite(data,1,bytes,file)==bytes;
            if (fclose(file) || !ok || !MoveFileExA(tmp,path,MOVEFILE_REPLACE_EXISTING)) DeleteFileA(tmp);
        }
    }
    return hr;
}
#endif
