/* The device fields a draw entry reads, on the thread that draws: its fetch constants and constants (a replayed draw's copy, t_snap, else the device) and
 * its depth-control, colour mask, colour control and mode control words (a replayed call's as recorded, t_dc / t_dw, else the device's now) */
static void draw_entry_state(u32 dev)
{
    recover_target(dev, 0);
    s_fetch_dev = t_snap ? t_snap : dev, s_snap_mask = t_snap ? tc_base + t_snap + CB_SNAP_AT + CB_SNAP_SIZE : 0;   /* t_snap: a replayed draw's copy (cb_snap) */
#ifdef XB_DEV_DEPTHCONTROL
    xb_gpu_depth_word(t_dc_on ? t_dc : rd32(dev + XB_DEV_DEPTHCONTROL));
#endif
#ifdef XB_DEV_COLORMASK
    if (t_dc_on) xb_gpu_dev_words(t_dw[0], t_dw[1], t_dw[2]);
    else xb_gpu_dev_words(rd32(dev + XB_DEV_COLORMASK), rd32(dev + XB_DEV_COLORCONTROL), rd32(dev + XB_DEV_MODECONTROL));
#endif
}

/* A game's entry to the name its call goes by here (games/<game>/xb_game.h), or 0, which no case has, so the entry stops */
static u32 lib_call(u32 target)
{
#ifdef XB_LIB_CALLS_ARE_LABELS
    return target;
#else
    static const u32 calls[][2] = {XB_LIB_CALLS};
    enum { CALLS = sizeof calls / sizeof calls[0], LUT = 1024 };   /* open addressing, never more than half full */
    static struct { u32 from, to; } lut[LUT];
    static volatile LONG ready;   /* 0 not made, 1 being made, 2 made, 3 not used (XB_LIB_LUT=0, or it disagreed with the list) */
    size_t i;
    if (target >= XB_XACT_BASE && target < XB_XACT_BASE + 0x2000) return target;   /* the kit's own methods (a game's entries are above them, 0x82...) */
    if (ready == 2) {   /* the list below was scanned at every library call, tens of thousands a frame */
        for (u32 h = (target >> 2) * 2654435761u >> 22; lut[h].from; h = (h + 1u) & (LUT - 1u))
            if (lut[h].from == target) return lut[h].to;
        return 0;
    }
    if (!InterlockedCompareExchange(&ready, 1, 0)) {
        const char *e = getenv("XB_LIB_LUT");
        LONG good = CALLS <= LUT / 2 && !(e && e[0] == '0');
        for (i = 0; good && i < CALLS; i++) {
            u32 h = (calls[i][0] >> 2) * 2654435761u >> 22;
            while (lut[h].from && lut[h].from != calls[i][0]) h = (h + 1u) & (LUT - 1u);
            if (!lut[h].from) lut[h].from = calls[i][0], lut[h].to = calls[i][1];   /* the first of a repeated entry, as the scan answers */
            good = calls[i][0] != 0;
        }
        InterlockedExchange(&ready, good ? 2 : 3);
    }
    for (i = 0; i < CALLS; i++)
        if (calls[i][0] == target) return calls[i][1];
    return 0;
#endif
}

#if defined(XB_D3D_STATES_2417) && XB_D3D_STATES_2417 == 0x826e4538u
#include "xb_d3d_indexed_up.h"
#endif

#ifdef XB_D3D_STATES_3529
/* The recording device belongs to this guest thread until EndCommandBuffer.
 * Bound draws only append a snapshot to its private list. They need neither
 * the presenting context nor a wait for the previous list's GPU uploads.
 * Buffer Begin/End, shared state changes and replay stay serialized. */
static int record_draw_3529(u32 target, const TcArgs *a, u64 *r3)
{
    if (!t_rec || t_rec->dev != (u32)a->r[0]) return 0;
    if (s_begin_pending && !record_immediate_3529()) return 0;
    if (target == 0x8245e268u) return entry_3529(target, a, r3);
    /* Like draws, recorded clear and resolve copy their arguments and
     * device state into this thread's list. Keep the guest entry for
     * replay, but use the mapped opcode for cb_record's deep copies. */
    if (target == 0x824611a0u || target == 0x82461b80u) {
        old_constants_flush();
        return cb_record(target, lib_call(target), a, t_rec->dev, r3);
    }
    if (target != 0x8245f160u && target != 0x8245f5d8u && target != 0x8245ed58u &&
        target != 0x8245ecb8u) return 0;
    if (!cb_record(target, target, a, t_rec->dev, r3)) return 0;
    if (target == 0x8245f160u || target == 0x8245f5d8u) memset(tc_base + t_rec->dev, 0, 40);
    return 1;
}
#endif

