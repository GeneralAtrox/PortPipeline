/* VDP2's planes sampled at the output's size (sat_v2s.c), and the switches of the planes on the GPU it holds for
 * sat_v2p.c. Nearest existing: sat_gpu.h (the GPU side's other declarations). */
#ifndef SAT_V2S_H
#define SAT_V2S_H

#include "sat_gpu.h"

extern int sat_v2p_mode, sat_v2p_plant, sat_v2p_sync_on, sat_v2p_auto; /* --vdp2 0 soft 1 gpu 2 check; --vdp2-plant; --vdp2-sync; game.json "resolution" */
extern int sat_v2s_live;                       /* ps_comp reads the target-sized stack (sat_v2g_consts' flag 512) */
extern s32 sat_v2s_rot[];                      /* RBG0's X, Y per dot in 1/256 of a dot (sat_v2p.c's lines fill it) */
int sat_v2s_wanted(u32 ww, u32 h);             /* this picture's planes sampled at the target's size */
ID3D11RenderTargetView *sat_v2s_target(u32 w, u32 h);
ID3D11ShaderResourceView *sat_v2s_srv(void);
ID3D11ShaderResourceView *sat_v2s_rot_view(u32 ww, u32 h, int rbg);
void sat_v2s_report(void);

#endif
