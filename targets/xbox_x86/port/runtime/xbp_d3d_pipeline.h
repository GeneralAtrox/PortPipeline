/* The small shader handles fixed function and two-stage sprites. Only complex pixel programs
 * need the large interpreter, which starts compiling in parallel with pipeline setup. */
#define XBP_DRAW_SHADER k_main
#include "xbp_d3d_shader.h"
#undef XBP_DRAW_SHADER
#define XBP_DRAW_SHADER k_program
#define XBP_DRAW_PROGRAM
#include "xbp_d3d_shader.h"
#undef XBP_DRAW_PROGRAM
#undef XBP_DRAW_SHADER
/* --qa-channel-dump (xbp_d3d_chan.c): both shaders again with a channel tap, compiled only when that run asks */
#define XBP_DRAW_CHANNEL
#define XBP_DRAW_SHADER k_chan_main
#include "xbp_d3d_shader.h"
#undef XBP_DRAW_SHADER
#define XBP_DRAW_SHADER k_chan_program
#define XBP_DRAW_PROGRAM
#include "xbp_d3d_shader.h"
#undef XBP_DRAW_PROGRAM
#undef XBP_DRAW_SHADER
#undef XBP_DRAW_CHANNEL
const char *xbp_chan_source(int program) { return program ? k_chan_program : k_chan_main; }
/* The Scrubber's draw-id pass (xbp_d3d_pick.c): both shaders with the PICK build, compiled only when a frame is recorded */
#define XBP_DRAW_PICK
#define XBP_DRAW_SHADER k_pick_main
#include "xbp_d3d_shader.h"
#undef XBP_DRAW_SHADER
#define XBP_DRAW_SHADER k_pick_program
#define XBP_DRAW_PROGRAM
#include "xbp_d3d_shader.h"
#undef XBP_DRAW_PROGRAM
#undef XBP_DRAW_SHADER
#undef XBP_DRAW_PICK
const char *xbp_pick_source(int program) { return program ? k_pick_program : k_pick_main; }

static const char k_blit[] =
    "Texture2D t0 : register(t0); SamplerState s0 : register(s0);\n"
    "struct P { float4 p : SV_Position; float2 uv : TEXCOORD0; };\n"
    "P vs_main(uint id : SV_VertexID) { P o; o.uv = float2((id << 1) & 2, id & 2); o.p = float4(o.uv * float2(2, -2) + float2(-1, 1), 0, 1); return o; }\n"
    "float4 ps_main(P i) : SV_Target { return float4(t0.Sample(s0, i.uv).rgb, 1); }\n";

/* Six-stage detail blend using four projected textures. Match every
 * instruction, output, texture mode and final combiner. Constants remain
 * dynamic. Stage 2 selects C0 alpha for all four channels (0xD1).
 * The ordinary shader handles all other programs. */
static int detail_blend(const u32 *p)
{
    static const u32 alpha[] = {0xD9301010, 0x18DDDA38, 0xDCD11010, 0xDDD81010, 0xD430DB30, 0xDCDD1010};
    static const u32 rgb[] = {0xC9200000, 0x18CDCA38, 0xCCD10000, 0xCDC80000, 0xC420CB20, 0xCCCD0000};
    static const u32 outputs[] = {0xD0, 0xC00, 0x100D0, 0x100D0, 0xC00, 0x100C0};
    return p[53] == 0x11106 && p[54] == 0x8421 && !p[8] && !p[9] &&
           !memcmp(p, alpha, sizeof alpha) && !memcmp(p + 34, rgb, sizeof rgb) &&
           !memcmp(p + 26, outputs, sizeof outputs) && !memcmp(p + 45, outputs, sizeof outputs);
}

/* The programmable shader is large (about a second to compile), so it compiles on a worker from start-up and the first
 * draw that needs it waits only for what is left. ID3D11Device creation calls are free-threaded. */
static ID3D11PixelShader *s_program;
static HANDLE s_program_job;
static DWORD WINAPI program_compile(LPVOID unused)
{
    (void)unused;
    shader_make(k_program, "ps_main", "ps_5_0", &s_program, NULL, NULL);
    return 0;
}

/* The CPU vertex path also needs the main and blit shaders. Finish them before boot, together
 * with copy, depth and line/point expansion, so there is no first-use compilation on a draw. */
static DWORD WINAPI pipeline_compile(LPVOID unused)
{
    (void)unused;
    if (s_shader_dir[0]) {
        HANDLE lock = shader_lock();
        if (lock != INVALID_HANDLE_VALUE) {
            shader_prune(0);
            CloseHandle(lock);
        }
    }
    if (!shader_pair(k_main, &s_vs, &s_ps) || !shader_pair(k_blit, &s_bvs, &s_bps)) return 1;
    shader_pair(copy_shader, &s_copy_vs, &s_copy_ps);
    shader_pair(depth_shader, &s_depth_vs, &s_depth_ps);
    shader_make(k_main, "gs_points", "gs_5_0", &s_expand[XG_POINTS], NULL, NULL);
    shader_make(k_main, "gs_lines", "gs_5_0", &s_expand[XG_LINES], NULL, NULL);
    return 0;
}

static int pipeline_start(void)
{
    if (!shader_init()) return 0;
    if (!s_program_job) s_program_job = CreateThread(NULL, 0, program_compile, NULL, 0, NULL);
    HANDLE boot = CreateThread(NULL, 0, pipeline_compile, NULL, 0, NULL);
    if (!boot) return pipeline_compile(NULL) == 0;
    DWORD status = 1;
    if (WaitForSingleObject(boot, INFINITE) == WAIT_OBJECT_0) GetExitCodeThread(boot, &status);
    CloseHandle(boot);
    return status == 0;
}

static ID3D11PixelShader *draw_shader(const u32 *program, u32 kind)
{
    static int tried;
    if (!program || kind == 2u || xbp_ps_premultiplied(g_xd.pshader)) return s_ps;
    if (!tried) {
        ULONGLONG t = GetTickCount64();
        tried = 1;
        if (!s_program_job) program_compile(NULL);
        else WaitForSingleObject(s_program_job, INFINITE), CloseHandle(s_program_job);
        port_log("d3d: first programmable draw waited %llu ms for its shader\n", GetTickCount64() - t);
    }
    return s_program;
}
