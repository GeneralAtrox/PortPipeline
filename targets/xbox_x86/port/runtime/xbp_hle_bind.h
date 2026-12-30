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
    if (f->purge == 8 && rd8(a) == 0xe9 && (to = sound_call(a)) != NULL && to->purge == 8 &&
        (!strcmp(to->name, "DirectSound::CDirectSoundStream::SetMixBins") ||
         !strcmp(to->name, "DirectSound::CDirectSoundStream::SetMixBinVolumes"))) return to->name;
    /* Stream interface -> locked method -> embedded voice (this + 4). */
    if (f->purge == 8 && rd8(a) == 0xe9 && (to = sound_call(a)) != NULL && to->purge == 8 &&
        xbp_ram(to->addr, 58) && rd32(to->addr + 49) == 0x5004c083 &&
        (to = sound_call(to->addr + 53)) != NULL && to->purge == 8 &&
        (to = sound_call(to->addr + 14)) != NULL && !strcmp(to->name, "DirectSound::CDirectSoundVoiceSettings::SetFormat"))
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
        (to = sound_call(a+20)) != NULL && to->purge == 8 &&
        (to = sound_call(to->addr+49)) != NULL && to->purge == 8 &&
        (to = sound_call(to->addr+14)) != NULL && !strcmp(to->name, "DirectSound::CDirectSoundVoiceSettings::SetFormat"))
        return "IDirectSoundBuffer_SetFormat";
    return NULL;
}

static int sound_helper(const XbpFn *f)
{
    if (!f->fn || !f->name) return 0;
    /* The XDK WMA XMO is a software codec. Run its factory with its
     * original file callbacks, vtable, seek state and packet completion.
     * Only the decoded PCM stream crosses the DirectSound boundary. */
    if (!strcmp(f->name, "WmaCreateDecoder") || !strcmp(f->name, "WmaCreateDecoderEx")) return 1;
    const char *pcm = "DirectSound::WaveFormat::CreatePcmFormat";
    const char *adpcm = "DirectSound::WaveFormat::CreateXboxAdpcmFormat";
    if (!strcmp(f->name, pcm) || !strcmp(f->name, adpcm)) return 1;
    if (strncmp(f->name, "DSOUND@", 7) || !xbp_ram(f->addr, 5)) return 0;
    /* Retail no-op routine (xor eax,eax / ret imm16), or format tail call. */
    if ((rd16(f->addr) == 0xc033 && rd8(f->addr + 2) == 0xc2 && rd16(f->addr + 3) == f->purge) ||
        (f->purge == 16 && rd8(f->addr) == 0xe9 && sdk_target(f->addr, f->role, 16, pcm)) ||
        (f->purge == 12 && rd8(f->addr) == 0xe9 && sdk_target(f->addr, f->role, 12, adpcm))) return 1;
    return 0;
}

/* Older XDK tables leave some wrappers unnamed. Match the code, not
 * an address. The four-word global copy touches no device registers. */
static const char *unnamed_d3d(const XbpFn *f)
{
    static const u8 surface[] = {0x8b,0x44,0x24,0x14,0x8b,0x4c,0x24,0x0c,0x8b,0x54,0x24,0x08,
                                 0x50,0x8b,0x44,0x24,0x08,0x51,0x52,0x50,0xe8};
    const u8 *p = xbp_ram(f->addr, 45);
    if (!p) return 0;
    if (!f->purge && !p[1] && p[0] == 0x6a && p[2] == 0xe8 && p[7] == 0xc3 &&
        sdk_target(f->addr + 2, f->role, 4, "D3D::SetFence"))
        return "D3DDevice_InsertFence";
    if (f->purge == 4 && p[0] == 0xe9 && sdk_target(f->addr, f->role, 4, "D3D::BlockOnResource"))
        return "D3D::BlockOnResource";
    if (f->purge == 20 && !memcmp(p, surface, sizeof surface) &&
        p[25] == 0xc2 && p[26] == 20 && !p[27])
        return "D3DDevice_CreateDepthStencilSurface";
    if (f->fn && !f->purge && p[0] == 0xa1 && p[5] == 0x8b && p[6] == 0x0d &&
        p[11] == 0x8b && p[12] == 0x15 && p[17] == 0xa3 && p[22] == 0xa1 &&
        p[27] == 0x89 && p[28] == 0x0d && p[33] == 0x89 && p[34] == 0x15 &&
        p[39] == 0xa3 && p[44] == 0xc3) return "";
    return 0;
}

typedef struct RoleBinding {
    int stub, translated, release, delete_ps, feedback;
    const char *alias;
} RoleBinding;
static RoleBinding *s_bind;
void xbp_d3d_bind(u32 index, const char *name);
void xds_bind(u32 index, const char *name);

int xbp_import_candidate(const XbpFn *f) { return s_bind[f - xbp_fn_table].stub; }

/* Only classify after the XBE and kernel thunks are present. The thunk
 * destination itself can change, so import_stub still reads its slot. */
void xbp_hle_bind(void)
{
    if (!s_bind && (s_bind = calloc(xbp_fn_count, sizeof *s_bind)) == NULL)
        xbp_stop("memory", "the library bindings", 0);
    for (u32 i = 0; i < xbp_fn_count; i++) {
        const XbpFn *f = &xbp_fn_table[i];
        const char *n = f->name;
        RoleBinding *b = &s_bind[i];
        if (!n || !f->role || f->role == XBP_ROLE_REFUSED) continue;
        *b = (RoleBinding){0};
        b->stub = !strncmp(n, "D3D8@", 5) || !strncmp(n, "DSOUND@", 7);
        if (family(f->role) == 1) {
            if (b->stub) b->alias = unnamed_d3d(f);
            b->translated = (b->alias && !*b->alias) || !strcmp(n, "D3D_FreeContiguousMemory") ||
                            !strcmp(n, "D3D::CleanPrivateData");
            b->delete_ps = !strcmp(n, "D3DDevice_DeletePixelShader");
            b->release = !strcmp(n, "D3D_DestroyResource") || !strcmp(n, "D3D::DestroyResource") ||
                         !strcmp(n, "D3DResource_Release");
            xbp_d3d_bind(i, b->alias ? b->alias : n);
        } else if (family(f->role) == 2) {
            b->translated = f->role == XBP_ROLE_DSOUND && sound_helper(f);
            if (f->role == XBP_ROLE_DSOUND) b->alias = sound_wrapper(f);
            xds_bind(i, b->alias ? b->alias : n);
        } else b->feedback = !strcmp(n, "XInputSetState");
    }
}
