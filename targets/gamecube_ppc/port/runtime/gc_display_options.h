#ifndef GC_DISPLAY_OPTIONS_H
#define GC_DISPLAY_OPTIONS_H
int gc_display_register(void);
int gc_display_option(const char *arg, const char *value, int saved);
void gc_display_allow(int on, int shots);
int gc_display_valid(int ratio, const char *value);
int gc_display_prompt(int ratio, char value[64]);
#endif
