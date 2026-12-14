/* Shared diagnostic mode for native reference captures. */
#ifndef GC_GX_REFERENCE_H
#define GC_GX_REFERENCE_H
static inline int gx_reference_mode(void)
{
    static int mode = -1;
    if (mode < 0) {
        char value[16] = {0};
        DWORD n = GetEnvironmentVariableA("GC_XFB_COPY", value, sizeof value);
        mode = n && n < sizeof value ? (!strcmp(value, "1") ? 1 : !strcmp(value, "chroma") ? 2 : 0) : 0;
    }
    return mode;
}
#endif
