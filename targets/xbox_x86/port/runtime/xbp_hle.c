/* The XDK libraries that drive the console's hardware, cut at their API: every function libmatch.py names in D3D8
 * and DSOUND, and XAPI's controller functions, is answered here instead of its translated body (which would program
 * the NV2A, the APU and the USB host controller). D3D8 is drawn by xbp_d3d*.c (by name); what it does not
 * know, and the other families, keep D3D8 is drawn by xbp_d3d*.c (by name); what it does not
 * know, and the other families, keep M0's answers: success and nothing played; the device and
 * DirectSound objects are zeroed blocks; D3DDevice_Swap ends a frame; port 1 holds a controller, read from the base's
 * pads (keyboard, gamepads, --input scripts) once a frame. Each library call lets DirectSound's mixer catch up. Each cut
 * function's calls are counted for the run's report. XBP_RUN=d3d,dsound,xinput runs a family's translated bodies
 * instead (the switch every cut keeps).
 *
 * Nearest existing: targets/gamecube_ppc/port/runtime/gc_snd.c (MusyX cut at its entries); the Xbox's cuts are by
 * library name, per function, and later stages replace these answers with Direct3D 11, XAudio2 and the base's pads. */
#include <windows.h>
#include <stdlib.h>
#include <string.h>
#include "xbp.h"
#include "xbp_rewind_internal.h"
#include "xbp_d3d.h"
#include "xbp_dsound.h"
#include "xbp_hook.h"
#include "xbp_net.h"
#include "xbp_local.h"
#include "base.h"

static u32 *s_count, s_run_mask = 0xFFFFFFFFu, s_frames, s_changes_told;

static u32 family(u32 role)
{
    if (role == XBP_ROLE_D3D || role == XBP_ROLE_D3D_CREATE || role == XBP_ROLE_PRESENT) return 1u;
    if (role == XBP_ROLE_DSOUND || role == XBP_ROLE_DSOUND_CREATE) return 2u;
    return 4u;
}

int xbp_role_cut(u32 role)
{
    if (s_run_mask == 0xFFFFFFFFu) {
        const char *r = getenv("XBP_RUN");
        s_run_mask = 0;
        if (r && strstr(r, "d3d")) s_run_mask |= 1u;
        if (r && strstr(r, "dsound")) s_run_mask |= 2u;
        if (r && strstr(r, "xinput")) s_run_mask |= 4u;
    }
    return !(s_run_mask & family(role));
}

static u32 s_dsound;

static u32 object(void)
{
    u32 p = xbp_alloc(0x10000u, 0x1000u, 0, XBP_KRES, 1);
    if (p == 0xFFFFFFFFu) xbp_stop("memory", "no room for a cut library's object", 0x10000u);
    return XBP_KSEG | p;
}

#define A(i) rd32(c->esp + 4u + 4u * (i))

static s16 thumb(int v) { return (s16)(v * 256 > 32767 ? 32767 : v * 256 < -32768 ? -32768 : v * 256); }

#define PAD_HANDLE 0x00C0FFEEu
static HostPad pads[HOST_PADS];
XbpAimFn xbp_aim_hook;

/* Poll once even if the game queries connections before reading a controller.
 * Retail checks keep their first sample at XInputGetState. */
static u32 sample_at = 0xFFFFFFFFu, sample_mask;
static u32 sample_pads(void)
{
    if (sample_at != g_xd.frames) {
        sample_at = g_xd.frames;
        if (xbp_net_active()) sample_mask = xbp_net_pads(pads);
        else if (!xbp_state_loading) sample_mask = host_pads_read(pads);
        xbp_state_event(&sample_mask, sizeof sample_mask);
    }
    return (sample_mask & 15u) | 1u;
}

u32 xbp_pad_mask(void) { return xbp_pads_owner || xbp_net_active() ? sample_pads() : 1u; }

static int pad_connected(u32 port)
{
    return port < HOST_GAME_PADS && (xbp_pad_mask() & (1u << port));
}

/* XInputGetState(h, XINPUT_STATE {dwPacketNumber; wButtons, bAnalogButtons[8], sThumbLX, LY, RX, RY}): by the
 * console's actions (console_xbox.c: A B X Y Black White Start Back L R Up Down Left Right LS RS), sampled once a frame;
 * the packet number moves when the state does */
