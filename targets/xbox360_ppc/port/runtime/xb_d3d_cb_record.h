/* The calls that only record into the buffer: the library's device setters and draws the kit has cases for. A call with a case that
 * is not here runs at once (logged once each), so a new setter mapped later must be added */
static int cb_recorded(u32 target)
{
    switch (target) {
#ifdef XB_D3D_STATES_3529
    case 0x824652f0: case 0x82468268: case 0x8245ecb8: case 0x8245ed58: case 0x8245f160: case 0x8245f5d8:
#endif
    case 0x82743a40:   /* Nested RunCommandBuffer */
    case 0x82143720:   /* ClearF */
    case 0x82754d58:   /* Query::Issue runs between the recorded draws. */
    case 0x821c9bf0: case 0x821c9428: case 0x821ca348: case 0x821ca070: case 0x821d0708: case 0x821d00a8: case 0x82761f00: case 0x821ccea0:
    case 0x821ccf78: case 0x821c88b8: case 0x821c8a60: case 0x821cc448: case 0x82765b00: case 0x821cd418: case 0x821cd248: case 0x821cd088:
    case 0x821d12f0: case 0x821d18f0: case 0x829fcfc0: case 0x821d24b0: case 0x82761d90: case 0x82758c98: case 0x821c9548: case 0x82746ed0:
        return 1;
    }
    return 0;
}

/* XB_CB_PARTS (on by default; =0 a kept call's whole arguments read at each run; =check also compared with the record): most setters pass integers
 * only, so which of the float and stack arguments are not all zero is worked out once, when the call is recorded, and a run reads the lines that
 * hold something. The record was written on the recorder's core: every line of it is a miss on the runner's */
enum { CB_PART_F = 1, CB_PART_S = 2 };

static int cb_parts_mode(void)
{
    static int mode = -1;
    if (mode < 0) { const char *e = getenv("XB_CB_PARTS"); mode = e && e[0] == '0' ? 0 : e && e[0] == 'c' ? 2 : 1; }
    return mode;
}

static u32 cb_parts(const TcArgs *a)
{
    static const TcArgs none = {0};
    if (!cb_parts_mode()) return CB_PART_F | CB_PART_S;
    return (memcmp(a->f, none.f, sizeof a->f) ? CB_PART_F : 0u) | (memcmp(a->s, none.s, sizeof a->s) ? CB_PART_S : 0u);
}

/* A run's arguments for the kept call k, as copying them whole gives; *held: the parts c has something in from the call before. next: the call after */
static void cb_args(TcArgs *c, const CbCall *k, const CbCall *next, unsigned *held)
{
    if (next) _mm_prefetch((const char *)next, _MM_HINT_T0), _mm_prefetch((const char *)next + 64, _MM_HINT_T0);
    memcpy(c->r, k->a.r, sizeof c->r);
    if (k->parts & CB_PART_F) memcpy(c->f, k->a.f, sizeof c->f);
    else if (*held & CB_PART_F) memset(c->f, 0, sizeof c->f);
    if (k->parts & CB_PART_S) memcpy(c->s, k->a.s, sizeof c->s);
    else if (*held & CB_PART_S) memset(c->s, 0, sizeof c->s);
    c->ip[0] = k->a.ip[0];
    *held = k->parts;
    if (cb_parts_mode() == 2 && (memcmp(c, &k->a, offsetof(TcArgs, nv)) || c->ip[0] != k->a.ip[0])) xb_stop("d3d_cb", "a kept call's arguments differ from its record (XB_CB_PARTS)", k->entry);
}

/* Whether 64 bytes (four constant registers) are the same */
static __forceinline int cb_same4(const void *x, const void *y)
{
    const __m128i *a = (const __m128i *)x, *b = (const __m128i *)y;
    __m128i e = _mm_and_si128(_mm_and_si128(_mm_cmpeq_epi8(_mm_loadu_si128(a), _mm_loadu_si128(b)), _mm_cmpeq_epi8(_mm_loadu_si128(a + 1), _mm_loadu_si128(b + 1))),
                              _mm_and_si128(_mm_cmpeq_epi8(_mm_loadu_si128(a + 2), _mm_loadu_si128(b + 2)), _mm_cmpeq_epi8(_mm_loadu_si128(a + 3), _mm_loadu_si128(b + 3))));
    return _mm_movemask_epi8(e) == 0xffff;
}

