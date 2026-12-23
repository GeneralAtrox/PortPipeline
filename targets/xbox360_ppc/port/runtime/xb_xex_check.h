/* Is a default.xex one this build takes? One answer for every caller: boot and --verify-assets (console_x360.c's
 * xb_verify_media, the file beside the image) and --setup-only (x360_setup.c, the file on the player's disc).
 * Without more, the XEX must have the title and media id of the image this build was translated from. A game whose retail
 * pressings share one executable body can take them all: an optional xb_regions.h on the include path (the game's port folder,
 * never this kit) lists the whole files it accepts, and the XEX must then be one of them:
 *   #define XB_REGION_COUNT 2
 *   #define XB_REGION_NAMES "Game default.xex: Europe or Japan"       (what a refusal names)
 *   static const char *const xb_region_xex_sha256[XB_REGION_COUNT] = {"<64 lower-case hex digits>", ...};
 * xb_verify_media and setup still want the one image.bin, so a listed pressing must unpack to it.
 * console_x360.c defines XB_XEX_CHECK_BODY and holds the functions (here for the 400-line cap); other files get the declarations.
 * Nearest existing: port/tools/region_config.py's PORT_REGION_LABELS - several builds, one per region, not one build for all. */
#ifndef XB_XEX_CHECK_H
#define XB_XEX_CHECK_H
#include <stddef.h>
#include "base.h"

#define XB_XEX_MAX (64u << 20) /* a larger default.xex is refused */

extern const char xb_expected_sha256[]; /* the generated tables.c */
extern const u32 xb_expected_entry, xb_expected_title, xb_expected_media;

int xb_xex_check(const u8 *xex, size_t n);     /* the whole file: 0, or 5 (said why) */
void xb_xex_supported(char *out, size_t cap);  /* what this build takes, for a refusal */
#endif

#ifdef XB_XEX_CHECK_BODY
#if defined(__has_include)
#if __has_include("xb_regions.h")
#include "xb_regions.h"
#endif
#endif
#ifndef XB_REGION_COUNT
#define XB_REGION_COUNT 0
#endif

void xb_xex_supported(char *out, size_t cap)
{
#if XB_REGION_COUNT > 0
    snprintf(out, cap, "%s", XB_REGION_NAMES);
#else
    snprintf(out, cap, "XEX2 title %08X, media %08X", xb_expected_title, xb_expected_media);
#endif
}

int xb_xex_check(const u8 *xex, size_t n)
{
    char detected[128], supported[128];
    u32 title = 0, media = 0;
    int taken = port_desc_xex2(xex, n, detected, sizeof detected, &title, &media) && title == xb_expected_title;
#if XB_REGION_COUNT > 0
    char hash[65]; /* each pressing has its own media id: the whole file is compared instead */
    int listed = 0;
    if (taken && port_sha256_hex(xex, n, hash))
        for (int i = 0; i < XB_REGION_COUNT; i++) listed |= !strcmp(hash, xb_region_xex_sha256[i]);
    taken = listed;
#else
    taken = taken && media == xb_expected_media;
#endif
    if (taken) return 0;
    xb_xex_supported(supported, sizeof supported);
    return port_media_mismatch(detected, supported);
}

/* The default.xex a run with this image would play. */
static int verify_xex(const char *image)
{
    /* Match the game's mount precedence in xb_file.c. With no mount use
     * catalog_inputs.py's workspace layout, next to image.bin. */
    char path[2048];
    const char *dir = getenv("XB_GAME_DIR");
    if (!dir) dir = host_arg("--game-dir");
    int len;
    if (dir && *dir) len = snprintf(path, sizeof path, "%s\\default.xex", dir);
    else {
        const char *leaf = image + strlen(image);
        while (leaf > image && leaf[-1] != '\\' && leaf[-1] != '/') --leaf;
        len = snprintf(path, sizeof path, "%.*sdefault.xex", (int)(leaf-image), image);
    }
    if (len < 0 || (size_t)len >= sizeof path) return port_media_fail(4, "The path to default.xex is too long.");
    FILE *f = port_fopen(path, "rb");
    if (!f) return port_media_fail(4, "Cannot open %s.", path);
    long size = fseek(f, 0, SEEK_END) ? -1l : ftell(f);
    u8 *xex = size >= 24 && size <= (long)XB_XEX_MAX && !fseek(f, 0, SEEK_SET) ? malloc((size_t)size) : NULL;
    int ok = xex && fread(xex, 1, (size_t)size, f) == (size_t)size;
    fclose(f);
    int code = ok ? xb_xex_check(xex, (size_t)size) : port_media_fail(4, "Cannot read %s.", path);
    free(xex);
    return code;
}
#endif