static u32 at[4] = {~0u, ~0u, ~0u, ~0u}, packet[4];
static u8 cur[4][18];
static u32 pad_state(XbCpu *cpu, u32 handle, u32 st)
{
    static const u8 k_digital[8] = {10, 11, 12, 13, 6, 7, 14, 15}; /* D-pad, Start, Back, the stick clicks */
    u32 port = xbp_pads_owner || xbp_net_active() ? handle - PAD_HANDLE : 0;
    if (!pad_connected(port)) return 1167u;
    if (g_xd.frames != at[port]) {
        HostPad b;
        s8 rx = 0, ry = 0;
        u8 now[18];
        u32 held, w = 0;
        s16 t[4];
        at[port] = g_xd.frames;
        (void)sample_pads();
        if (!port && xbp_local.input && !xbp_net_active()) xbp_local.input(cpu, &pads[port], NULL);
        if (!port && xbp_local.screen_input && !xbp_net_active()) xbp_local.screen_input(cpu, &pads[port], NULL);
        if (port && xbp_local.modal && !xbp_net_active()) pads[port] = (HostPad){0}; /* the screen is port 1's */
        if (!xbp_state_loading) {
            if (xbp_net_active()) xbp_net_right(port, &rx, &ry);
            else host_pad_right_stick(port, &rx, &ry);
            b = pads[port], b.x = b.y = 0; /* the stick reaches the game as the stick, not also as the D-pad */
            held = host_actions(&b);
            for (u32 k = 0; k < 8u; k++) w |= (held >> k_digital[k] & 1u) << k;
            now[0] = (u8)w, now[1] = 0;
            for (u32 k = 0; k < 6u; k++) now[2u + k] = (held >> k & 1u) ? 255u : 0;
            now[8] = (held >> 8 & 1u) ? (b.l ? b.l : 255u) : 0;
            now[9] = (held >> 9 & 1u) ? (b.r ? b.r : 255u) : 0;
            if (!port && xbp_aim_hook && !xbp_net_active()) xbp_aim_hook(&rx, &ry, now + 8, now + 9);
            t[0] = thumb(pads[port].x), t[1] = thumb(-pads[port].y), t[2] = thumb(rx), t[3] = thumb(-ry);
            memcpy(now + 10, t, sizeof t);
        }
        xbp_state_event(now, sizeof now);
        if (memcmp(now, cur[port], sizeof now)) packet[port]++, memcpy(cur[port], now, sizeof now);
    }
    wr32(st, packet[port]);
    for (u32 k = 0; k < 18u; k++) wr8(st + 4u + k, cur[port][k]);
    return 0;
}

/* Resolve the SDK's unnamed rel32 wrappers by their actual named destination.
 * Only forward known signatures, never an arbitrary branch in guest RAM. */
static int sdk_target(u32 instruction, u32 role, u32 purge, const char *name)
{
    const XbpFn *to = xbp_find_fn(instruction + 5u + rd32(instruction + 1u));
    return to && to->role == role && to->purge == purge && to->name && !strcmp(to->name, name);
}

/* Some SDKs publish only the inner C++ method. Retain the interface
 * argument layout when forwarding to the mixer (it accepts both forms). */
static const XbpFn *sound_call(u32 pc)
{
    if (!xbp_ram(pc, 5) || (rd8(pc) != 0xe8 && rd8(pc) != 0xe9)) return NULL;
    const XbpFn *f = xbp_find_fn(pc + 5 + rd32(pc + 1));
    return f && f->role == XBP_ROLE_DSOUND && f->name ? f : NULL;
}

