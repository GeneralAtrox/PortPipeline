/* Draw nverts vertices of nattr float4 attributes each (the vertex shader's inputs, in its fetch order). prim is the platform's
 * primitive type: 4 triangle list, 6 triangle strip, 8 rectangle list (three vertices, the fourth derived by the geometry shader). */
/* The game's blend states as the host's, made once for each combination. The numbers are the rows of 824b0900 and what the game passes: render states 60 enable, 64 separate alpha,
 * 72/76/80 source, destination, operation, 84/88/92 the same for alpha; blend 0 zero, 1 one, 4 source colour, 5 its inverse, 6 source alpha, 7 its inverse, 8 destination
 * colour, 9 its inverse, 10 destination alpha, 11 its inverse, 12 the constant colour (render state 68, the blend factor), 13 its inverse, 14 the
 * constant's alpha, 15 its inverse. Direct3D 11 has one factor colour for both: blend_factor gives it (a, a, a, a) when the colour factors take
 * the constant's alpha. Too Human: 14, first on A at Start Campaign (MAGNUS mn12a, vertical blank 1306) */
static D3D11_BLEND host_blend(u32 v)
{
    switch (v) {
    case 12: case 14: return D3D11_BLEND_BLEND_FACTOR;
    case 13: case 15: return D3D11_BLEND_INV_BLEND_FACTOR;
    case 0: return D3D11_BLEND_ZERO;
    case 1: return D3D11_BLEND_ONE;
    case 4: return D3D11_BLEND_SRC_COLOR;
    case 5: return D3D11_BLEND_INV_SRC_COLOR;
    case 6: return D3D11_BLEND_SRC_ALPHA;
    case 7: return D3D11_BLEND_INV_SRC_ALPHA;
    case 8: return D3D11_BLEND_DEST_COLOR;
    case 9: return D3D11_BLEND_INV_DEST_COLOR;
    case 10: return D3D11_BLEND_DEST_ALPHA;
    case 11: return D3D11_BLEND_INV_DEST_ALPHA;
    case 16: return D3D11_BLEND_SRC_ALPHA_SAT;
    }
    xb_stop("d3d_state", "a blend factor the host has no case for", v);
    return D3D11_BLEND_ONE;
}
static D3D11_BLEND_OP host_blend_op(u32 op)
{
    switch (op) {
    case 0: return D3D11_BLEND_OP_ADD;
    case 1: return D3D11_BLEND_OP_SUBTRACT;
    case 4: return D3D11_BLEND_OP_REV_SUBTRACT;
    }
    xb_stop("d3d_state", "a blend operation the host has no case for", op);
    return D3D11_BLEND_OP_ADD;
}

/* XB_DEPTH=1: the blend state of a draw with no pixel shader, every colour write masked. Direct3D 11 leaves a target's colour undefined
 * under a draw with no pixel shader. With these drawn unmasked, 3 of 31 depth-on title frames on MAGNUS had a white rectangle at the bottom
 * left; masked (and skipped when z is off), none of 31 (2026-11-07) */
static ID3D11BlendState *no_colour_blend(void)
{
    static ID3D11BlendState *b;
    if (!b) {
        D3D11_BLEND_DESC d;
        memset(&d, 0, sizeof d);
        d.RenderTarget[0].SrcBlend = d.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
        d.RenderTarget[0].DestBlend = d.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ZERO;
        d.RenderTarget[0].BlendOp = d.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
        d.RenderTarget[0].RenderTargetWriteMask = 0;
        ID3D11Device_CreateBlendState(s_dev, &d, &b);
    }
    return b;
}

/* XB_DEPTH=1: the game's depth states as a host depth-stencil state, one per key. Render state 40 is z enable, 44 the comparison in the hardware's
 * order (never, less, equal, less-equal, greater, not equal, greater-equal, always; the Direct3D 11 order plus one) and 48 z write: the library's
 * rows give them the defaults 1, 3 (less-equal) and 1, and their setters are the three before cull mode (52, 56) and blend enable (60). Off:
 * depth stays off for every draw, as before */
