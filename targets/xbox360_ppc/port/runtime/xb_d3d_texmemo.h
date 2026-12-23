/* xb_d3d_tex.h, XB_TEX_DIRTY: a fetch slot whose constant has not changed since this frame's last draw keeps the texture it found (one
 * translation unit with xb_d3d.c). textures_for_draw already looks only at the slots a draw's shaders sample (xb_d3d_tmask.h); each of those was
 * still worked out from its fetch constant at every draw: the Resolve copies looked through, the host texture looked up by key, the table of
 * textures decoded this frame probed.
 *
 * A slot is kept on the terms fetch_texture has for not decoding again: the same frame, and the table still names the texture as decoded in it.
 * Its six fetch words are read again at every draw, and any Resolve since ends it (s_resolved_gen). A slot whose memory a Resolve wrote is never
 * kept: whether its host copy still stands turns on a hash of the memory at each draw (resolved_texture). Nor is a volume or an empty slot.
 * XB_TEX_DIRTY=0 works every slot out at every draw, as before; =check does both, logs what differs and uses the full answer */
typedef struct {
    u32 words[6], frame, bias, gamma, slot[4], w05[3];
    LONG gen;
    unsigned at;   /* its place in s_tex_seen */
    u64 key;
    XbHostTex *t;  /* 0 nothing kept; a host texture is never freed (xb_host_object) */
} TexMemo;
static __declspec(thread) TexMemo t_tex_memo[XB_TEX_SLOTS];

static int tex_dirty(void)   /* 0 off, 1 on, 2 checked */
{
    static int on = -1;
    if (on < 0) { const char *e = getenv("XB_TEX_DIRTY"); on = !e ? 1 : e[0] == '0' ? 0 : e[0] == 'c' ? 2 : 1; }
    return on;
}

static void tex_memo_check(const TexMemo *m, unsigned i, const XbHostTex *t)
{
    static LONG64 n, bad;
    const int differs = t != m->t || xb_tex_bias[i] != m->bias || xb_tex_gamma[i] != m->gamma
        || memcmp(xb_slot_fetch[i], m->slot, sizeof m->slot) || memcmp(xb_slot_fetch_w05[i], m->w05, sizeof m->w05);
    if (differs && InterlockedIncrement64(&bad) <= 8)
        port_log("texture memo (XB_TEX_DIRTY=check) frame %u: slot %u at %08x was kept as another texture or state than it has\n", s_frame, i, m->words[1]);
    if (InterlockedIncrement64(&n) % 100000 == 0) port_log("texture memo (XB_TEX_DIRTY=check): %lld slots kept, %lld would have differed\n", n, bad);
}

/* fetch_texture, or what it answered for these same words this frame */
static XbHostTex *slot_texture(unsigned i)
{
    TexMemo *m = &t_tex_memo[i];
    const u32 at = s_fetch_dev + XB_D3D_FETCH_OFFSET + 24u * i, frame = s_frame;
    const LONG gen = s_resolved_gen;
    XbHostTex *t;
    u32 w[6];
    unsigned k;
    if (!tex_dirty()) return fetch_texture(i);
    for (k = 0; k < 6; k++) w[k] = rd32(at + 4u * k);
    if (m->t && m->frame == frame && m->gen == gen && !memcmp(m->words, w, sizeof w) && s_tex_seen[m->at].key == m->key && s_tex_seen[m->at].frame == frame) {
        if (tex_dirty() == 2) {
            t = fetch_texture(i);
            tex_memo_check(m, i, t);
            return t;
        }
        xb_tex_bias[i] = m->bias, xb_tex_gamma[i] = m->gamma;
        memcpy(xb_slot_fetch[i], m->slot, sizeof m->slot);
        memcpy(xb_slot_fetch_w05[i], m->w05, sizeof m->w05);
        return m->t;
    }
    m->t = 0;
    t_tex_at = ~0u, t_tex_resolved = 0;
    t = fetch_texture(i);
    if (!t || t_tex_at == ~0u || t_tex_resolved) return t;
    memcpy(m->words, w, sizeof w);
    m->frame = frame, m->gen = gen, m->at = t_tex_at, m->key = s_tex_seen[t_tex_at].key;
    m->bias = xb_tex_bias[i], m->gamma = xb_tex_gamma[i];
    memcpy(m->slot, xb_slot_fetch[i], sizeof m->slot);
    memcpy(m->w05, xb_slot_fetch_w05[i], sizeof m->w05);
    m->t = t;
    return t;
}