static const char *sound_wrapper(const XbpFn *f)
{
    u32 a = f->addr;
    if (!f->name || strncmp(f->name, "DSOUND@", 7) || !xbp_ram(a, 41)) return NULL;
    const XbpFn *to;
    if (f->purge == 8 && rd8(a) == 0xe9 && (to = sound_call(a)) && to->purge == 8 &&
        (!strcmp(to->name, "DirectSound::CDirectSoundStream::SetMixBins") ||
         !strcmp(to->name, "DirectSound::CDirectSoundStream::SetMixBinVolumes"))) return to->name;
    /* Stream interface -> locked method -> embedded voice (this + 4). */
    if (f->purge == 8 && rd8(a) == 0xe9 && (to = sound_call(a)) && to->purge == 8 &&
        xbp_ram(to->addr, 58) && rd32(to->addr + 49) == 0x5004c083 &&
        (to = sound_call(to->addr + 53)) && to->purge == 8 &&
        (to = sound_call(to->addr + 14)) && !strcmp(to->name, "DirectSound::CDirectSoundVoiceSettings::SetFormat"))
        return "DirectSound::CDirectSoundStream::SetFormat";
    /* Four pushes of [esp+16], FlushEx, ret 16. */
    if (f->purge == 16 && rd32(a) == 0x102474ff && rd32(a+4) == rd32(a) &&
        rd32(a+8) == rd32(a) && rd32(a+12) == rd32(a) && rd8(a+16) == 0xe8 &&
        rd8(a+21) == 0xc2 && rd16(a+22) == 16 &&
        sdk_target(a+16, f->role, 16, "DirectSound::CDirectSoundStream::FlushEx"))
        return "DirectSound::CDirectSoundStream::FlushEx";
    /* The global pump acquires the SDK lock and calls the singleton. */
    if (!f->purge && rd16(a) == 0xe856 && rd32(a+6) == 0xa1f0b60f &&
        rd32(a+14) == 0x0674c085 && rd16(a+18) == 0xe850 && rd8(a+40) == 0xc3 &&
        sdk_target(a+19, f->role, 4, "DirectSound::CDirectSound::DoWork")) return "DirectSoundDoWork";
    /* Interface (-0x1c) -> locked buffer -> voice -> voice settings.
     * Several adjacent methods share the same outer signatures. */
    if (f->purge == 8 && rd32(a) == 0x0424448b && rd32(a+4) == 0x082474ff &&
        rd8(a+12) == 0xe4 && rd8(a+25) == 0xc2 && rd16(a+26) == 8 &&
        (to = sound_call(a+20)) && to->purge == 8 &&
        (to = sound_call(to->addr+49)) && to->purge == 8 &&
        (to = sound_call(to->addr+14)) && !strcmp(to->name, "DirectSound::CDirectSoundVoiceSettings::SetFormat"))
        return "IDirectSoundBuffer_SetFormat";
    return NULL;
}

static int sound_helper(const XbpFn *f, XbCpu *c)
{
    if (!f->fn || !f->name) return 0;
    /* The XDK WMA XMO is a software codec. Run its factory with its
     * original file callbacks, vtable, seek state and packet completion.
     * Only the decoded PCM stream crosses the DirectSound boundary. */
    if (!strcmp(f->name, "WmaCreateDecoder") || !strcmp(f->name, "WmaCreateDecoderEx")) {
        f->fn(c);
        return 1;
    }
    const char *pcm = "DirectSound::WaveFormat::CreatePcmFormat";
    const char *adpcm = "DirectSound::WaveFormat::CreateXboxAdpcmFormat";
    if (!strcmp(f->name, pcm) || !strcmp(f->name, adpcm)) {
        f->fn(c); /* Writes the caller's WAVEFORMATEX and pops the arguments. */
        return 1;
    }
    if (strncmp(f->name, "DSOUND@", 7) || !xbp_ram(f->addr, 5)) return 0;
    /* Retail no-op routine (xor eax,eax / ret imm16), or format tail call. */
    if ((rd16(f->addr) == 0xc033 && rd8(f->addr + 2) == 0xc2 && rd16(f->addr + 3) == f->purge) ||
        (f->purge == 16 && rd8(f->addr) == 0xe9 && sdk_target(f->addr, f->role, 16, pcm)) ||
        (f->purge == 12 && rd8(f->addr) == 0xe9 && sdk_target(f->addr, f->role, 12, adpcm))) {
        f->fn(c);
        return 1;
    }
    return 0;
}

/* Older XDK tables leave some wrappers unnamed. Match the code, not
 * an address. The four-word global copy touches no device registers. */