/* Copies what argument k points at into the buffer's arena and points the kept call there */
static void cb_copy(CbList *l, CbCall *c, unsigned k, u32 size)
{
    u32 src = (u32)c->a.r[k], i;
    if (!src || !size) return;
    size = (size + 3) & ~3u;
    if (size > CB_ARENA) xb_stop("d3d_cb", "one copy past a command buffer chunk's 64 KB", l->cb);
    if (!l->nchunk || l->used + size > CB_ARENA) {   /* the next chunk: kept from an earlier recording, or new */
        if (l->nchunk) l->cur++;
        if (l->cur == CB_CHUNKS) xb_stop("d3d_cb", "a command buffer's copies past 16 chunks (1 MB)", l->cb);
        if (l->cur == l->nchunk) l->chunk[l->nchunk++] = cb_pool_get(0);
        l->used = 0;
    }
    for (i = 0; i < size; i += 4) wr32(l->chunk[l->cur] + l->used + i, rd32(src + i));
    c->a.r[k] = l->chunk[l->cur] + l->used;
    l->used += size;
}

/* Too Human writes its fetch constants (+0x480) and its 256 vertex and 256 pixel shader constants (+0x780 to +0x2780) into the device inline while it
 * records, with no call the kit sees; the packets would carry them. Each recorded DrawIndexedVertices keeps a copy of that block and its run reads the
 * copy (t_snap). Read live, every draw of a run had the values the recorder held last and the menu's 3D drew nothing, even in flat colour (MAGNUS,
 * 2026-11-06). A copy the same as the one before is shared. Answers the address the draw reads the device's fields from: the copy less 0x480.
 * The copy ends with a mask of the 512 constant registers that differ from the device at BeginCommandBuffer (cb_base): only those were set while
 * recording, and a run takes only those; the rest it inherits from the device it runs on, as the GPU's registers would hold them (Too Human's
 * ViewProjectionMatrix, c12, is never set while recording: copied whole, every 3D draw had a zero matrix and drew nothing).
 * The mask is every register any draw of the recording so far has set, not only those that differ at this draw: a register a draw sets and the game puts
 * back before the next draw is set again in the packets, so the next draw takes its copy's value too. With the difference alone, a later draw whose
 * register was back at the baseline kept an earlier draw's value on the host. XB_SNAP_MASK=diff gives the mask as before (2026-11-13) */
static void cb_constant_mask(CbList *l, u32 dev, const u8 *data, u8 *mask)
{
    static int diff_only = -1;
    if (diff_only < 0) { const char *e = getenv("XB_SNAP_MASK"); diff_only = e && !strcmp(e, "diff"); }
    memset(mask, 0, 64);
    for (unsigned r = 0; r < 512; r++) {
        unsigned offset = XB_D3D_FLOAT_OFFSET - CB_SNAP_AT + 16u * r;
        if (l->baseg && !(r & 3u) && cb_same4(data + offset, tc_base + l->baseg + offset)) {   /* most groups of four are the baseline's */
            r += 3u;
            continue;
        }
        if (!l->baseg || memcmp(data + offset, tc_base + l->baseg + offset, 16))
            mask[r >> 3] |= (u8)(1u << (r & 7));
    }
#ifdef XB_D3D_STATES_3529
    /* The SDK marks groups of four registers even when a setter reuses the recording device's values. */
    for (unsigned bank = 0; bank < 2; ++bank) {
        u64 dirty = rd64(dev + bank * 8u);
        unsigned long group;
        while (_BitScanForward64(&group, dirty)) {
            unsigned r = bank * 256u + (63u - group) * 4u;
            mask[r >> 3] |= (u8)(15u << (r & 7u));
            dirty &= dirty - 1u;
        }
    }
#else
    (void)dev;
#endif
    if (!diff_only)
        for (unsigned r = 0; r < 64; r++) l->touched[r] |= mask[r], mask[r] = l->touched[r];
}

