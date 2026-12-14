/* Resource bindings, tiling and clears share the device's resource pool. */
#include "xb_d3d_device.h"

static int entry_res(u32 target, const TcArgs *a, u64 *r3)
{
    if (entry_device(target, a, r3)) return 1;
    switch (target) {
#ifdef XB_D3D_HEADERS_2417
    case 0x821d8280: {   /* Release of a kit shader, e.g. Kameo's 820c81a0 and 820c8258 on a level change. */
        XbRes *r = find_res((u32)a->r[0]);
        if (!r || (strcmp(r->kind, "vertex shader") && strcmp(r->kind, "pixel shader"))) return 0;
        u32 refs = rd32(r->guest + 4);
        if (refs) wr32(r->guest + 4, --refs);
        if (!refs && res_free_on() && !r->dying) res_defer(r, 0, 0);
        *r3 = refs;
        return 1;
    }
    case 0x8213eca8: {   /* Resource destruction after the guest's last reference and binding. */
        XbRes *r = find_res((u32)a->r[0]);
        if (!r || strcmp(r->kind, "render target")) return 0;   /* entry_old handles guest allocations */
        if (res_free_on() && !r->dying) res_defer(r, 0, 0);
        *r3 = 0;
        return 1;
    }
#endif
    case 0x821d73f8: {   /* create a vertex buffer (length, usage): first stop, 820a52a0 under 8209f058, length 0x70. The library makes a 0x20 header and physical memory
                          * for the data and writes the header's type, the reference count, the fetch address and the length. The same fields here, as the game holds
                          * the header; the data stays in guest memory, and a draw reads it */
        u32 h = make_res("vertex buffer", a, target), len = (u32)a->r[0];
        wr32(h, (u32)a->r[1] & 4 ? 0x00300001u : 0x00100001u);
        wr32(h + 4, 1);
        wr32(h + 20, 0xFFFF0000u);
        wr32(h + 24, kit_get(len) | 3u);   /* from the pool, at least 64-byte aligned (the fetch needs words); given back with the header (res_drain) */
        wr32(h + 28, (len & 0x03FFFFFCu) | 0x10000002u);
        *r3 = h;
        return 1;
    }
    case 0x821d8300:     /* lock a vertex buffer (header, offset, size, flags): first stop, 820a52e0 under 82093230, which stores the result and copies its vertices there. The
                          * body waits for the GPU and hands back the fetch address; it never reads the offset. Nothing else uses the data until a draw. Too Human's
                          * 82744928 is the same: it waits through 82744270 and returns the data at +0x18, which 82c373c8 fills (answering 0 made that copy fault) */
        *r3 = rd32((u32)a->r[0] + 24) & ~3u;
        return 1;
    case 0x821d74c0:     /* unlock (header): 820a5320, right after that copy. The body hands the block back to the GPU */
        return state_only(target, a, r3, "unlock a vertex buffer");
    case 0x821c9428:     /* SetStreamSource(device, stream, vertex buffer, offset, stride, ...): first stop, 820935e0 under 82092cd0, stream 0 with no buffer. The body writes the
                          * stream's fetch constant from the buffer's header (a null buffer leaves it). Kept for the draw that reads it */
        if ((u32)a->r[1] >= 16) xb_stop("d3d_stream", "a stream past the 16 the library has", (u32)a->r[1]);
        s_stream[(u32)a->r[1]].buffer = (u32)a->r[2];
        s_stream[(u32)a->r[1]].offset = (u32)a->r[3];
        s_stream[(u32)a->r[1]].stride = (u32)a->r[4];
        *r3 = 0;
        return 1;
    case 0x8274e778: {   /* GetStreamSource(device, stream, offset *, stride *): Too Human, first stop 82c373c8, stream 0. The body returns the buffer at device
                          * +0x30ac + 4 * stream after its AddRef (827446d8), the fetch constant's address less the buffer's as the offset, and 4 times the byte at
                          * +0x30f0 + stream as the stride. What SetStreamSource kept; the count at the header's +4 as the AddRef (kept.json) adds, since the game's
                          * Release runs translated */
        /* The device's fields, as the body reads them (th_state_store keeps them at each SetStreamSource made or recorded). Until 2026-11-13 the kit's
         * own copy, which is the drawing thread's and changes at a command buffer's run on the render thread */
        u32 s = (u32)a->r[1], dev = (u32)a->r[0], b, data, off = 0;
        if (s >= 16) xb_stop("d3d_stream", "a stream past the 16 the library has", s);
        b = dev ? rd32(dev + 0x30acu + 4u * s) : s_stream[s].buffer;
        if (b && dev) data = rd32(b + 0x18u), off = rd32(dev + 8u * (0xefu - s)) - ((((data >> 20) & 0xfffu) + 0x200u) & 0x1000u) - (data & 0x1fffffffu);
        else if (!dev) off = s_stream[s].offset;
        if (b) wr32(b + 4, rd32(b + 4) + 1);
        wr32((u32)a->r[2], off);
        wr32((u32)a->r[3], dev ? rd8(dev + 0x30f0u + s) * 4u : s_stream[s].stride);
        *r3 = b;
        return 1;
    }
    case 0x826ef0a8: {   /* XDK 11164 Surface::LockRect passes texture, face, slice, mip, result and subrect.
                          * D3DX generates the mip chain by locking adjacent levels at the same time. */
        XbRes *r = find_res((u32)a->r[0]);
        u32 level = (u32)a->r[3], lk = (u32)a->r[4], rect = (u32)a->r[5];
        u32 w, ht, bytes, pitch = 0, from = 0, i, levels;
        u32 total = 0;
        if (!r || strcmp(r->kind, "texture")) xb_stop("d3d_texture", "unknown texture lock", (u32)a->r[0]);
        w = r->arg[0], ht = r->arg[1], levels = r->arg[3], bytes = texel_bytes(r->arg[5]);
        if ((u32)a->r[1] || (u32)a->r[2] || level >= levels || levels > 15 || !w || !ht || w > 8192 || ht > 8192)
            xb_stop("d3d_texture", "invalid 2D mip lock", level);
        for (i = 0; i < levels; ++i) {
            if (i == level) {
                from = total;
                pitch = w * bytes;
                if (rect) {
                    u32 x = rd32(rect), y = rd32(rect + 4);
                    if (x >= w || y >= ht) xb_stop("d3d_texture", "lock outside mip", rect);
                    from += y * pitch + x * bytes;
                }
            }
            total += w * ht * bytes;
            if (w > 1) w >>= 1;
            if (ht > 1) ht >>= 1;
        }
        if (!r->data) {
            r->pitch = r->arg[0] * bytes;
            r->data = xb_alloc(total);
        }
        /* Match 826e8868. Guest unlock decrements this count independently of AddRef. */
        do {
            tc_lwarx(r->guest, 0);
            tc_stwcx(r->guest, (u32)tc_resv(r->guest) + 0x100u);
        } while (!tc_resv_ok(r->guest));
        tc_lwsync(0, 0);
        wr32(lk, pitch);
        wr32(lk + 4, r->data + from);
        if (!level) r->dirty = 1;
        *r3 = 0;
        return 1;
    }
    case 0x821cbf30: {   /* LockRect(texture, level, D3DLOCKED_RECT *, rect, flags): first stop, 820a1aa8 under 82092cd0, level 0 and no rect, into the game's object +0x40: pitch,
                          * then the data, which the caller fills (here w * h * 2 bytes of zero). See texture_upload for the rows */
        XbRes *r = find_res((u32)a->r[0]);
        u32 lk = (u32)a->r[2];
        if (!r) xb_stop("d3d_resources", "a lock of a texture the port did not make", (u32)a->r[0]);
        u32 rect = (u32)a->r[3], from = 0;   /* a part (left, top, right, bottom): 820a1aa8 under 820a5ae0. The unlock uploads the whole level */
        if ((u32)a->r[1]) xb_stop("d3d_texture", "a lock of a lower level", (u32)a->r[1]);
        if (!r->data) {
            r->pitch = r->arg[0] * texel_bytes(r->arg[5]);
            r->data = xb_alloc(r->pitch * r->arg[1]);
        }
        if (rect) from = rd32(rect + 4) * r->pitch + rd32(rect) * texel_bytes(r->arg[5]);
        wr32(lk, r->pitch);
        wr32(lk + 4, r->data + from);
        *r3 = 0;
        return 1;
    }
    case 0x821ca488: {   /* Unlock(texture, level): 820a1ae8, the pair of 821cbf30 */
        XbRes *r = find_res((u32)a->r[0]);
        if (r) r->dirty = 1;
        *r3 = 0;
        return 1;
    }
    case 0x821cc008: {   /* GetLevelDesc(texture, level, D3DSURFACE_DESC *): first stop, 820a1a00 right after creating a texture (r3 the result, level 0, the game's object
                          * +0x1c). The body (821cb000) writes format, type, four zero words, width and height; it rebuilds the format from the texture's fetch
                          * constant, the arguments the game created it with here */
        XbRes *t = find_res((u32)a->r[0]);
        u32 d = (u32)a->r[2];
        if (!t) xb_stop("d3d_resources", "a description of a texture the port did not make", (u32)a->r[0]);
        wr32(d, t->arg[5]);
        wr32(d + 4, 3);
        wr32(d + 8, 0);
        wr32(d + 12, 0);
        wr32(d + 16, 0);
        wr32(d + 20, 0);
        wr32(d + 24, t->arg[0]);
        wr32(d + 28, t->arg[1]);
        *r3 = 0;
        return 1;
    }
    case 0x821cc0c8:     /* create a 2D texture (width, height, 1, 1, 0, format 0x28280106, 0, 3): first stop, 82093cf0 at 82093ff0 and again
                          * at 82094020 with 0x28280186 as the format; width and height are the mode record's (1280x720) and the
                          * result is stored in the start-up object (+252, +256) for later calls. The result is a guest header; the
                          * host texture is made when a later call uses it */
        *r3 = make_res("texture", a, target);
#ifdef XB_DEV_TEXTURE_SLOTS
        {   /* Guest GetLevelDesc (826ee8e8) reconstructs D3DFORMAT from the fetch header.
             * The host owns the storage. Keep address bits clear and describe a 2D texture. */
            u32 h = (u32)*r3, f = (u32)a->r[5], w = (u32)a->r[0], ht = (u32)a->r[1];
            wr32(h, 3);
            wr32(h + 4, 1);
            wr32(h + 0x1c, 2u | ((f >> 7) & 0x3fcu) | ((f & 0x100u) << 23) | (((w + 31) >> 5) << 22));
            wr32(h + 0x20, f & 255u);
            wr32(h + 0x24, (w - 1) | ((ht - 1) << 13));
            wr32(h + 0x28, (f >> 17) & 0x1fffu);
            wr32(h + 0x2c, ((u32)a->r[3] - 1u) << 6);
            wr32(h + 0x30, 1u << 9);
        }
#endif
        return 1;
    case 0x821cc1e8:     /* create a render target (width, height, format, multisample, D3DSURFACE_PARAMETERS * (zero words)): three
                          * calls in 82093cf0 (82094140, 8209417c, 820941a4), the first two with a height rounded up to the 80-row
                          * tile and 0x18280186 / 0x2d200196 as formats, the third at the mode record's size; each result is stored in
                          * the start-up object (+260, +264, +268). The tile rounding is the original's tiling bookkeeping; the host
                          * target is the window's size and the game's size is only what it believes */
        *r3 = make_res("render target", a, target);
#ifdef XB_D3D_HEADERS_2417
        /* Kameo's 82308df0 creates a surface per pass, unbinds it, then calls
         * 820d3250. Its Release tests the low byte for the final reference
         * before calling the destructor. Starting at zero underflows it. */
        wr32((u32)*r3, rd32((u32)*r3) | 1u);
#endif
        return 1;
    case 0x821cd9a0: {   /* create a vertex shader from a compiled container (pFunction twice: the compiler passed it in both r3 and r4):
                          * first stop, 820937b8 (called from 820a6610, from 82093cf0) with 0x8201b9c0, a container with the magic
                          * 102a1101 whose word at +0x30 is fffe0300, the D3D shader version token of vs_3_0. 8 such containers and 16 with
                          * the magic 102a1100 are in the image. The host shader is made from the offline conversion of the container
                          * when a draw uses it; the result is a guest header the game stores */
        u32 f = (u32)a->r[0];
        D3D_LOG("d3d vertex shader container %08x magic %08x size %x\n", f, rd32(f), rd32(f + 4));
        *r3 = make_res("vertex shader", a, target);
        made_from_container((u32)*r3, f);   /* read at run time: keyed by its bytes (xb_d3d_th.h) */
        return 1;
    }
    case 0x821ca348: {   /* SetRenderTarget(device, index, surface): first stop, 82093970 (from 82093cf0) at 82093994 with index 0 and the
                          * header the first render-target create returned (stored in the start-up object +260). The host binds the
                          * render target made for that header when a draw needs one */
        u32 idx = (u32)a->r[1] & 3, surf = (u32)a->r[2];
        XbRes *r = find_res(surf);
        s_target[idx] = surf;
        if (!surf && idx == 0) {   /* a diagnostic: Too Human resolves render target 0 at frame 635 with none bound */
            static int said;
            if (said++ < 20) port_log("d3d SetRenderTarget 0 := none on host thread %lu\n", GetCurrentThreadId());
        }
        D3D_LOG("d3d SetRenderTarget %u := %08x (%s)\n", idx, surf, r ? r->kind : "not a made resource");
        /* replayed, the header as it was when the call was recorded (cb_record keeps its type and size in r6 and r7, marked in r5): Too Human's
         * main thread describes a header again for its next frame's 320x180 pass while the render thread still runs this frame's buffer, and the
         * final copy and the interface went into a 320x180 surface, a corner of the frame (MAGNUS, 2026-11-06) */
        if (surf && !r) {
            int recorded = t_replay && (u32)a->r[5] == CB_RT_MARK;
            u32 w = (u32)a->r[6], h = (u32)a->r[7] & 0xffff;
            u32 type = recorded ? (u32)a->r[7] >> 16 : header_decode(surf, &w, &h);
            u32 ci = recorded ? (u32)a->r[4] : rd32(surf + 0x1c);
            u32 si = recorded ? (u32)a->s[7] : rd32(surf + 0x18);
            XbHostTex *host = host_tex_as(surf, 0, type, w, h);
            if (xb_edram_on()) host = edram_bind(surf, host, ci, si, h);
#ifndef XB_D3D_HEADERS_2417
            else host = colour_view(idx, host, type, ci, si, w, h);
#endif
            s_target_host[idx] = host;
        } else {
#ifndef XB_D3D_HEADERS_2417
            if (r) s_colour_view[idx].host = NULL;
#endif
            s_target_host[idx] = surf ? host_tex(surf, 0) : NULL;
        }
        xb_gpu_bind_target(idx, s_target_host[idx]);
        th_target_bias(idx, surf, !surf ? 0 : t_replay && (u32)a->r[5] == CB_RT_MARK ? (u32)a->r[4] : rd32(surf + 0x1c));   /* as recorded, on a replay */
#ifdef XB_D3D_HEADERS_2417
        /* Our 2417 surface header keeps only the bias in RB_COLOR_INFO. CreateRenderTarget's
         * k_8_8_8_8 format (6) identifies a UNORM colour target (0) even on a float host surface. */
        if (r && (r->arg[2] & 63u) == 6u) xb_gpu_target_format(idx, 0);
#endif
        *r3 = 0;
        return 1;
    }
    case 0x821ca070: {   /* SetDepthStencilSurface(device, surface): first stop, 82093970 at 820939a0 right after SetRenderTarget, with the
                          * header the second render-target create returned (the start-up object +264) */
        XbRes *r = find_res(s_depth = (u32)a->r[1]);
        D3D_LOG("d3d SetDepthStencilSurface := %08x (%s)\n", s_depth, r ? r->kind : "not a made resource");
        xb_gpu_bind_depth(s_depth ? host_tex(s_depth, 1) : 0);
        *r3 = 0;
        return 1;
    }
    case 0x821d0708: {   /* EndTiling, resolve and clear for a tiled target (device, flags, source rect, destination texture, colour block, ...): 82093a98 at 82093b74 when the mode record
                          * says more than one tile, the other path being plain Resolve to the same texture (the object +256). The body ends in a tail call of 821d24b0
                          * with these. Flags as in Resolve: 0x100 clears the target, 0x200 its depth and stencil. The copy is what the frame's last draw samples */
        u32 fl = (u32)a->r[1], dst = (u32)a->r[3], col = (u32)a->r[4];
        float rgba[4] = {0, 0, 0, 0};
        unsigned i;
        if ((u32)a->r[2] || (fl & ~0x300u)) xb_stop("d3d_resolve", "a tiled resolve with a part or flags the host has no case for", fl);
        if (edram_diag())
            edram_diag_n++, port_log("diag edram frame %u end tiling flags %x: target %08x -> %08x, colour block %08x; called from %08x %08x %08x%s\n", s_frame, fl,
                                     s_target[0], dst, col, lib_up(0), lib_up(1), lib_up(2), t_replay ? " (as recorded)" : "");
        resolve_sig('E', fl, s_target[0], dst);
        if (dst && s_target[0]) xb_edram_sync_host(s_target_host[0]);
        if (dst) {
            if (s_target_host[0]) {
                resolve_colour(s_target_host[0], dst, 0, XB_RESOLVE_TILED, NULL);
            } else {
                xb_fcap_resolve_skip("no render target bound", dst);
            }
        }
        if (col)
            for (i = 0; i < 4; i++) {
                u32 w = rd32(col + 4 * i);
                memcpy(&rgba[i], &w, 4);
            }
        if (fl & 0x100) clear_surface_value(s_target[0], rgba), xb_gpu_clear(0x10, rgba, 0, 0);
        if (fl & 0x200) xb_gpu_clear(0x300, rgba, (float)a->f[0], (u32)a->r[5]);
        if (fl & 0x300) clear_diag("end tiling", fl, s_target[0], col, rgba, (float)a->f[0], (u32)a->r[5]);
        *r3 = 0;
        return 1;
    }
    /* BeginTiling and its clear (r4 flags, r5 a count of 16-byte tile rects at r6, a colour block at r7, z in f1). First stop: 82093970 at 82093a54 with r4 0, r5 2, r6 0x8236d368,
     * colour words all zero, z 1.0, the start-up clear. Flags: colour is 0xF0, depth and stencil 0x300 */
    case 0x821d00a8: {
        u32 col = (u32)a->r[4], c[4];
        int i;
        for (i = 0; i < 4; i++) c[i] = col ? rd32(col + 4 * i) : 0;
        D3D_LOG("d3d clear %08x: r4 %x r5 %x r6 %x r7 %x (words %08x %08x %08x %08x) r8 %x, f1 %g\n", target, (u32)a->r[1], (u32)a->r[2],
                 (u32)a->r[3], col, c[0], c[1], c[2], c[3], (u32)a->r[5], a->f[0]);
        {
            u32 fl = (u32)a->r[1];
            float rgba[4] = {0, 0, 0, 0};
            if (fl & 0xF0) {
                if (!col) xb_stop("d3d_clear", "a colour clear with no colour block", fl);
                for (i = 0; i < 4; i++) memcpy(&rgba[i], &c[i], 4);
            }
            if (fl & 0x3F0) xb_gpu_clear(fl & 0x3F0, rgba, (float)a->f[0], (u32)a->r[5]);
        }
        *r3 = 0;
        return 1;
    }
    case 0x82761f00: {   /* Too Human's BeginTiling(device, flags, count, rects, colour vector *, z in f1, stencil): first stop 8296a520 with flags 1, 2 tiles, right
                          * after its Clear of the same target. Flag 1 skips the first tile's clear (the body then only keeps the colour at +0x33a0 for the later
                          * tiles); without it the body clears through 82765bc0 with flags 0x3f. The host has no tiles, so only that clear is done */
        u32 fl = (u32)a->r[1], col = (u32)a->r[4];
        float rgba[4] = {0, 0, 0, 0};
        int i;
        if (fl & ~7u) xb_stop("d3d_clear", "BeginTiling flags the host has no case for", fl);
        if (!(fl & 1)) {
            for (i = 0; col && i < 4; i++) {
                u32 w = rd32(col + 4 * i);
                memcpy(&rgba[i], &w, 4);
            }
            xb_gpu_clear((col ? 0x10 : 0) | 0x300, rgba, (float)a->f[0], (u32)a->r[5]);
        }
        D3D_LOG("d3d BeginTiling flags %x, %u tiles: %s\n", fl, (u32)a->r[2], fl & 1 ? "the first tile keeps the Clear before it" : "cleared");
        *r3 = 0;
        return 1;
    }
    /* (device, sampler, value): first stops, 82093a98 at 82093bc0 and 82093bd0 with sampler 0 and value 0. The library body indexes its
     * per-sampler state by 24 bytes * (48 + sampler) from the device and merges the value into a bit field there: one setter per
     * sampler state, two different fields (shifts 22 and 21). The library's rows at 824b0dc0 name them: states 20 and 16 */
    case 0x821ccea0:     /* SetVertexShaderConstantF(device, first, floats, count): the library stores it at device + 16 * (120 + first) */
    case 0x821ccf78: {   /* SetPixelShaderConstantF, the same at 16 * (376 + first), 256 further: first stop, 820938d0 under 8209e9c0, c1, one float4 */
        u32 first = (u32)a->r[1], count = (u32)a->r[3], k;
        float v[256 * 4];
        if (first + count > 256) xb_stop("d3d_state", "shader constants past the 256", first << 16 | count);
        for (k = 0; k < count * 4; k++) {
            u32 w = rd32((u32)a->r[2] + k * 4);
            memcpy(&v[k], &w, 4);
            if (!t_replay)   /* replayed, they are in the draws' copies already (cb_record), and the device is the recorder's */
                wr32((u32)a->r[0] + 16u * ((target == 0x821ccf78 ? 376u : 120u) + first) + k * 4, w);   /* where the library keeps them, which Too Human's draws read (constants_from_device) */
        }
        D3D_LOG("d3d constants %s c%u: %g %g %g %g\n", target == 0x821ccf78 ? "pixel" : "vertex", first, v[0], v[1], v[2], v[3]);
        if (target == 0x821ccea0 && first <= 12 && first + count > 12 && v[4 * (12 - first)] != v[4 * (12 - first)]) {   /* a NaN view-projection: who set it (XB_NAN_WHO) */
            static int said_nan;
            if (getenv("XB_NAN_WHO") && said_nan++ < 6) {
                u32 sp = a->sp[0], src = (u32)a->r[2] + 16u * (12 - first), d;
                char chain[200];
                int at = 0;
                for (d = 0; d < 10 && sp && guest_readable(sp, 4); d++) {   /* the guest back chain: [sp] the caller's r1, its saved LR 8 below that */
                    u32 up = rd32(sp);
                    if (!up || !guest_readable(up - 8, 4)) break;
                    at += sprintf_s(chain + at, sizeof chain - at, " %08x", rd32(up - 8));
                    sp = up;
                }
                port_log("d3d NaN c12 from %08x (count %u, first %u, thread sp %08x), saved LRs up the guest stack:%s; the 64 bytes before the matrix:", src, count, first, a->sp[0], chain);
                for (d = 0; d < 16 && guest_readable(src - 64, 64); d++) port_log(" %08x", rd32(src - 64 + 4 * d));
                port_log("\n");
            }
        }
        xb_gpu_set_constants(target == 0x821ccf78, first, count, v);
        *r3 = 0;
        return 1;
    }
    case 0x821c88b8:
        xb_ss_set((u32)a->r[1], 5, (u32)a->r[2]);
        *r3 = 0;
        return 1;
    case 0x821c8a60:
        xb_ss_set((u32)a->r[1], 4, (u32)a->r[2]);
        *r3 = 0;
        return 1;
    case 0x821cc448: {   /* SetTexture(device, sampler, texture): first stop, 82093a98 at 82093bd8 right after the sampler states, sampler 0 and
                          * the header the second texture create returned (the start-up object +256) */
        u32 smp = (u32)a->r[1] & 15, t = (u32)a->r[2];
        XbRes *r = find_res(t);
        s_texture[smp] = t;
        D3D_LOG("d3d SetTexture %u := %08x (%s)\n", smp, t, r ? r->kind : t ? "not a made resource" : "none");
        *r3 = 0;
        return 1;
    }
    }
    return 0;
}