/* The draw's depth-control word, the device's (XB_DEV_DEPTHCONTROL) at its entry or as its command buffer recorded it: the game's inline code writes
 * z enable, write and comparison there with no state call (its depth-only pre-pass turns z and write on for draws whose render states say z off;
 * read from the states alone, the 311 pre-pass draws of the menu's frame were left and its colour draws had no depth test, 2026-11-13).
 * On by default again since 2026-11-14; XB_DEPTH_WORD=0 turns it off and reads render states 40, 44 and 48 instead. It was off from 2026-11-13
 * (go-live of x360-th-menu-gfx), when with the word (and the words below) on the title's hall drew as corrupted, skewed planes at title frame 600
 * (.work\menu-gfx sheets golive_title600b.png, golive_menu.png). With the upside-down depth range's z = w - z (XB_ZFLIP_VS) and the fog pass no
 * longer given a white colour copy as its depth (XB_ZVIEW_COLOUR), the words-on title and menu draw right on MAGNUS (2026-11-14,
 * .work_pic\zv\sheet_zv.png: title 250/320/600 and menu 481 drawn, the tree, hall and Norn, no green squares, and 6 of 6 title runs at vblank 280
 * with no pale-blue frame). The word is kept and recorded in frame captures (xb_gpu_depth_word, s_dc) whatever the switch says */
static __declspec(thread) u32 s_dc;   /* each thread's: set and read by the thread that draws (xb_d3d.c draw_entry_state) */
static __declspec(thread) int s_dc_known;
void xb_gpu_depth_word(u32 word) { s_dc = word, s_dc_known = 1; }

/* The draw's colour mask, colour control and mode control words, taken the same way (xb_game.h XB_DEV_COLORMASK): the game clears target 0's
 * colour mask for its depth-only pass, turns alpha test on per material and sets the cull mode per material inline. They stand in for render
 * states 212..224 (per-target write masks), 96 and 104 (alpha test) and 56 (cull; XB_CULL_WORD=0 reads state 56, on since 2026-12-09). On by default again since 2026-11-14, on the
 * same evidence as the depth word above (off 2026-11-13 to 2026-11-14 for the title corruption): XB_DEV_WORDS=0 turns them off and reads the states. The words are still kept and recorded in frame captures (colour_mask_word, colour_control_word, mode_control_word). The menu's
 * 57 gold-ring draws (fc0dd8c1/f9c3df8d) have mask ffff, alpha test off and no culling in the words too: the words don't make its cyan hexagons */
static __declspec(thread) u32 s_dw[3];
static __declspec(thread) int s_dw_known;
void xb_gpu_dev_words(u32 colour_mask, u32 colour_control, u32 mode_control) { s_dw[0] = colour_mask, s_dw[1] = colour_control, s_dw[2] = mode_control, s_dw_known = 1; }

static int dev_words_on(void)
{
    static int on = -1;
    if (on < 0) { const char *e = getenv("XB_DEV_WORDS"); on = !(e && e[0] == '0'); }   /* on unless "0" (2026-11-14) */
    return on && s_dw_known;
}

static int depth_word_on(void)
{
    static int on = -1;
    if (on < 0) { const char *e = getenv("XB_DEPTH_WORD"); on = !(e && e[0] == '0'); }   /* on unless "0" (2026-11-14) */
    return on && s_dc_known;
}

/* The depth the console stores for a viewport whose range is upside down (Too Human's 1..0): 1 - z/w. The host refuses that viewport and gets 0..1
 * (xb_gpu.c bind_targets), where it stores z/w: near 0, far 1, the console's order reversed, while the word's comparison (greater-equal), the clear
 * (0, the console's far) and an exported depth are the console's. So with the word on the depth buffer kept the farthest surface: the menu's pre-pass
 * (records 32-342, 2026-11-13 ring2) left the farthest layer, every nearer colour draw failed greater-equal against it (the stone dish 447 changed
 * no pixel of the top corners), and only what was farthest showed: the title's flat sky-lit quads (fdaa05a7/f40146ca, white) as squares.
 * On: the converted vertex shader writes z = w - z for such a viewport (xb_vte.w, shader_convert.py), so the host stores the console's value and the
 * comparison, clear and exported depth stay as the console has them. Only with the depth word on: without it the comparison is mirrored instead
 * (depth_for_draw). XB_ZFLIP_VS=0 turns it off */
static int zflip_vs_on(void)
{
    static int on = -1;
    if (on < 0) { const char *e = getenv("XB_ZFLIP_VS"); on = !(e && e[0] == '0'); }
    return on && depth_word_on() && s_vp.zmin > s_vp.zmax;
}

/* Early rejection only needs the two enables. Build/lookup the full
 * depth-stencil state once, when binding the draw. */
static int depth_test_active(void)
{
    return depth_word_on() ? (s_dc & 3u) != 0 : xb_rs(40) || xb_rs(108);
}