static int unnamed_d3d(const XbpFn *f, XbCpu *c, u32 *result)
{
    static const u8 surface[] = {0x8b,0x44,0x24,0x14,0x8b,0x4c,0x24,0x0c,0x8b,0x54,0x24,0x08,
                                 0x50,0x8b,0x44,0x24,0x08,0x51,0x52,0x50,0xe8};
    const u8 *p = xbp_ram(f->addr, 45);
    if (!p) return 0;
    if (!f->purge && !p[1] && p[0] == 0x6a && p[2] == 0xe8 && p[7] == 0xc3 &&
        sdk_target(f->addr + 2, f->role, 4, "D3D::SetFence"))
        return xbp_d3d_call("D3DDevice_InsertFence", c, result);
    if (f->purge == 4 && p[0] == 0xe9 && sdk_target(f->addr, f->role, 4, "D3D::BlockOnResource"))
        return xbp_d3d_call("D3D::BlockOnResource", c, result);
    if (f->purge == 20 && !memcmp(p, surface, sizeof surface) &&
        p[25] == 0xc2 && p[26] == 20 && !p[27])
        return xbp_d3d_call("D3DDevice_CreateDepthStencilSurface", c, result);
    if (f->fn && !f->purge && p[0] == 0xa1 && p[5] == 0x8b && p[6] == 0x0d &&
        p[11] == 0x8b && p[12] == 0x15 && p[17] == 0xa3 && p[22] == 0xa1 &&
        p[27] == 0x89 && p[28] == 0x0d && p[33] == 0x89 && p[34] == 0x15 &&
        p[39] == 0xa3 && p[44] == 0xc3) {
        f->fn(c);
        return 2;
    }
    return 0;
}

static int d3d_role(const XbpFn *f, XbCpu *c, u32 *result)
{
    u32 esp = c->esp, stack = esp + 4u;
    u32 regs[] = {0, c->eax, c->ecx, c->edx, c->ebx, esp, c->ebp, c->esi, c->edi};
    int handled;
    if (!strncmp(f->name, "D3D8@", 5) && (handled = unnamed_d3d(f, c, result))) return handled;
    if (f->fn && (!strcmp(f->name, "D3D_FreeContiguousMemory") || !strcmp(f->name, "D3D::CleanPrivateData") ||
                  (!strcmp(f->name, "D3DDevice_DeletePixelShader") && A(0) && A(0) < XBP_KSEG))) {
        f->fn(c);
        return 2;
    }
    if (f->fn && (!strcmp(f->name, "D3D_DestroyResource") || !strcmp(f->name, "D3D::DestroyResource") ||
                  !strcmp(f->name, "D3DResource_Release"))) {
        u32 reg = f->arg_regs & 15u;
        u32 res = reg ? regs[reg] : A(0);
        /* The SDK's destructor returns its header to the guest heap. Kit
         * objects live in a separate kernel-view slab and use the HLE path. */
        if (res < XBP_KSEG && xbp_ram(res, 12u)) {
            xbp_push_flush();
            f->fn(c);
            return 2;
        }
    }
    if (!f->arg_regs) return xbp_d3d_role(f, c, result);
    /* The host D3D calls and capture use the standard ABI. Form that argument list
     * below the live guest stack, with space for every word the capture reads. */
    c->esp -= 36u;
    wr32(c->esp, rd32(esp));
    for (u32 i = 0; i < 8u; i++) {
        u32 reg = (f->arg_regs >> (4u * i)) & 15u;
        u32 value = 0;
        if (reg) value = regs[reg];
        else if (stack - esp <= f->purge) value = rd32(stack), stack += 4u;
        wr32(c->esp + 4u + 4u * i, value);
    }
    handled = xbp_d3d_role(f, c, result);
    c->esp = esp;
    return handled;
}

