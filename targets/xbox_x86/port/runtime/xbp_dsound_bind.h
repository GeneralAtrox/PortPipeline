#include "xbp_dsound_ops.h"
typedef struct XdsBinding {
    const char *name;
    XdsOp api, stream, buffer, listener;
    int stub;
} XdsBinding;
static XdsBinding *s_methods;

static const char *method(const char *name, const char *cls)
{
    const char *p = strstr(name, cls);
    size_t n = strlen(cls);
    if (!p || (p[n] != '_' && p[n] != ':')) return NULL;
    for (p += n; *p == '_' || *p == ':'; p++) {}
    return p;
}

static int is(const char *name, const char *tail)
{
    size_t n = strlen(name), t = strlen(tail);
    return n >= t && !strcmp(name + n - t, tail);
}


void xds_bind(u32 i, const char *n)
{
    if (!s_methods && (s_methods = calloc(xbp_fn_count, sizeof *s_methods)) == NULL)
        xbp_stop("memory", "the sound dispatch", 0);
    XdsBinding *b = &s_methods[i];
    b->name = n;
    b->stub = !strncmp(n, "DSOUND@", 7);
    b->stream = xds_identify(method(n, "DirectSoundStream"));
    b->buffer = xds_identify(method(n, "DirectSoundBuffer"));
    b->listener = xds_identify(method(n, "DirectSound"));
    b->api = xds_identify(n);
    if (is(n, "CreateSoundBuffer")) b->api = DS_CreateSoundBuffer;
    if (is(n, "CreateSoundStream")) b->api = DS_CreateSoundStream;
    if (is(n, "DoWork")) b->api = DS_DoWork;
    if (is(n, "GetCurrentPosition")) b->api = DS_GetCurrentPosition;
    if (is(n, "GetInfo")) b->api = DS_GetInfo;
    if (is(n, "GetStatus")) b->api = DS_GetStatus;
}