static int s_zwrite;   /* the draw depth_for_draw last chose for writes depth (XbHostTex zstamp, zconv) */
static ID3D11DepthStencilState *depth_for_draw(void)
{
    /* The depth test (render states 40 ZENABLE, 44 ZFUNC, 48 ZWRITEENABLE) and the stencil test (108 STENCILENABLE, 112 TWOSIDEDSTENCILMODE,
     * 116..128 the front faces' fail, z-fail and pass operations and comparison, 136 STENCILMASK, 140 STENCILWRITEMASK, 144..156 the same four for
     * the back faces; 132 the reference, set with the state at the draw). The hardware's operations (keep 0, zero 1, replace 2, increment and clamp
     * 3, decrement and clamp 4, invert 5, increment 6, decrement 7) and comparisons (never 0 .. always 7) are the host's, one lower. Before
     * 2026-11-13 the kit had no stencil: the menu's 311 draws a frame with no pixel shader and z off (stencil writes) were left as changing nothing.
     * The front-face states go to the host's front faces, which raster_for_draw sets from the same cull mode the hardware reads */
    static struct { unsigned long long key; ID3D11DepthStencilState *st; } cache[256];
    static unsigned used;
    static const char *const name[8] = {"never", "less", "equal", "less-equal", "greater", "not equal", "greater-equal", "always"};
    static const unsigned char mirror[8] = {0, 4, 2, 6, 1, 5, 3, 7};
    static int flip = -1;
    unsigned long long key = 0;
    unsigned func = 0, z, st, i, front = 0, back = 0;
    s_zwrite = 0;
    if (!xb_depth_on()) return s_depth_off;
    z = depth_word_on() ? (s_dc >> 1 & 1u) : xb_rs(40) != 0;
    st = depth_word_on() ? (s_dc & 1u) : xb_rs(108) != 0;
    if (!z && !st) return s_depth_off;
    if (z) {
        if (!depth_word_on() && xb_rs(44) > 7) xb_stop("d3d_state", "a z comparison past the hardware's eight", xb_rs(44));
        /* A viewport with its depth range upside down (Too Human sets 1..0 and clears depth to 0): the comparison mirrored (less-equal tests as
         * greater-equal). Unmirrored, every depth-tested draw of the title (z on, write off, less-equal; nothing in the frame writes depth) failed
         * against the clear's 0 and frames went dark where they drew; mirrored, the same moments match XB_DEPTH=0 (MAGNUS, 2026-11-07). How the
         * console passes them is not traced: the library's setter (8274c938) puts the value in its depth-control word unchanged. XB_DEPTH_FLIP=0
         * keeps the comparison as the state says, for a check */
        if (flip < 0) { const char *e = getenv("XB_DEPTH_FLIP"); flip = !(e && e[0] == '0'); }
        func = depth_word_on() ? (s_dc >> 4 & 7u) : xb_rs(44);
        /* The word holds the comparison the console tests with: the game writes greater-equal (6) there for its 1..0 range itself, so it is not
         * mirrored (mirroring render state 44 stood in for the word: the title's draws said less-equal there and greater-equal in the word) */
        if (flip && s_vp.zmin > s_vp.zmax && !depth_word_on()) {
            static int said;
            if (!said++) port_log("d3d viewport depth range %g..%g, upside down: z comparisons mirrored (%u tests as %u)\n", (double)s_vp.zmin, (double)s_vp.zmax, func, mirror[func]);
            func = mirror[func];
        }
        s_zwrite = (depth_word_on() ? (s_dc & 4u) : xb_rs(48)) != 0;
        key = 1ull | (unsigned long long)func << 1 | ((depth_word_on() ? (s_dc & 4u) : xb_rs(48)) ? 16ull : 0ull);
    }
    if (st) {
        /* Each is a 3-bit field of RB_DEPTHCONTROL, and the library's setters insert the value's low 3 bits (Full Auto's 82137ec8, rlwimi into bits 23..25):
         * a value past 7 is what its low bits say there (Full Auto sets the back faces' fail to 0xc, 4 on the console). Logged once */
        static int said;
        u32 o = xb_rs(116) | xb_rs(120) | xb_rs(124) | xb_rs(128) | xb_rs(144) | xb_rs(148) | xb_rs(152) | xb_rs(156);
        if (o > 7 && !said++) port_log("d3d stencil operation or comparison past 7 (states 116..156: %x %x %x %x | %x %x %x %x): its low 3 bits taken, as RB_DEPTHCONTROL holds it\n",
                                       xb_rs(116), xb_rs(120), xb_rs(124), xb_rs(128), xb_rs(144), xb_rs(148), xb_rs(152), xb_rs(156));
        front = (xb_rs(116) & 7u) | (xb_rs(120) & 7u) << 3 | (xb_rs(124) & 7u) << 6 | (xb_rs(128) & 7u) << 9;
        back = xb_rs(112) ? ((xb_rs(144) & 7u) | (xb_rs(148) & 7u) << 3 | (xb_rs(152) & 7u) << 6 | (xb_rs(156) & 7u) << 9) : front;
        key |= 32ull | (unsigned long long)(xb_rs(136) & 255u) << 6 | (unsigned long long)(xb_rs(140) & 255u) << 14
             | (unsigned long long)front << 22 | (unsigned long long)back << 34;
    }
    for (i = 0; i < used; i++)
        if (cache[i].key == key) return cache[i].st;
    {
        D3D11_DEPTH_STENCIL_DESC ds;
        ID3D11DepthStencilState *made = 0;
        memset(&ds, 0, sizeof ds);
        ds.DepthEnable = z ? TRUE : FALSE;
        ds.DepthWriteMask = (key & 16ull) ? D3D11_DEPTH_WRITE_MASK_ALL : D3D11_DEPTH_WRITE_MASK_ZERO;
        ds.DepthFunc = z ? (D3D11_COMPARISON_FUNC)(func + 1) : D3D11_COMPARISON_ALWAYS;
        if (st) {
            ds.StencilEnable = TRUE;
            ds.StencilReadMask = (UINT8)(key >> 6);
            ds.StencilWriteMask = (UINT8)(key >> 14);
            ds.FrontFace.StencilFailOp = (D3D11_STENCIL_OP)((front & 7u) + 1);
            ds.FrontFace.StencilDepthFailOp = (D3D11_STENCIL_OP)((front >> 3 & 7u) + 1);
            ds.FrontFace.StencilPassOp = (D3D11_STENCIL_OP)((front >> 6 & 7u) + 1);
            ds.FrontFace.StencilFunc = (D3D11_COMPARISON_FUNC)((front >> 9 & 7u) + 1);
            ds.BackFace.StencilFailOp = (D3D11_STENCIL_OP)((back & 7u) + 1);
            ds.BackFace.StencilDepthFailOp = (D3D11_STENCIL_OP)((back >> 3 & 7u) + 1);
            ds.BackFace.StencilPassOp = (D3D11_STENCIL_OP)((back >> 6 & 7u) + 1);
            ds.BackFace.StencilFunc = (D3D11_COMPARISON_FUNC)((back >> 9 & 7u) + 1);
        }
        ID3D11Device_CreateDepthStencilState(s_dev, &ds, &made);
        if (used < sizeof cache / sizeof cache[0]) cache[used].key = key, cache[used].st = made, used++;
        if (st)
            port_log("d3d depth state: test %s, write %s; stencil front fail %u z-fail %u pass %u %s, back fail %u z-fail %u pass %u %s, masks %02x/%02x\n",
                     z ? name[func] : "off", (key & 16ull) ? "on" : "off", front & 7u, front >> 3 & 7u, front >> 6 & 7u, name[front >> 9 & 7u],
                     back & 7u, back >> 3 & 7u, back >> 6 & 7u, name[back >> 9 & 7u], (unsigned)(key >> 6 & 255u), (unsigned)(key >> 14 & 255u));
        else
            port_log("d3d depth state: test %s, write %s\n", name[func], (key & 16ull) ? "on" : "off");
        return made;
    }
}