static int lib_entry(u32 target, const TcArgs *a, u64 *r3, f64 *f1)
{
    u32 entry = target;
#ifdef XB_QUERY_BUFFER_SPACE
    if (entry == XB_QUERY_BUFFER_SPACE) {
        /* 8255b214 and 8255b254 compare the number of bytes used before
         * and after building a scene. The growable guest ring only counts
         * inline packets. Include the commands held in the host list. */
        u32 dev = (u32)a->r[0], end = rd32(dev + 0x34u);
        u32 free_bytes = end - rd32(dev + 0x30u);
        u32 recorded = t_rec && t_rec->dev == dev ? t_rec->n * (u32)sizeof(CbCall) : 0;
        if (a->r[1]) wr32((u32)a->r[1], RING_BYTES - free_bytes + recorded);
        if (a->r[2]) wr32((u32)a->r[2], free_bytes);
        *r3 = 0;
        return 1;
    }
#endif
    (void)f1;
#ifdef XB_SET_SURFACES
    if (entry == XB_SET_SURFACES) {
        /* 8291dba8 reads {depth, colour[4]} immediately. Record the five
         * bindings independently so stack storage need not survive replay. */
        TcArgs bind = *a;
        u32 block = (u32)a->r[1];
        for (unsigned i = 0; i < 4; ++i) {
            bind.r[1] = i;
            bind.r[2] = rd32(block + 4 + 4 * i);
            if (!lib_entry(XB_SET_RENDER_TARGET, &bind, r3, f1)) return 0;
        }
        bind.r[1] = rd32(block);
        return lib_entry(XB_SET_DEPTH_STENCIL, &bind, r3, f1);
    }
#endif
    target = lib_call(target);
#ifdef XB_D3D_STATES_3529
    if (!target && (query_call_3529(entry) || entry == 0x82464818u || entry == 0x82464490u ||
                    entry == 0x824679c0u)) target = entry;
#endif
    if (target == 0x821e5990) return xb_xact_create(a, r3);
    if (target == 0x82264068) return xb_xaudio2_create(a, r3);
    if (target >= XB_XACT_BASE && target < XB_XACT_BASE + (XB_CLASS_RS << 10)) return xb_xact_call(target, a, r3);
#ifdef XB_RECORD_DEVICE_FLAG
    if (target == 0x82746938u) {
        /* KickOff recycles only this device's packet space. The host replays
         * D3D calls independently of the guest's packet stream. */
        u32 dev = (u32)a->r[0];
        *r3 = rd32(dev + 0x34u) - RING_BYTES;
        wr32(dev + 0x30u, (u32)*r3);
        return 1;
    }
#endif
    old_constants_flush();
#ifdef XB_D3D_STATES_2417
    /* Full Auto 821902b8 hands the last swapped front buffer to PersistDisplay
     * before a title restart. The host frame already owns a copy independent
     * of guest textures. Preserve it without issuing a second Swap or tick. */
    if (!target && entry == 0x82316120u) {
        u32 flag = (u32)a->r[0] + 0x28c1u;
        wr8(flag, (u8)(rd8(flag) | 0x10u));
        port_log("d3d PersistDisplay: retaining front buffer %08x at frame %u\n", (u32)a->r[1], s_frame);
        *r3 = 0;
        return 1;
    }
#endif
#ifdef XB_D3D_STATES_3529
    if (t_replay && entry == CB_DRAW_UP_3529) return entry_old(entry, a, r3);
    if (s_begin_pending && !record_immediate_3529()) {
        begin_flush();
        if (s_begin_live_device) s_fetch_dev = s_begin_live_device, s_begin_live_device = 0;
    }
#else
    if (s_begin_pending) begin_flush();   /* this thread's BeginVertices, before anything of this call changes what it draws with */
#endif
#if defined(XB_D3D_STATES_3529) || defined(XB_DEV_COMMAND_BUFFER)
    if (target == 0x82743a40u && t_rec) return cb_record(entry, target, a, (u32)a->r[0], r3);
#endif
#ifdef XB_D3D_STATES_3529
    if (!t_rec && (target == 0x82143720u || target == 0x821d24b0u)) targets_3529(t_snap ? t_snap : (u32)a->r[0]);
#endif
#if defined(XB_D3D_STATES_2417) && XB_D3D_STATES_2417 == 0x826e4538u
    /* Full Auto retail draw.obj, D3DDevice_DrawIndexedVerticesUP. */
    if (entry == 0x823151f0u) {
        draw_indexed_up(a);
        *r3 = 0;
        return 1;
    }
#endif
    /* EndCommandBuffer calls Reset on the recording device (82743890). Drop its
     * texture pointers here, without disturbing the host bindings of a concurrent run. */
    if (target == 0x82743650u) reset_texture_slots((u32)a->r[0]);
    if (target == 0x82743190 || target == 0x82743650 || target == 0x82743a40) return cb_entry(target, a, r3);
    /* Too Human sets stream 0 and the vertex declaration inline too (829a62cc), into the device fields its SetStreamSource 8274e658 and SetVertexDeclaration
     * 82758b08 store: the device is what holds them, so those calls write the same fields and each of its draws is first given them as calls, made or
     * recorded in order with it (a command buffer runs after the fields have changed) */
    if (entry == 0x8274e658u || entry == 0x82758b08u) th_state_store(entry, a, t_replay);   /* not at a command buffer's run (th_state_store) */
    /* not in a command buffer's run: its draws were given these calls when recorded, and the fields are the recorder's (frame 504 read a header at 0x900) */
    if ((entry == 0x829fcfc0u || entry == 0x829fcbd0u) && !t_replay) th_draw_state((u32)a->r[0]);
    /* Too Human's SetRenderTarget and SetDepthStencilSurface store the surface in the device's slots, +0x3098 + 4 * index and +0x30a8, and the game reads
     * them back itself (an inline GetRenderTarget): with the slots left empty it restored render target 0 to none and Resolve (8275e9e0) had no source.
     * Written when the call is made or recorded, as the library's setter writes them, never at a command buffer's run: the device's fields are the
     * recorder's (until 2026-11-13 they were written only at the run, on the render thread, while the game recorded the next buffer and read them) */
#ifdef XB_DEV_RT_SLOTS   /* xb_game.h: the device's render target slots (Too Human and Soulcalibur IV +0x3098, depth 0x10 past them) */
    if (target == 0x821ca348u && !t_replay) wr32((u32)a->r[0] + XB_DEV_RT_SLOTS + 4u * ((u32)a->r[1] & 3u), (u32)a->r[2]);
    if (target == 0x821ca070u && !t_replay) {
#ifdef XB_DEV_DEPTHCONTROL
        xb_depth_surface((u32)a->r[0], (u32)a->r[1]);
#else
        wr32((u32)a->r[0] + XB_DEV_RT_SLOTS + 0x10u, (u32)a->r[1]);
#endif
    }
#endif
    if (t_rec && cb_record(entry, target, a, (u32)a->r[0], r3)) {
#ifdef XB_D3D_STATES_3529
        if (target == 0x8245f160u || target == 0x8245f5d8u) memset(tc_base + (u32)a->r[0], 0, 40);
#endif
        return 1;
    }
    /* From here the call draws or sets on this thread. A draw's device copy and words: a recorded draw's are taken when it is recorded (CbCall), so the
     * recording thread leaves the drawing thread's alone (until 2026-11-13 it set the host's words at each draw it recorded) */
    /* Mapped DrawVertices entries use the device's fetches, including sampler writes inlined by the title.
     * The original 821d18f0 entry uses the kit's SetTexture and constant setters. */
    if ((target == 0x821d18f0u && entry != target) || target == 0x829fcfc0u || target == 0x829fc210u || target == 0x829fc6f0u)
        draw_entry_state((u32)a->r[0]);
    if (target >= XB_XACT_BASE + (XB_CLASS_RS << 10) && target < XB_XACT_BASE + 0x2000) return xb_state_call(target, a, r3);
    return entry_res(target, a, r3) || entry_draw(target, a, r3) || entry_old(target, a, r3) || xb_state_row_call(entry, a, r3);
}
