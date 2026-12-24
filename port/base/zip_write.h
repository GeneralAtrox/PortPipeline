/* zip_write.c, zip_deflate.c: a ZIP archive written by this program alone, for the scene dump's bundle
 * (scene_bundle.c), and the zlib stream a PNG holds (frame_capture.c). Our own code: no library, no inflate.
 *
 * Every working table is on the heap: a dump can run on a game's own small stack or fiber.
 * Nearest existing: save_state.c's cabinet.lib MSZIP - its 32 KB chunks carry their own headers, which no unzip reads. */
#ifndef ZIP_WRITE_H
#define ZIP_WRITE_H
#include <stddef.h>
#include "base.h"

#ifdef __cplusplus
extern "C" {
#endif

/* A deflate stream (RFC 1951) made as its input comes; sink takes the bytes and returns 0 to stop. */
typedef struct ZipDeflate ZipDeflate;
typedef int (*ZipSink)(void *user, const u8 *data, size_t n);
ZipDeflate *zip_deflate_begin(ZipSink sink, void *user);
int zip_deflate_feed(ZipDeflate *d, const void *data, size_t n); /* 0: the sink failed */
int zip_deflate_end(ZipDeflate *d);                              /* the last block, and frees d; 0: failed */

/* A whole buffer; the bytes written, 0 if dst is too small (zip_deflate_bound is always enough) or memory is out. */
size_t zip_deflate_bound(size_t src_len);
size_t zip_deflate_raw(const void *src, size_t src_len, void *dst, size_t dst_cap);
size_t zip_deflate_zlib(const void *src, size_t src_len, void *dst, size_t dst_cap); /* RFC 1950, a PNG's IDAT */
u32 zip_crc32(u32 crc, const void *data, size_t n); /* start with 0 */

#define ZIP_ENTRY_MAX (512u << 20) /* one entry's bytes at most, well inside the 32-bit format */

typedef struct ZipEntryStat {
    u32 bytes, packed, crc;
    int stored; /* 1: kept as it is (method 0), 0: deflated (method 8) */
} ZipEntryStat;

typedef struct ZipWriter ZipWriter;
ZipWriter *zip_open(const char *tmp_path); /* the archive while it is written; NULL if it cannot be made */
/* Entry names are UTF-8 with forward slashes. 1: added; 0: refused (scene_redact_allow_path), unreadable or too big, and
 * the archive is as it was. A failed write fails zip_close_atomic. */
int zip_add_mem(ZipWriter *z, const char *name, const void *data, size_t n, int store, ZipEntryStat *stat);
int zip_add_file(ZipWriter *z, const char *name, const char *path, int store, ZipEntryStat *stat);
u32 zip_size(const ZipWriter *z);                        /* the archive's bytes so far */
int zip_close_atomic(ZipWriter *z, const char *path);    /* the directory, then renamed over path; frees z; 1 if whole */
void zip_abort(ZipWriter *z);                            /* drops the archive and its temporary file */

#ifdef __cplusplus
}
#endif
#endif
