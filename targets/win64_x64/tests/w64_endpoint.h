/* Shared translated WASAPI startup. */
#include <audioclient.h>
#include <mmdeviceapi.h>
static IAudioClient *client;
static IAudioRenderClient *sink;
static const GUID enumerator_id={0xbcde0395,0xe52f,0x467c,{0x8e,0x3d,0xc4,0x57,0x92,0x91,0x69,0x2e}};
static const GUID enum_iid={0xa95664d2,0x9614,0x4f35,{0xa7,0x46,0xde,0x8d,0xb6,0x36,0x17,0xe6}};
static const GUID client_iid={0x1cb9ad4c,0xdbfa,0x4c32,{0xb1,0x78,0xc2,0xf5,0x68,0xa7,0x03,0xb2}};
static const GUID render_iid={0xf294acfc,0x3146,0x4483,{0xa7,0xbf,0xad,0xdc,0xa7,0xc2,0x60,0xe2}};
static int sound(void)
{
    IMMDeviceEnumerator *enumerator;
    IMMDevice *endpoint;
    CHECK(CoCreateInstance(&enumerator_id,NULL,CLSCTX_ALL,&enum_iid,(void **)&enumerator));
    CHECK(IMMDeviceEnumerator_GetDefaultAudioEndpoint(enumerator,eRender,eConsole,&endpoint));
    CHECK(IMMDevice_Activate(endpoint,&client_iid,CLSCTX_ALL,NULL,(void **)&client));
    WAVEFORMATEX *mix;
    CHECK(IAudioClient_GetMixFormat(client,&mix));
    /* Windows mixes in float. A client with 16-bit sound asks for the conversion. */
    VERIFY(mix->wFormatTag==WAVE_FORMAT_EXTENSIBLE && mix->cbSize==22);
    VERIFY(mix->nChannels==2 && mix->wBitsPerSample==32 && mix->nSamplesPerSec==48000);
    static const WAVEFORMATEX fmt={WAVE_FORMAT_PCM,2,48000,192000,4,16,0};
    CHECK(IAudioClient_Initialize(client,AUDCLNT_SHAREMODE_SHARED,0x80000000,200000,0,&fmt,NULL));
    CoTaskMemFree(mix);
    CHECK(IAudioClient_GetService(client,&render_iid,(void **)&sink));
    CHECK(IAudioClient_Start(client));
    return 0;
}
