/* The rig probe (port/base/rig_probe.h) of an Xbox 360 draw, for xb_gpu_fcap.h's draw record: the bone palettes its vertex
 * shader reads at xb_crel(xb_a0 + k), checked as 3x4 matrices in the vertex constants, and how many floats of the constants it
 * reads are not finite. The vertices are made on the GPU, so this has no triangle part (that needs the positions streamed
 * out). Only called while g_fcap_on.
 *
 * Nearest existing: xb_d3d_cuse.h - which groups of constants a shader reads (XbShader.cgrp); a relative read gives every
 * group, so it cannot say where a palette starts or which registers are read directly. */
#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include "rig_probe.h"

#define XB_RIG_REL "xb_crel(xb_a0 + "

/* The vertex constants the shader's HLSL reads relative to a0 (rel) and directly (fixed, c[N]), kept for the last shader */
static void xb_rig_reads(const XbShader *s, unsigned char rel[256], unsigned char fixed[256])
{
    static const XbShader *last;
    static unsigned char last_rel[256], last_fixed[256];
    if (!last || s != last) {
        const char *text = s && s->hlsl ? s->hlsl : "";
        memset(last_rel, 0, sizeof last_rel);
        memset(last_fixed, 0, sizeof last_fixed);
        for (const char *q = strstr(text, XB_RIG_REL); q; q = strstr(q + 1, XB_RIG_REL)) {
            long k = strtol(q + sizeof XB_RIG_REL - 1, NULL, 10);
            if (k >= 0 && k < 256) last_rel[k] = 1;
        }
        for (const char *q = strstr(text, "c["); q; q = strstr(q + 2, "c[")) {
            char *end;
            long k;
            if (q > text && (isalnum((unsigned char)q[-1]) || q[-1] == '_')) continue;
            k = strtol(q + 2, &end, 10);
            if (end != q + 2 && *end == ']' && k >= 0 && k < 256) last_fixed[k] = 1;
        }
        last = s;
    }
    memcpy(rel, last_rel, sizeof last_rel);
    memcpy(fixed, last_fixed, sizeof last_fixed);
}

/* ",\"const_nan_inf\":n" when a constant the shader reads is not finite, then ",\"rig\":{...}" when it reads a palette;
 * "" otherwise. vsd: the draw's vertex shader, or NULL. */
static const char *xb_fcap_rig(const XbShader *vsd)
{
    static char out[720];
    unsigned char rel[256], fixed[256];
    unsigned bad = 0, k, j;
    int at = 0;
    RigTris t;
    RigMat m;
    out[0] = 0;
    xb_rig_reads(vsd, rel, fixed);
    for (k = 0; k < 256; k++) {
        int reads = vsd && vsd->cgrp_ok ? (int)(vsd->cgrp >> (k >> 2) & 1u) : fixed[k];
        for (j = 0; reads && j < 4; j++) bad += !isfinite(s_const[0][4 * k + j]);
    }
    rig_mat_begin(&m);
    rig_eval_palette(&m, s_const[0], 256, rel, fixed, 96);
    if (bad) at = sprintf_s(out, sizeof out, ",\"const_nan_inf\":%u", bad);
    if (m.checked && at >= 0) {
        rig_tris_begin(&t, 0, 0);
        out[at] = ',';
        if (!rig_json_fmt(out + at + 1, sizeof out - (size_t)at - 1, &t, &m, 0)) out[at] = 0;
    }
    return out;
}