static u32 cb_snap(CbList *l, u32 dev)
{
    u32 at;
    if (!dev) return 0;
    u8 mask[64];
    cb_constant_mask(l, dev, tc_base + dev + CB_SNAP_AT, mask);
    if (l->snap_last && !memcmp(tc_base + l->snap_last, tc_base + dev + CB_SNAP_AT, CB_SNAP_SIZE) &&
        !memcmp(tc_base + l->snap_last + CB_SNAP_SIZE, mask, sizeof mask)) return l->snap_last - CB_SNAP_AT;
    if (!l->nsnap || l->snap_used + CB_SNAP_SIZE + 64u > CB_SNAP_CHUNK) {   /* the next chunk: kept from an earlier recording, or new */
        if (l->nsnap) l->snap_cur++;
        if (l->snap_cur == CB_SNAPS) xb_stop("d3d_cb", "a command buffer's constant copies past 64 chunks (64 MB)", l->cb);
        if (l->snap_cur == l->nsnap) l->snap[l->nsnap++] = cb_pool_get(1);
        l->snap_used = 0;
    }
    at = l->snap[l->snap_cur] + l->snap_used;
    memcpy(tc_base + at, tc_base + dev + CB_SNAP_AT, CB_SNAP_SIZE);
    memcpy(tc_base + at + CB_SNAP_SIZE, mask, sizeof mask);
    l->snap_used += CB_SNAP_SIZE + 64u, l->snap_last = at;
    return at - CB_SNAP_AT;
}

/* cb_snap's copy stored as a difference: the 16-byte vectors of the copy (the device's fields +0x480..+0x2780, then the 64-byte mask) that differ from
 * the copy the draw before had (dprev; at the first draw, the baseline and an empty mask). A full copy was about 9 KB a draw and Too Human's kit memory
 * rose by 358 MB of them to its out-of-memory stop (tx1112 census, 2026-11-13). The copy is made and compared, not built from the setters the kit
 * sees: the game writes most constants into the device inline, so a diff against the previous copy is exact whatever wrote them. The mask is worked
 * out as cb_snap does (XB_SNAP_MASK=diff too). A run rebuilds each draw's copy in order (cb_delta_start, cb_delta_apply), byte for byte cb_snap's.
 * Stored: a word n, then n of (vector number, 16 bytes), in host memory. Answers (chunk << 16) | offset | 1, or 0 with no device */
static u32 cb_delta(CbList *l, u32 dev)
{
    static __declspec(thread) u8 cur[CB_SNAP_SIZE + 64u];
    u8 *rec;
    u32 n = 0, r, need, k, at;
    if (!dev) return 0;
    memcpy(cur, tc_base + dev + CB_SNAP_AT, CB_SNAP_SIZE);   /* once: the recorder may write the device inline, but not during this call */
    cb_constant_mask(l, dev, cur, cur + CB_SNAP_SIZE);
    u32 changed[CB_VECS];
    int reuse = draw_reuse();
    if (reuse) {
        for (r = 0; r < CB_VECS; ++r) {
            if (!(r & 3u) && r + 4u <= CB_VECS && cb_same4(cur + 16u * r, l->dprev + 16u * r)) {
                r += 3u;
                continue;
            }
            __m128i a = _mm_loadu_si128((const __m128i *)(cur + 16u * r));
            __m128i b = _mm_loadu_si128((const __m128i *)(l->dprev + 16u * r));
            if (_mm_movemask_epi8(_mm_cmpeq_epi8(a, b)) != 0xffff) changed[n++] = r;
        }
    } else for (r = 0; r < CB_VECS; r++) n += memcmp(cur + 16u * r, l->dprev + 16u * r, 16) != 0;
    need = 4u + 20u * n;
    if (!l->dnchunk || l->dused + need > CB_DCHUNK) {   /* the next chunk: kept from an earlier recording, or new */
        if (l->dnchunk) l->dcur++;
        if (l->dcur == CB_DCHUNKS) xb_stop("d3d_cb", "a command buffer's constant deltas past 1024 chunks (64 MB)", l->cb);
        if (l->dcur == l->dnchunk) {
            if ((l->dchunk[l->dnchunk] = (u8 *)malloc(CB_DCHUNK)) == 0) xb_stop("d3d_cb", "out of host memory for a command buffer's constants", l->cb);
            l->dnchunk++;
        }
        l->dused = 0;
    }
    rec = l->dchunk[l->dcur] + l->dused;
    memcpy(rec, &n, 4);
    k = 4;
    for (u32 i = 0; i < (reuse ? n : CB_VECS); ++i) {
        r = reuse ? changed[i] : i;
        if (reuse || memcmp(cur + 16u * r, l->dprev + 16u * r, 16)) {
            memcpy(rec + k, &r, 4), memcpy(rec + k + 4, cur + 16u * r, 16), k += 20;
            memcpy(l->dprev + 16u * r, cur + 16u * r, 16);
        }
    }
    at = (l->dcur << 16) | l->dused | 1u;
    l->dused += need, l->dbytes += need;
    return at;
}

