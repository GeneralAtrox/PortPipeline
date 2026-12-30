/* Real Win32 write watch and scratch journal with a synthetic clock. The
 * scheduler and renderer have separate fiber and D3D11 tests. */
#include <assert.h>
#include "xbp_rewind.c"

#define SLOTS 256u
static char s_root[MAX_PATH], s_mask[SLOTS][64];
static const char k_prefix[] = "\\Device\\Harddisk0\\partition";
static HANDLE s_file[SLOTS], s_find[SLOTS];
static u8 s_delete[SLOTS];
static void host(const char *path, char *out, u32 cap) { strcpy_s(out, cap, path); }
#include "xbp_rewind_hdd.h"

/* These three independent allocations use the non-shared WriteWatch fallback. */
int xbp_ww_since(const u8 *base, size_t bytes, u32 *since, void **list, size_t *count)
{
    (void)base; (void)bytes; (void)since; (void)list; (void)count;
    return -1;
}
GfxState g_gfx;
u8 *xbp_mem, *xbp_vm, *xbp_mmio;
int xbp_deterministic_clock, xbp_state_test, xbp_state_loading, xbp_state_active;
int xbp_state_work(void) { return 0; }
int g_scrub_replaying; /* no Scrubber preview here */
const ConsoleScrubOps *console_scrub_ops;
const ConsoleScrubOps xbp_scrub_ops = {0};
int rewind_preview_pending(void) { return 0; }
int rewind_preview_work(void) { return 0; }
void rewind_preview_fail(const char *why) { (void)why; }
static u32 frame;
static int online, replay, fixed, enabled;
int rewind_enabled(void) { return enabled; }
u32 xbp_frame_number(void) { return frame; }
u64 rw_clock_ms(void) { return frame * 1000ull; }
u64 rw_pcm_frames(void) { return 0; }
int host_fixed_clock(void) { return fixed; }
int session_replaying(void) { return replay; }
const char *host_online_locked(void) { return online ? "match" : NULL; }
void port_log(const char *fmt, ...) { (void)fmt; }
void port_exit(const char *why, int code) { (void)why; (void)code; }
void xbp_stop(const char *kind, const char *why, u32 n)
{
    fprintf(stderr, "%s: %s %u\n", kind, why, n);
    exit(1);
}
XbpObj *xbp_obj(u32 h) { (void)h; return NULL; }
void rw_park(void) { rw_scheduler(); }
int rw_shot(u32 n, const char *label, char *digest)
{
    (void)n; (void)label; (void)digest;
    return 1;
}
void rw_main(RwState *s) { RW(frame); }
#define STATE(name) void rw_##name(RwState *s) { (void)s; }
STATE(memory) STATE(sync) STATE(kernel) STATE(apc) STATE(disc) STATE(io)
STATE(call) STATE(cpu) STATE(jumps) STATE(hle) STATE(device) STATE(res)
STATE(state) STATE(push) STATE(vertices) STATE(overlay) STATE(draw)
STATE(shaders) STATE(blocks) STATE(query) STATE(gpu) STATE(audio) STATE(threads)
#define DROP(name) void rw_##name##_drop(unsigned slot) { (void)slot; }
DROP(thread) DROP(gpu) DROP(query) DROP(blocks)

static u8 *allocate(unsigned bytes)
{
    return (u8 *)VirtualAlloc(NULL, bytes, MEM_COMMIT | MEM_RESERVE | MEM_WRITE_WATCH, PAGE_READWRITE);
}

static void write_at(XbpObj *o, DWORD at, const char *data)
{
    HANDLE f = s_file[1];
    LARGE_INTEGER offset;
    DWORD n = (DWORD)strlen(data), got;
    offset.QuadPart = at;
    protect_write(o, f, offset, n);
    assert(SetFilePointerEx(f, offset, NULL, FILE_BEGIN));
    assert(WriteFile(f, data, n, &got, NULL) && got == n);
}