/* XInputGetCapabilities returns the packed XID subtype and supported controls. */
static u32 pad_caps(XbCpu *c)
{
    u8 *cap = xbp_ram(A(1), 25u);
    if (!pad_connected(A(0) - PAD_HANDLE)) return 1167u; /* ERROR_DEVICE_NOT_CONNECTED */
    if (!cap) return 87u; /* ERROR_INVALID_PARAMETER */
    cap[0] = 1u; /* XINPUT_DEVSUBTYPE_GC_GAMEPAD */
    cap[1] = 0xFFu;
    cap[2] = 0;
    memset(cap + 3, 0xFF, 22u);
    return 0;
}

void xbp_role(const XbpFn *f, XbCpu *c)
{
    u32 i = (u32)(f - xbp_fn_table), r = 0;
    int d3d = 0;
    if (!s_count && !(s_count = (u32 *)calloc(xbp_fn_count, sizeof *s_count))) xbp_stop("memory", "the role counts", 0);
    if (!s_count[i]++) port_log("library: first %s\n", f->name ? f->name : "?");
    xds_pump();
    if (family(f->role) == 1u) d3d = d3d_role(f, c, &r);
    if (d3d == 2) return; /* the translated function already adjusted the guest stack */
    if (d3d) { /* xbp_d3d*.c: Direct3D 8 on Direct3D 11 */
        c->eax = r;
        c->esp += 4u + f->purge;
        return;
    }
    XbpFn alias;
    if (f->role == XBP_ROLE_DSOUND) {
        if (sound_helper(f, c)) return;
        const char *name = sound_wrapper(f);
        if (name) {
            alias = *f;
            alias.name = name;
            f = &alias;
        }
    }
    if (family(f->role) == 2u && xbp_dsound_role(f, c, &r)) { /* xbp_dsound.c: objects, buffers, streams */
        c->eax = r;
        c->esp += 4u + f->purge;
        return;
    }
    switch (f->role) {
    case XBP_ROLE_D3D_CREATE: wr32(A(5), object()); break;          /* Direct3D_CreateDevice(..., ppDevice) */
    case XBP_ROLE_PRESENT: xbp_tick_end(); s_frames++; break;
    case XBP_ROLE_DSOUND_CREATE: /* DirectSoundCreate(guid, ppDS, outer): one object, as the library keeps one */
        if (!s_dsound) s_dsound = object();
        wr32(A(1), s_dsound);
        break;
    case XBP_ROLE_XIN_DEVICES: r = A(0) ? xbp_pad_mask() : 0; break;
    case XBP_ROLE_XIN_CHANGES: { /* XGetDeviceChanges(type, *inserted, *removed) */
        u32 mask = xbp_pad_mask();
        wr32(A(1), mask & ~s_changes_told), wr32(A(2), s_changes_told & ~mask);
        r = mask != s_changes_told, s_changes_told = mask;
        break;
    }
    case XBP_ROLE_XIN_OPEN: r = pad_connected(A(1)) ? PAD_HANDLE + A(1) : 0; break;
    case XBP_ROLE_XIN_STATE: r = pad_state(c, A(0), A(1)); break;
    case XBP_ROLE_XIN_CAPS: r = pad_caps(c); break;
    case XBP_ROLE_XIN_OTHER:
        if (strcmp(f->name, "XInputSetState") == 0) {
            /* Complete feedback synchronously. No rumble device in headless mode. */
            r = pad_connected(A(0) - PAD_HANDLE) ? 0u : 1167u;
            wr32(A(1), r);
        }
        break;
    default: break;
    }
    c->eax = r;
    c->esp += 4u + f->purge;
}

void xbp_hle_report(void)
{
    char line[1400];
    int n = sprintf_s(line, sizeof line, "library calls (cut):");
    u32 kinds = 0, total = 0;
    for (u32 i = 0; s_count && i < xbp_fn_count; i++)
        if (s_count[i]) {
            kinds++, total += s_count[i];
            if (n < 1250) n += sprintf_s(line + n, sizeof line - n, " %s x%u", xbp_fn_table[i].name, s_count[i]);
        }
    port_log("%s (%u functions, %u calls, %u frames swapped)\n", line, kinds, total, s_frames);
}

void rw_hle(RwState *s)
{
    RW(s_run_mask); RW(s_frames); RW(s_changes_told); RW(s_dsound); RW(pads);
    RW(sample_at); RW(sample_mask); RW(at); RW(packet); RW(cur);
}