/* A run's copy before its first draw: the buffer's baseline and an empty mask, what dprev held at BeginCommandBuffer. In guest memory (scratch, the
 * size of a cb_snap copy), since the draw reads it as a device's fields */
static void cb_delta_start(const CbList *l, u32 scratch)
{
    memcpy(tc_base + scratch, tc_base + l->baseg, CB_SNAP_SIZE);
    memset(tc_base + scratch + CB_SNAP_SIZE, 0, 64);
}

/* A recorded draw's difference (cb_delta's answer) into the run's copy: after it the copy is the one cb_snap would have kept for that draw */
static void cb_delta_apply(const CbList *l, u32 at, u32 scratch)
{
    const u8 *rec = l->dchunk[at >> 16] + (at & 0xfffcu);
    u32 n, k, r;
    memcpy(&n, rec, 4);
    for (k = 0; k < n; k++) {
        memcpy(&r, rec + 4u + 20u * k, 4);
        memcpy(tc_base + scratch + 16u * r, rec + 8u + 20u * k, 16);
    }
}

#ifdef XB_D3D_STATES_3529
static int entry_3529(u32 target, const TcArgs *a, u64 *r3);

static void tiling_clear_rects_3529(u32 device, u32 *rect, unsigned *count)
{
    unsigned tiles = rd32(device + 0x30b8u);
    if (tiles > 8u) xb_stop("d3d_tiling", "too many tile clear rectangles", tiles);
    if (tiles > 1u) {
        *rect = device + 0x30bcu;
        *count = tiles;
    }
}
#endif