#include "xb_gpu_raster.h"

/* Per-target colour write masks, render states 212, 216, 220 and 224 (D3DRS_COLORWRITEENABLE..3: red 1, green 2, blue 4, alpha 8, the
 * host's order), each target its own. Off, every channel of every target is written, as before */
/* A blend factor for the alpha channel: Direct3D 11 refuses the colour factors there (CreateBlendState fails and the draw went unblended), the
 * console reads them as their alpha (src colour 4/5 -> src alpha 6/7, dest colour 8/9 -> dest alpha 10/11). Too Human's light function
 * (fb4b1c78, 8 over 0: the target times the light) replaced the whole title scene with the light once the depth resolve fed it (2026-12-08);
 * before, it was killed by its alpha test on an empty depth slot. XB_BLEND_ALPHA_DEST=0 leaves 8/9 as they were */
static u32 alpha_factor(u32 v)
{
    static int dst = -1;
    if (dst < 0) { const char *e = getenv("XB_BLEND_ALPHA_DEST"); dst = !(e && e[0] == '0'); }
    if (v == 16) return 1;
    return v == 4 || v == 5 || (dst && (v == 8 || v == 9)) ? v + 2 : v;
}

static ID3D11BlendState *blend_for_draw(void)
{
    static struct { u32 key[7]; ID3D11BlendState *st; } cache[96];
    static unsigned n;
    u32 key[7] = {0, 0, 0, 0, 0, 0, 0}, m = 0xffff, on = xb_rs(60);
    unsigned i;
    D3D11_BLEND_DESC bl;
    if (dev_words_on()) m = s_dw[0] & 0xffffu;
    else m = (xb_rs(212) & 15) | (xb_rs(216) & 15) << 4 | (xb_rs(220) & 15) << 8 | (xb_rs(224) & 15) << 12;
    if (!on && m == 0xffff) return s_blend;
    if (on) {
        key[0] = xb_rs(72); key[1] = xb_rs(76); key[2] = xb_rs(80);
        key[3] = xb_rs(64) ? xb_rs(84) : key[0];
        key[4] = xb_rs(64) ? xb_rs(88) : key[1];
        key[5] = xb_rs(64) ? xb_rs(92) : key[2];
    }
    key[6] = m | on << 16;
    for (i = 0; i < n; i++)
        if (!memcmp(cache[i].key, key, sizeof key)) return cache[i].st;
    if (n == 96) xb_stop("d3d_state", "more than 96 blend states", n);
    if (!on) {   /* no blending, some channels masked */
        memset(&bl, 0, sizeof bl);
        bl.IndependentBlendEnable = TRUE;
        for (i = 0; i < 4; i++) {
            bl.RenderTarget[i].SrcBlend = bl.RenderTarget[i].SrcBlendAlpha = D3D11_BLEND_ONE;
            bl.RenderTarget[i].DestBlend = bl.RenderTarget[i].DestBlendAlpha = D3D11_BLEND_ZERO;
            bl.RenderTarget[i].BlendOp = bl.RenderTarget[i].BlendOpAlpha = D3D11_BLEND_OP_ADD;
            bl.RenderTarget[i].RenderTargetWriteMask = (UINT8)((m >> (4 * i)) & 15);
        }
        memcpy(cache[n].key, key, sizeof key);
        ID3D11Device_CreateBlendState(s_dev, &bl, &cache[n].st);
        return cache[n++].st;
    }
    if ((key[0] == 12 || key[0] == 13 || key[1] == 12 || key[1] == 13) && (key[0] == 14 || key[0] == 15 || key[1] == 14 || key[1] == 15))
        xb_stop("d3d_state", "a blend state with both the constant colour and the constant alpha", key[0] << 8 | key[1]);
    memset(&bl, 0, sizeof bl);
    bl.RenderTarget[0].BlendEnable = TRUE;
    bl.RenderTarget[0].SrcBlend = host_blend(key[0]);
    bl.RenderTarget[0].DestBlend = host_blend(key[1]);
    bl.RenderTarget[0].BlendOp = host_blend_op(key[2]);
    bl.RenderTarget[0].SrcBlendAlpha = host_blend(alpha_factor(key[3]));
    bl.RenderTarget[0].DestBlendAlpha = host_blend(alpha_factor(key[4]));
    bl.RenderTarget[0].BlendOpAlpha = host_blend_op(key[5]);
    bl.RenderTarget[0].RenderTargetWriteMask = (UINT8)(m & 15);
    if (m != 0xffff) {   /* each target has its own write mask */
        bl.IndependentBlendEnable = TRUE;
        for (i = 1; i < 4; i++) bl.RenderTarget[i] = bl.RenderTarget[0], bl.RenderTarget[i].RenderTargetWriteMask = (UINT8)((m >> (4 * i)) & 15);
    }
    memcpy(cache[n].key, key, sizeof key);
    if (FAILED(ID3D11Device_CreateBlendState(s_dev, &bl, &cache[n].st))) {   /* a null state draws unblended: say so */
        static int said;
        cache[n].st = 0;
        if (said++ < 4) port_log("d3d blend state %u/%u (alpha %u/%u) refused by the host: drawn unblended\n", key[0], key[1], key[3], key[4]);
    }
    return cache[n++].st;
}

/* The factor colour for blend factors 12-15: render state 68 (D3DCOLOR, ARGB), as it is for the constant colour, (a, a, a, a) when the colour
 * factors take the constant's alpha. The alpha channel reads the fourth either way */
static void blend_factor(float bf[4])
{
    u32 c = xb_rs(68), k0 = xb_rs(72), k1 = xb_rs(76);
    float a = (float)(c >> 24) / 255.0f;
    int alpha = k0 == 14 || k0 == 15 || k1 == 14 || k1 == 15;
    bf[0] = alpha ? a : (float)(c >> 16 & 255u) / 255.0f;
    bf[1] = alpha ? a : (float)(c >> 8 & 255u) / 255.0f;
    bf[2] = alpha ? a : (float)(c & 255u) / 255.0f;
    bf[3] = a;
}
