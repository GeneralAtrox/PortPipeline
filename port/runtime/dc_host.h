/* Optional process-local host services. Install during dc_host_register,
 * before device/room startup. NULL members use the ordinary kit functions.
 * No guest addresses, guest registry entries or guest memory are involved. */
#pragma once
#include "base.h"
#include "audio_out.h"
struct PvrPass;
struct NpSession;
struct NpConfig;

typedef struct DcHost {
    int (*render)(const struct PvrPass *passes, u32 count);
    void (*background)(const f32 xyz[3][3], const u32 argb[3]);
    u32 (*pads)(HostPad pads[HOST_PADS]);
    const char *(*maple_arg)(const char *name);
    void (*setup)(struct NpSession *room, const void *blob, u32 length);
    void (*test_options)(struct NpConfig *config, u32 *plant);
    int (*poll)(void);
    void (*shutdown)(void);
    AudioOut *(*audio_open)(u32 rate);
    float (*audio_steer)(AudioOut *stream, u32 queued, u32 target);
} DcHost;

extern DcHost dc_host;
static inline int dc_host_poll(int (*fallback)(void))
{
    return (dc_host.poll ? dc_host.poll : fallback)();
}
void dc_host_install(const DcHost *services);
void dc_host_register(void); /* optional game definition */
