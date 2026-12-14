/* Exercise the Xbox setters with a tiny guest stack and no audio device. */
#include <assert.h>
#include <stdlib.h>
#include <math.h>
#include <string.h>
#include "xbp_dsound.h"
#include "xbp_rewind_internal.h"
#define A(i) rd32(c->esp + 4u + 4u * (i))
static u32 block(u32 bytes) { (void)bytes; return 0; }
#include "xbp_dsound_spatial.h"

static u32 stack[32];
u32 rd32(u32 addr) { return stack[addr / 4u]; }
void wr32(u32 addr, u32 value) { stack[addr / 4u] = value; }
u8 *xbp_ram(u32 addr, u32 size) { return addr + size <= sizeof stack ? (u8 *)stack + addr : NULL; }
void rw_bytes(RwState *s, void *address, size_t bytes) { (void)s; (void)address; (void)bytes; }
void xds_commit(void) {}

static float level(XdsVoice *v)
{
    float left, right, send;
    xds_rate(v, &left, &right, &send);
    assert(left == right);
    return left;
}

int main(void)
{
    XbCpu cpu = {0};
    XdsVoice v = {0};
    u32 status = 0;
    voice_flags(&v, 0);
    assert(fabsf(v.headroom - 0.5011872f) < 1.e-6f);
    voice_flags(&v, 0x20010u);
    assert(v.headroom == 1 && v.spatial && v.mute_at_max);
    v.speaker[0] = v.speaker[1] = v.current.direct = 1;
    v.current.inside_angle = 360;
    v.current.minimum = 1;
    v.current.maximum = 10;
    assert(source_call(&v, "SetPosition", &cpu, &status));
    mix_bins(&v, 0);
    v.current.pos.z = 1;
    assert(level(&v) == .5f);
    v.current.pos.z = 4;
    assert(level(&v) == .125f);
    stack[4] = 0x40400000u; /* listener z = 3, deferred */
    stack[5] = 1;
    assert(listener_call("SetPosition", &cpu, &status) && level(&v) == .125f);
    assert(listener_call("CommitDeferredSettings", &cpu, &status) && level(&v) == .5f);
    for (u32 i = 0; i < 2; i++) {
        stack[2] = i;
        stack[3] = 2;
        assert(listener_call("SetMixBinHeadroom", &cpu, &status) && !status);
    }
    assert(level(&v) == .25f);
    stack[3] = 8;
    assert(listener_call("SetMixBinHeadroom", &cpu, &status) && status == 0x80070057u);
    assert(level(&v) == .25f);
    v.current.pos.z = 13;
    assert(level(&v) == 0);
    /* A custom curve replaces the inverse distance formula. */
    v.current.curve.count = 2;
    v.current.curve.points[0] = 0.75f;
    v.current.pos.z = 8.5f;
    assert(level(&v) == 0.1875f);
    return 0;
}