int main(void)
{
    xbp_mem = allocate(XBP_RAM_SIZE);
    xbp_vm = allocate(XBP_RAM_SIZE);
    xbp_mmio = allocate(RW_MMIO_SIZE);
    fixed = 1;
    assert(!xbp_rewind_init());
    fixed = 0;
    replay = 1;
    assert(!xbp_rewind_init());
    replay = 0;
    assert(xbp_rewind_init());
    assert(!xbp_rewind_step_back(5));
    xbp_rewind_tick();
    assert(!used && !pages && !rw_seek(1, 0));
    enabled = 1;
    xbp_rewind_tick();
    assert(used == 1);
    enabled = 0;
    xbp_rewind_tick();
    assert(!used && !pages && rw_enabled);
    enabled = 1;
    assert(GetCurrentDirectoryA(sizeof s_root, s_root));
    assert(CreateDirectoryA("partition5", NULL));
    s_file[1] = CreateFileA("partition5\\cache", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ,
                            NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    assert(s_file[1] != INVALID_HANDLE_VALUE);
    XbpObj file = {0};
    file.a = 1;
    strcpy_s(file.name, sizeof file.name, "\\Device\\Harddisk0\\partition5\\cache");
    write_at(&file, 0, "baseline");
    for (frame = 1; frame <= 67; ++frame) {
        xbp_mem[100] = (u8)frame;
        xbp_vm[XBP_RAM_SIZE - 1] = (u8)(frame * 2);
        if (frame == 8) xbp_mmio[0] = 42;
        if (frame == 9) write_at(&file, 2, "overwritten");
        xbp_rewind_tick();
    }
    write_at(&file, 1, "tail");
    CloseHandle(s_file[1]);
    s_file[1] = NULL;
    xbp_vm[10000] = 52;
    assert(!xbp_rewind_step_back(61) && rw_seek(7, 0) == 7 && !rw_seek(6, 0));
    unsigned checkpoints = 0;
    for (unsigned age = 0; age <= 60; ++age) {
        unsigned wanted = 67 - age;
        int exact = age <= 15 || !(age & 1);
        assert(rw_seek(wanted, 0) == wanted - !exact);
        checkpoints += exact;
    }
    assert(checkpoints == 39 && retained() <= rewind_budget());
    assert(xbp_rewind_step_back(5) && !xbp_rewind_step_back(1));
    xbp_rewind_tick();
    assert(frame == 62);
    assert(xbp_rewind_step_back(17));
    xbp_rewind_tick();
    assert(frame == 45);
    assert(rw_seek(7, 1) == 7);
    xbp_rewind_tick();
    assert(frame == 7 && xbp_mem[100] == 7 && xbp_vm[XBP_RAM_SIZE - 1] == 14);
    assert(!xbp_mmio[0] && !xbp_vm[10000] && !xbp_rewind_step_back(1));
    char data[16] = {0};
    DWORD bytes;
    assert(!SetFilePointer(s_file[1], 0, NULL, FILE_BEGIN));
    assert(ReadFile(s_file[1], data, sizeof data, &bytes, NULL) && bytes == 8 && !strcmp(data, "baseline"));
    ++frame;
    xbp_rewind_tick();
    assert(xbp_rewind_step_back(1));
    strcpy_s(file.name, sizeof file.name, "\\Device\\Harddisk0\\partition1\\UDATA\\save");
    LARGE_INTEGER off = {0};
    protect_write(&file, s_file[1], off, 4);
    assert(rw_hdd_busy() && !used && !request);
    writer[1] = 0;
    xbp_rewind_tick();
    assert(used == 1);
    for (frame = 9; frame <= 69; ++frame) xbp_rewind_tick();
    assert(rw_seek(9, 0) == 8 && rw_seek(54, 0) == 54);
    assert(xbp_rewind_step_back(60));
    enabled = 0;
    xbp_rewind_tick();
    assert(!used && !request && !pages && frame == 70);
    enabled = 1;
    assert(SetEnvironmentVariableA("DP_REWIND_MB", "64"));
    for (; frame <= 90; ++frame) {
        xbp_rewind_tick();
        ring[(first + used - 1) % RW_SLOTS].state.extra = 7u << 20;
        assert(rw_make_room(0) && retained() <= (64u << 20));
    }
    assert(used && used < 10 && !xbp_rewind_step_back(15));
    online = 1;
    xbp_rewind_tick();
    assert(!used);
    xbp_rewind_shutdown();
    /* Same-image reboot can park the boot fiber in a locked room, but
     * must never offer interactive rewind there. */
    assert(!xbp_rewind_init() && xbp_relaunch_enable() && xbp_state_active == -1);
    xbp_rewind_tick();
    assert(!used && !xbp_rewind_step_back(1));
    xbp_rewind_shutdown();
    CloseHandle(s_file[1]);
    return 0;
}
