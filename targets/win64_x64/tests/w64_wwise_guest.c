/* Synthetic PE only. The host translates this image and never executes it. */
#define COBJMACROS
#define DIRECTINPUT_VERSION 0x0800
#define NTDDI_VERSION 0x0A000005
#include <windows.h>
#include <xaudio2.h>
#include <dinput.h>
#define VERIFY(x) do{if(!(x)) return __LINE__;}while(0)
#define OK(x) VERIFY((x)==0)
#define EXPORT __declspec(dllexport)
#define CONTEXT ((void *)0x133713376789abcdull)
__declspec(dllimport) HRESULT WINAPI DirectSoundEnumerateA(
    BOOL (CALLBACK *)(GUID *,const char *,const char *,void *),void *);

__declspec(dllimport) HRESULT WINAPI LegacyProbe(
    BOOL (CALLBACK *)(GUID *,const char *,const char *,void *),void *);
int _fltused;
static IXAudio2 *engine;
static IXAudio2MasteringVoice *master;
static IXAudio2SubmixVoice *bus;
static IXAudio2SourceVoice *src[3];
static IXAudio2VoiceCallback voice;
static IXAudio2EngineCallback listener;
static volatile UINT64 events;
static volatile DWORD devices,errors;
EXPORT BOOL CALLBACK primary(GUID *id,const char *label,const char *module,void *user)
{
    if(!id && *label=='P' && !*module && user==CONTEXT) devices++;
    return FALSE;
}
EXPORT void WINAPI begin(IXAudio2EngineCallback *self)
{
    if(self!=&listener) errors++;
    events=events*10+1;
}
EXPORT void WINAPI end(IXAudio2EngineCallback *self)
{
    if(self!=&listener) errors++;
    events=events*10+7;
}
EXPORT void WINAPI pass(IXAudio2VoiceCallback *self,UINT32 required)
{
    if(self!=&voice || (events==1?required!=0:required!=1596)) errors++;
    events=events*10+2;
}
EXPORT void WINAPI done(IXAudio2VoiceCallback *self)
{
    if(self!=&voice) errors++;
    events=events*10+6;
}
EXPORT void WINAPI start(IXAudio2VoiceCallback *self,void *context)
{
    if(self!=&voice || context!=CONTEXT) errors++;
    events=events*10+3;
}
EXPORT void WINAPI finish(IXAudio2VoiceCallback *self,void *context)
{
    if(self!=&voice || context!=CONTEXT) errors++;
    events=events*10+4;
}
EXPORT void WINAPI eos(IXAudio2VoiceCallback *self)
{
    if(self!=&voice) errors++;
    events=events*10+5;
}
static IXAudio2VoiceCallbackVtbl callbacks={pass,done,eos,start,finish,NULL,NULL};
static IXAudio2EngineCallbackVtbl listeners={begin,end,NULL};
static WAVEFORMATEX format[]={{3,1,24000,96000,4,32,0},{1,2,48000,192000,4,16,0},
                             {1,6,48000,576000,12,16,0}};
static float mono[401],matrix[]={1,0.5f};
static short stereo[3204],surround[]={0,0,0,200,0,0};
static XAUDIO2_BUFFER packets[3];
static XAUDIO2_PERFORMANCE_DATA perf;
static XAUDIO2_VOICE_STATE state;
static XAUDIO2_SEND_DESCRIPTOR bus_send;
static XAUDIO2_VOICE_SENDS sends={1,&bus_send};

