#ifndef XBP_DSOUND_OPS_H
#define XBP_DSOUND_OPS_H
/* Class/method and suffix resolution is independent of object state. */
#include <stdlib.h>
#define XDS_NAMES(X) \
    X(AddRef) \
    X(CommitDeferredSettings) \
    X(CreateSoundBuffer) \
    X(CreateSoundStream) \
    X(DirectSoundCreate) \
    X(DirectSoundCreateBuffer) \
    X(DirectSoundCreateStream) \
    X(Discontinuity) \
    X(DoWork) \
    X(DownloadEffectsImage) \
    X(Flush) \
    X(FlushEx) \
    X(GetCurrentPosition) \
    X(GetInfo) \
    X(GetSpeakerConfig) \
    X(GetStatus) \
    X(IDirectSound_GetTime) \
    X(Lock) \
    X(Pause) \
    X(Play) \
    X(PlayEx) \
    X(Process) \
    X(Release) \
    X(SetBufferData) \
    X(SetConeAngles) \
    X(SetConeOrientation) \
    X(SetConeOutsideVolume) \
    X(SetCurrentPosition) \
    X(SetDistanceFactor) \
    X(SetDopplerFactor) \
    X(SetFormat) \
    X(SetFrequency) \
    X(SetHeadroom) \
    X(SetI3DL2Listener) \
    X(SetI3DL2Source) \
    X(SetLoopRegion) \
    X(SetMaxDistance) \
    X(SetMinDistance) \
    X(SetMixBinHeadroom) \
    X(SetMixBinVolumes) \
    X(SetMixBins) \
    X(SetMode) \
    X(SetOrientation) \
    X(SetPitch) \
    X(SetPosition) \
    X(SetRolloffCurve) \
    X(SetRolloffFactor) \
    X(SetVelocity) \
    X(SetVolume) \
    X(Stop) \
    X(StopEx) \
    X(WmaCreateDecoder) \
    X(WmaCreateDecoderEx) \
    X(XFileCreateMediaObjectAsync)
#define XDS_ENUM(op) DS_##op,
typedef enum { DS_NONE, XDS_NAMES(XDS_ENUM) } XdsOp;
#undef XDS_ENUM
static inline XdsOp xds_identify(const char *name)
{
#define XDS_TEXT(op) #op,
    static const char *const names[] = {NULL, XDS_NAMES(XDS_TEXT)};
#undef XDS_TEXT
    if (name)
        for (u32 i = 1; i < _countof(names); i++)
            if (!strcmp(name, names[i])) return (XdsOp)i;
    return DS_NONE;
}

#endif