static int cb_record(u32 entry, u32 target, const TcArgs *a, u32 device, u64 *r3)
{
    CbList *l = t_rec;
    CbCall *c;
    int state = xb_state_kind(target, entry);   /* 0 not a state call, 1 a setter, 2 a getter */
    if (target == 0x829fc210 || target == 0x821d0e58 || target == 0x821d0e48)
        xb_stop("d3d_cb", "BeginVertices while a command buffer records: its vertices are written after the call returns", entry);
    if (state == 2 || (!state && !cb_recorded(target))) {
        static u32 said[32];
        unsigned i;
        if (!target && !state) return 0;   /* not a call the kit has: it stops where it is */
        for (i = 0; i < 32 && said[i] && said[i] != entry; i++) {}
        if (i < 32 && !said[i]) {
            said[i] = entry;
            D3D_LOG("d3d command buffer %08x: %08x (%08x) made at once while it records\n", l->cb, entry, target);
        }
        return 0;
    }
    if (l->n == l->cap) {
        l->cap = l->cap ? l->cap * 2 : 256;
        l->call = (CbCall *)realloc(l->call, l->cap * sizeof *l->call);
        if (!l->call) xb_stop("d3d_cb", "out of host memory for a command buffer", l->cb);
    }
    c = &l->call[l->n++];
    c->entry = entry;
    c->a = *a;
    c->parts = cb_parts(a);
    c->up[0] = xb_caller(1), c->up[1] = xb_caller(2), c->up[2] = xb_caller(3);
    /* every draw kind keeps its copy: a replayed draw reads its fetch constants (textures, streams) and constants from it, never from the device the
     * recorder is changing (DrawVertices read them live until 2026-11-13). With cb_delta (XB_CB_DELTA, on) it keeps the difference from the draw before */
    int snap = target == 0x829fcfc0 || target == 0x821d18f0 || target == 0x821d12f0;
#ifdef XB_D3D_STATES_3529
    snap |= target == 0x8245ecb8 || target == 0x8245ed58 || target == 0x8245f160 || target == 0x8245f5d8 ||
            target == 0x82143720 || target == 0x821d24b0;
#endif
    if (target == 0x824652f0u || target == 0x82754d58u) device = 0;   /* Issue takes a query object. */
    c->snap = !snap ? 0 : cb_delta_on() ? cb_delta(l, device) : cb_snap(l, device);
#ifdef XB_DEV_DEPTHCONTROL
    c->dc = device ? rd32(device + XB_DEV_DEPTHCONTROL) : 0;
#endif
#ifdef XB_DEV_COLORMASK
    c->dw[0] = device ? rd32(device + XB_DEV_COLORMASK) : 0xffffu;
    c->dw[1] = device ? rd32(device + XB_DEV_COLORCONTROL) : 7u;
    c->dw[2] = device ? rd32(device + XB_DEV_MODECONTROL) : 0;
#endif
    if (state == 1) xb_state_recorded(target, entry, a);   /* the game's next getter sees it, as the library's copy would */
    switch (target) {
    case 0x821c9bf0:   /* SetViewport: D3DVIEWPORT9. The device's six floats now, as the library writes them while it records: Too Human's full-screen
                        * passes (82990808) record a target and viewport, then size their quads from the device's fields. Written only at the run, they
                        * held the 320x180 of the last pass run on the render thread, and the final copy and the interface came out in a 320x180 corner
                        * of the 1280x720 frame (MAGNUS, 2026-11-06) */
        if (a->r[0] && a->r[1]) {
            u32 v = (u32)a->r[1], z0 = rd32(v + 16), z1 = rd32(v + 20);
            float f[6] = {(float)rd32(v), (float)rd32(v + 4), (float)rd32(v + 8), (float)rd32(v + 12), 0, 0};
            memcpy(&f[4], &z0, 4), memcpy(&f[5], &z1, 4);
            view_to_device((u32)a->r[0], f);
        }
        cb_copy(l, c, 1, 24); break;
    case 0x821ccea0: case 0x821ccf78:   /* shader constants, count vectors: stored in the device now as the library does, so the next draw's copy (cb_snap) holds them */
        if ((u32)a->r[1] + (u32)a->r[3] <= 256u && a->r[0] && a->r[2])
            memcpy(tc_base + (u32)a->r[0] + 16u * ((target == 0x821ccf78 ? 376u : 120u) + (u32)a->r[1]), tc_base + (u32)a->r[2], (u32)a->r[3] * 16u);
        cb_copy(l, c, 2, (u32)a->r[3] * 16); break;
    case 0x82765b00: cb_copy(l, c, 2, (u32)a->r[1] * 16); break;                         /* Clear: count rects */
#ifdef XB_D3D_STATES_3529
    case 0x82468268u: {     /* Guest code reading the mask before EndCommandBuffer sees the recorded value. */
        u64 ignored;
        entry_3529(target, a, &ignored);
        break;
    }
#endif
    case 0x82143720: {   /* ClearF also initializes each tile of a BeginTiling region. */
        u32 rect = (u32)c->a.r[2];
        unsigned count = 1;
#ifdef XB_D3D_STATES_3529
        if (c->up[0] == 0x82462b58u) tiling_clear_rects_3529(device, &rect, &count);
#endif
        c->a.r[2] = rect;
        c->a.r[6] = count;
        cb_copy(l, c, 2, 16u * count);
        cb_copy(l, c, 3, 16);
        break;
    }
#ifdef XB_D3D_STATES_3529
    case 0x8245ecb8: { /* DrawIndexedVerticesUP: the caller owns both arrays. */
        u32 stride = (u32)a->s[0], index_size = a->r[6] & 4u ? 4u : 2u;
        u64 start = tc_port_address((u32)a->r[7]) + (u64)(u32)a->r[2] * stride;
        u64 vertex_bytes = (u64)(u32)a->r[3] * stride, index_bytes = (u64)(u32)a->r[4] * index_size;
        if (start + vertex_bytes > 0x100000000ull || vertex_bytes > CB_ARENA || index_bytes > CB_ARENA)
            xb_stop("d3d_cb", "indexed immediate data exceeds the recording arena", entry);
        c->a.r[7] = (u32)start;
        cb_copy(l, c, 5, (u32)index_bytes);
        cb_copy(l, c, 7, (u32)vertex_bytes);
        break;
    }
#endif
    case 0x82761f00: cb_copy(l, c, 3, (u32)a->r[2] * 16); cb_copy(l, c, 4, 16); break;   /* BeginTiling: count rects, colour */
    case 0x821d00a8: cb_copy(l, c, 3, (u32)a->r[2] * 16); cb_copy(l, c, 4, 16); break;
    case 0x821d0708: cb_copy(l, c, 2, 64); cb_copy(l, c, 4, 16); break;                  /* EndTiling: rects (up to 4 tiles), colour */
    case 0x821d24b0: cb_copy(l, c, 2, 16); cb_copy(l, c, 4, 8); cb_copy(l, c, 7, 16); break;   /* Resolve: rect, point, colour */
    case 0x821d12f0: cb_copy(l, c, 3, (u32)a->r[2] * (u32)a->r[4]); break;               /* DrawVerticesUP: count vertices of stride */
    /* SetStreamSource and SetIndices: the buffer's header (data at +0x18, size at +0x1c), as the packets hold its addresses. Too Human frees headers once
     * recorded: a run while the town loaded read one given back (MAGNUS, 2026-11-06, frames 504 and 514) */
    case 0x821c9428: cb_copy(l, c, 2, 32); break;
    case 0x821ca348:   /* SetRenderTarget: a header the game made, as described now (the host picks its surface by it at the run) */
        if (a->r[2] && !find_res((u32)a->r[2])) {
            u32 w, h, type = header_decode((u32)a->r[2], &w, &h);
            c->a.r[5] = CB_RT_MARK, c->a.r[6] = w, c->a.r[7] = (type << 16) | (h & 0xFFFF);
            c->a.r[4] = rd32((u32)a->r[2] + 0x1c);   /* its colour info, with the target's exponent bias (th_target_bias) */
            c->a.s[7] = rd32((u32)a->r[2] + 0x18);   /* Keep the pitch and sample layout for matching colour views at replay. */
        }
        break;
    case 0x821c9548: cb_copy(l, c, 1, 32); break;
    }
    *r3 = 0;
    return 1;
}