static int audio(void)
{
    OK(DirectSoundEnumerateA(primary,CONTEXT));
    OK(LegacyProbe(primary,CONTEXT));
    VERIFY(devices==2);
    OK(XAudio2Create(&engine,0,1));
    voice.lpVtbl=&callbacks;listener.lpVtbl=&listeners;
    OK(IXAudio2_RegisterForCallbacks(engine,&listener));
    OK(IXAudio2_CreateMasteringVoice(engine,&master,2,48000,0,NULL,NULL,AudioCategory_GameEffects));
    OK(IXAudio2_CreateSubmixVoice(engine,&bus,2,48000,0,0,NULL,NULL));
    bus_send.pOutputVoice=(IXAudio2Voice *)bus;
    OK(IXAudio2SubmixVoice_SetVolume(bus,0.5f,0));
    for(int i=1;i<401;i++) mono[i]=0.25f;
    for(int i=0;i<3204;i++) stereo[i]=(short)(i%2?-1000:1000);
    packets[0].pAudioData=(BYTE *)mono;packets[0].AudioBytes=sizeof mono;packets[0].pContext=CONTEXT;
    packets[1].pAudioData=(BYTE *)stereo;packets[1].AudioBytes=sizeof stereo;
    packets[2].pAudioData=(BYTE *)surround;packets[2].AudioBytes=sizeof surround;
    for(int i=0;i<3;i++){
        OK(IXAudio2_CreateSourceVoice(engine,&src[i],format+i,0,2,i?NULL:&voice,i?NULL:&sends,NULL));
        OK(IXAudio2SourceVoice_SubmitSourceBuffer(src[i],packets+i,NULL));
        OK(IXAudio2SourceVoice_Start(src[i],0,0));
    }
    OK(IXAudio2SourceVoice_SetOutputMatrix(src[0],(IXAudio2Voice *)bus,1,2,matrix,0));
    OK(IXAudio2SourceVoice_SetFrequencyRatio(src[1],2,0));
    OK(IXAudio2SourceVoice_Discontinuity(src[0]));
    IXAudio2_GetPerformanceData(engine,&perf);
    VERIFY(perf.ActiveSourceVoiceCount==3 && perf.TotalSourceVoiceCount==3 && perf.ActiveSubmixVoiceCount==1);
    IXAudio2_StopEngine(engine);
    OK(IXAudio2_StartEngine(engine));
    return 0;
}
static IDirectInput8W *di;
static IDirectInputDevice8W *dev[3];
static DIDATAFORMAT fmt={sizeof fmt,sizeof(DIOBJECTDATAFORMAT),0,256,0,NULL};
static DIPROPDWORD prop={{sizeof prop,sizeof(DIPROPHEADER),0,DIPH_DEVICE},8};
static DIDEVICEOBJECTDATA rows[8];
static DIOBJECTDATAFORMAT layout[]={{&GUID_XAxis,4,DIDFT_RELAXIS,0},{&GUID_Button,0,DIDFT_BUTTON,0}};
static BYTE mouse[8];
static DWORD objects;
EXPORT BOOL CALLBACK key_object(const DIDEVICEOBJECTINSTANCEW *row,void *arg)
{
    if(row->dwSize!=sizeof *row || arg!=CONTEXT || row->dwOfs!=objects) errors++;
    objects++;return TRUE;
}
static int inputs(void)
{
    OK(DirectInput8Create(NULL,0x800,&IID_IDirectInput8W,(void **)&di,NULL));
    for(int i=0;i<3;i++){
        OK(IDirectInput8_CreateDevice(di,i==0?&GUID_SysKeyboard:i==1?&GUID_SysMouse:&GUID_Joystick,&dev[i],NULL));
        fmt.dwDataSize=i==0?256:i==1?8:272;
        fmt.dwNumObjs=i==1?2:0;fmt.rgodf=i==1?layout:NULL;
        OK(IDirectInputDevice8_SetDataFormat(dev[i],&fmt));
        OK(IDirectInputDevice8_SetCooperativeLevel(dev[i],(HWND)1,DISCL_NONEXCLUSIVE|DISCL_BACKGROUND));
        prop.dwData=8;
        OK(IDirectInputDevice8_SetProperty(dev[i],DIPROP_BUFFERSIZE,&prop.diph));
        if(i==1){
            prop.dwData=DIPROPAXISMODE_REL;
            OK(IDirectInputDevice8_SetProperty(dev[i],DIPROP_AXISMODE,&prop.diph));
        }
        OK(IDirectInputDevice8_Acquire(dev[i]));
    }
    OK(IDirectInputDevice8_EnumObjects(dev[0],key_object,CONTEXT,DIDFT_BUTTON));
    VERIFY(objects==256);
    return 0;
}
static HKEY key;
static DWORD value=42,capacity,type,disposition;
static SYSTEM_CPU_SET_INFORMATION cpus[2];
static GROUP_AFFINITY group={1,0,{0}},prior;
static BYTE topology[512];
static int setup(void)
{
    VERIFY(GetActiveProcessorGroupCount()==1 && GetActiveProcessorCount(ALL_PROCESSOR_GROUPS)==2);
    VERIFY(!GetLogicalProcessorInformationEx(RelationAll,NULL,&capacity) && GetLastError()==122);
    VERIFY(capacity<=sizeof topology && GetLogicalProcessorInformationEx(RelationAll,(void *)topology,&capacity));
    VERIFY(!GetSystemCpuSetInformation(NULL,0,&capacity,NULL,0) && capacity==sizeof cpus);
    VERIFY(GetSystemCpuSetInformation(cpus,sizeof cpus,&capacity,NULL,0));
    VERIFY(cpus[1].CpuSet.CoreIndex==1 && cpus[0].CpuSet.Id!=cpus[1].CpuSet.Id);
    VERIFY(SetThreadSelectedCpuSets(GetCurrentThread(),&cpus[1].CpuSet.Id,1));
    VERIFY(GetCurrentProcessorNumber()==1 && SetThreadGroupAffinity(GetCurrentThread(),&group,&prior));
    VERIFY(prior.Mask==3 && !GetCurrentProcessorNumber());
    VERIFY(SetThreadSelectedCpuSets(GetCurrentThread(),NULL,0));
    VERIFY(!GetCurrentProcessorNumber());
    OK(RegCreateKeyExA(HKEY_CURRENT_USER,"Software\\Demo",0,NULL,0,KEY_ALL_ACCESS,NULL,&key,&disposition));
    VERIFY(disposition==REG_CREATED_NEW_KEY);
    OK(RegSetValueExA(key,"setting",0,REG_DWORD,(BYTE *)&value,4));
    OK(RegSetValueExW(key,L"locale",0,REG_SZ,(BYTE *)L"en-US",12));
    return 0;
}
static char text[32];
static ULARGE_INTEGER available,total;
static int replay(void)
{
    VERIFY(events==12367124567ull && !errors);
    for(int i=0;i<3;i++){
        IXAudio2SourceVoice_GetState(src[i],&state,0);
        VERIFY(!state.BuffersQueued && !state.pCurrentBufferContext && state.SamplesPlayed==(i==0?401u:i==1?1602u:1u));
        OK(IXAudio2SourceVoice_Stop(src[i],0,0));
        OK(IXAudio2SourceVoice_FlushSourceBuffers(src[i]));
        IXAudio2SourceVoice_DestroyVoice(src[i]);
        capacity=8;
        OK(IDirectInputDevice8_GetDeviceData(dev[i],sizeof *rows,rows,&capacity,DIGDD_PEEK));
        VERIFY(capacity==(i==2?1u:2u));
        OK(IDirectInputDevice8_GetDeviceData(dev[i],sizeof *rows,rows,&capacity,0));
        VERIFY(rows[0].dwSequence==1 && !rows[0].uAppData);
        if(!i) VERIFY(rows[0].dwOfs==DIK_A && rows[0].dwData==128 && rows[1].dwOfs==DIK_A && !rows[1].dwData);
        if(i==1){
            VERIFY(rows[0].dwOfs==4 && rows[0].dwData==7 && !rows[1].dwOfs && rows[1].dwData==128);
            OK(IDirectInputDevice8_GetDeviceState(dev[i],sizeof mouse,mouse));
            VERIFY(mouse[0]==128 && mouse[4]==7);
        }
        if(i==2) VERIFY(rows[0].dwOfs==48 && rows[0].dwData==128);
        OK(IDirectInputDevice8_GetDeviceData(dev[i],sizeof *rows,rows,&capacity,0));
        VERIFY(!capacity);
        OK(IDirectInputDevice8_Unacquire(dev[i]));
        IDirectInputDevice8_Release(dev[i]);
    }
    IDirectInput8_Release(di);
    IXAudio2_UnregisterForCallbacks(engine,&listener);
    IXAudio2SubmixVoice_DestroyVoice(bus);
    IXAudio2MasteringVoice_DestroyVoice(master);
    IXAudio2_Release(engine);
    capacity=4;value=0;
    OK(RegQueryValueExW(key,L"Setting",NULL,&type,(BYTE *)&value,&capacity));
    VERIFY(value==42 && type==REG_DWORD);
    value=19;
    OK(RegSetValueExW(key,L"setting",0,REG_DWORD,(BYTE *)&value,4));
    capacity=1;
    VERIFY(RegQueryValueExA(key,"Locale",NULL,NULL,(BYTE *)text,&capacity)==ERROR_MORE_DATA && capacity==6);
    OK(RegQueryValueExA(key,"Locale",NULL,NULL,(BYTE *)text,&capacity));
    VERIFY(capacity==6 && text[3]=='U' && !text[5]);
    OK(RegCloseKey(key));
    OK(RegOpenKeyExW(HKEY_CURRENT_USER,L"SOFTWARE",0,KEY_READ,&key));
    capacity=sizeof text;
    OK(RegEnumKeyExA(key,0,text,&capacity,NULL,NULL,NULL,NULL));
    VERIFY(capacity==4 && text[0]=='D');
    OK(RegCloseKey(key));
    VERIFY(CopyFileA("old","slot",FALSE) && CopyFileW(L"new",L"stage",FALSE));
    VERIFY(ReplaceFileW(L"slot",L"stage",L"previous",0,NULL,NULL));
    VERIFY(!CopyFileA("old","..\\escape",FALSE));
    VERIFY(!CopyFileW(L"old",L"slot",TRUE) && GetLastError()==ERROR_FILE_EXISTS);
    VERIFY(!MoveFileExW(L"previous",L"slot",0));
    VERIFY(CopyFileA("new","second",FALSE) && ReplaceFileA("slot","second",NULL,0,NULL,NULL));
    VERIFY(CopyFileA("old","stage",FALSE) && MoveFileExA("stage","extra",MOVEFILE_REPLACE_EXISTING));
    VERIFY(MoveFileExW(L"extra",L"moved",MOVEFILE_REPLACE_EXISTING));
    VERIFY(GetDiskFreeSpaceExA("G:\\",&available,&total,NULL) && total.QuadPart==32ull<<30);
    VERIFY(GetVolumeInformationA("G:\\",text,sizeof text,NULL,NULL,NULL,NULL,0) && text[0]=='G');
    return 0;
}
int entry(void)
{
    int line=setup();
    if(!line) line=inputs();
    if(!line) line=audio();
    if(line) return line;
    Sleep(0);
    IXAudio2SourceVoice_GetState(src[0],&state,0);
    VERIFY(state.BuffersQueued==1 && state.pCurrentBufferContext==CONTEXT && state.SamplesPlayed==400);
    VERIFY(events==12367);
    Sleep(0);
    return replay();
}
