#ifndef SAT_DISPLAY_H
#define SAT_DISPLAY_H
#include "port_addon.h"

typedef struct SatSize { u32 w, h, scale; } SatSize;
typedef struct SatDisplay {
    SatSize internal, output;
    int enabled, resolution, sharp;
} SatDisplay;
extern SatDisplay sat_display;
int sat_display_register(void);
int sat_addons_retail(void);
int sat_display_option(const char *arg, const char *value, int saved);
void sat_display_start(int play, int check);
void sat_display_menu(PortMenuItem *menu, unsigned *count);
int sat_display_prompt(int kind, char value[64]);
int sat_display_valid(int kind, const char *value);
int sat_display_target(u32 sw, u32 h, u32 *tw, u32 *th);
u32 sat_display_wide_w(u32 tw, u32 w, u32 sw); /* sat_display_scale.c: a widened picture's width */
int sat_display_post(const u32 *px, void *texture, u32 w, u32 h, u32 sw, u32 vb);
int sat_display_png(const char *path, u32 *w, u32 *h);
void sat_display_release(void);
#endif
