/* xbp_pace_kit.h (compiled in xbp_main.c): the pace check's Xbox side and its two switches, all off by default.
 *   --pace-record FILE, --pace-watch ADDR:TYPE[,..]   the base's recorder (port/base/pace_rec.c)
 *   --xbox-det-pace on      under --xbox-deterministic, Present's slot wait lets the other guest threads run
 *   --xbox-sixty on         the title takes its own 60 fps path, where the table in xbp_pace_kit.h names one */
#ifndef XBP_PACE_H
#define XBP_PACE_H
#include "xbp.h"
#include "pace_rec.h"
extern int xbp_det_pace, xbp_sixty;
int xbp_pace_option(const char *arg, const char *value);
void xbp_pace_vsh(const struct XbpVsh *sh, const u8 *const *base, const u32 *stride, const u16 *vertex, const void *hv, u32 n);
#endif
