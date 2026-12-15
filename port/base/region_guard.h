/* Shared startup diagnostics and bounded, read-only descriptions of media headers.
 * Nearest existing: console.h (the setup and verify exit codes). */
#ifndef PORT_REGION_GUARD_H
#define PORT_REGION_GUARD_H
#include "base.h"

#ifdef __cplusplus
extern "C" {
#endif

int port_sha256_hex(const void *bytes, size_t size, char hex[65]);
int port_media_fail(int code, const char *fmt, ...);
int port_media_mismatch(const char *detected, const char *supported);
const char *port_startup_error(void); /* NULL until a failure */
unsigned port_region_index(void); /* zero-based, in generated table order */
void port_region_select(unsigned index);

/* Each writes a printable description, even for an unrecognised or short slice.
 * The return value indicates a recognised header. XEX IDs are optional outputs. */
int port_desc_dc_ip(const u8 *p, size_t n, char *out, size_t cap);
int port_desc_sat_ip(const u8 *p, size_t n, char *out, size_t cap);
int port_desc_gc_hdr(const u8 *p, size_t n, char *out, size_t cap);
int port_desc_xbe(const u8 *p, size_t n, char *out, size_t cap);
int port_desc_xex2(const u8 *p, size_t n, char *out, size_t cap, u32 *title, u32 *media);
int port_desc_n64_hdr(const u8 *p, size_t n, char *out, size_t cap);

#ifdef __cplusplus
}
#endif
#endif
