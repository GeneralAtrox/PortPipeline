/* Exercise the same startup and repeated toggles with both generated headers. */
#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include "xbp_display.h"
#include "xbp_hook.h"
#include "xbp_wide_cull.h"

char xbp_disc_digest[65] = "7222e438b256c94f5997aca8e50ce191cc8501ec08517a0b9a0400b7f77e5bce";
int g_wide_cull_off;
static int added, removed;
int xbp_hook_add(u32 owner, u32 addr, XbpPreFn pre, XbpPostFn post, XbpAroundFn around, void *ctx)
{
    assert(owner == 0x5743554cu && addr == 0x381b0 && !pre && !post && around && ctx);
    added++;
    return 1;
}
void xbp_hook_remove(u32 owner) { assert(owner == 0x5743554cu); removed++; }
float xbp_d3d_scene_widen(void) { return 1; }
u32 rd32(u32 a) { (void)a; return 0; }
void wr32(u32 a, u32 v) { (void)a; (void)v; }
void port_log(const char *fmt, ...) { (void)fmt; }

int main(int argc, char **argv)
{
    assert(argc == 2);
    int expected = atoi(argv[1]);
    for (int i = 1; i <= 3; ++i) {
        wide_cull_start();
        wide_cull_start();
        assert(added == i * expected);
        wide_cull_stop();
        assert(removed == i * expected);
    }
    return 0;
}