/* Where a run takes the constant registers its draws did not set (cb_snap's mask): on the device it was recorded on, the buffer's copy of that device's
 * fields as its recording began (baseg). The device itself is the recorder's, which the game changes inline while it records the next buffer on
 * another thread: read at the run, the inherited registers were whatever the next frame's recording held at that moment. Run on another device, that
 * device's fields, as before. XB_REPLAY_INHERIT=live: the running device's fields always (before 2026-11-13) */
static u32 cb_inherit_from(const CbList *l, u32 run_dev)
{
    static int live = -1;
    if (live < 0) { const char *e = getenv("XB_REPLAY_INHERIT"); live = e && !strcmp(e, "live"); }
    return !live && l->baseg && run_dev && run_dev == l->dev ? l->baseg - CB_SNAP_AT : run_dev;
}

/* A diagnostic line for the first 6 runs and every 2000th: which device and thread recorded the buffer and which runs it, whether another thread is
 * recording on that device now, and how many of the 512 constant registers differ between the buffer's baseline and the device at the run */
static void cb_run_diag(const CbList *l, u32 run_dev)
{
    static LONG runs;
    LONG k = InterlockedIncrement(&runs);
    unsigned i, r, ndiff = 0, vp = 0, other = 0, basec12 = 0;
    if (k > 6 && k % 2000) return;
    AcquireSRWLockShared(&s_cb_lock);
    for (i = 0; i < CB_LISTS; i++)
        if (&s_cb[i] != l && s_cb[i].recording && s_cb[i].dev == run_dev) other++;
    ReleaseSRWLockShared(&s_cb_lock);
    if (l->baseg && run_dev)
        for (r = 0; r < 512; r++)
            if (memcmp(tc_base + l->baseg + 0x300u + 16u * r, tc_base + run_dev + 0x780u + 16u * r, 16)) ndiff++, vp += r >= 12 && r < 16;
    for (r = 0; l->baseg && r < 16; r++) basec12 |= rd32(l->baseg + 0x300u + 16u * 12u + 4u * r);
    port_log("d3d run %ld of %08x: recorded on device %08x thread %lu, run on %08x thread %lu; %u other buffers recording on it now; %u of 512 constant registers "
             "differ between its baseline and the device (vertex c12..c15: %u), baseline c12..c15 %s; inherited from %s\n", (long)k, l->cb, l->dev, l->tid, run_dev,
             GetCurrentThreadId(), other, ndiff, vp, basec12 ? "set" : "zero", cb_inherit_from(l, run_dev) == run_dev ? "the device" : "the baseline");
}
