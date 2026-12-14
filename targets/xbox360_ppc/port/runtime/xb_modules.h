/* Translated guest libraries. The private build resolves kernel slots to the
 * main image's variables and places each loaded image next to image.bin.
 * The title supplies the fixed layout. No host DLL is loaded here. */
typedef struct {
    const char *name;
    u32 base, size, entry, exports;
} XbModule;

static const XbModule xb_modules[] = {XB_GUEST_MODULES};
#define MODULE_COUNT (sizeof xb_modules / sizeof xb_modules[0])

#ifdef XB_MODULE_MEMORY
static int map_modules(const char *image)
{
    const char *leaf = image;
    for (const char *p = image; *p; ++p)
        if (*p == '/' || *p == '\\') leaf = p + 1;
    for (unsigned i = 0; i < MODULE_COUNT; ++i) {
        const XbModule *m = xb_modules + i;
        char path[1024];
        FILE *file = NULL;
        if (_snprintf_s(path, sizeof path, _TRUNCATE, "%.*s%s.bin", (int)(leaf - image), image, m->name) < 0 ||
            fopen_s(&file, path, "rb") || !file) {
            port_log("missing translated module image for %s\n", m->name);
            return 0;
        }
        int ok = commit(m->base, m->size) &&
                 fread(tc_base + m->base, 1, m->size, file) == m->size && fgetc(file) == EOF && !ferror(file);
        fclose(file);
        if (!ok || rd32(m->exports + 32) != m->base >> 16 ||
            rd32(m->exports + 36) != 2 || rd32(m->exports + 40) != 1) {
            port_log("bad translated module image for %s\n", m->name);
            return 0;
        }
    }
    return 1;
}
#else
/* XexLoadImage, XexGetModuleHandle, XexGetProcedureAddress and XexUnloadImage.
 * These four title DLLs are non-relocating, with no TLS and two numbered exports.
 * The process attach call must complete before a handle can be handed out. */
static int module_import(u32 ord, const TcArgs *a, u64 *r3)
{
    static unsigned refs[MODULE_COUNT];
    static u32 handles;
    static INIT_ONCE once = INIT_ONCE_STATIC_INIT;
    static CRITICAL_SECTION lock;
    BOOL init;
    u32 arg = (u32)a->r[0];
    const char *name = NULL;
    if (ord == 409 || ord == 405) {
        if (!arg) return 0;
        name = (const char *)tc_base + arg;
        for (const char *p = name; *p; ++p)
            if (*p == '/' || *p == '\\') name = p + 1;
    } else if (ord != 407 && ord != 417) return 0;
    /* 8217639c compares each resolved procedure with DllBase at handle+0x18.
     * Keep XAM and the title DLLs in readable loader records. */
    InitOnceBeginInitialize(&once, 0, &init, NULL);
    if (init) {
        InitializeCriticalSection(&lock);
        handles = xb_alloc(0x80u * (MODULE_COUNT + 1u));
        for (unsigned i = 0; i < MODULE_COUNT; ++i) {
            u32 record = handles + (i + 1u) * 0x80u;
            wr32(record + 0x18u, xb_modules[i].base);
            wr32(record + 0x1cu, xb_modules[i].entry);
            wr32(record + 0x20u, xb_modules[i].size);
        }
        InitOnceComplete(&once, 0, NULL);
    }
    if (name ? !_stricmp(name, "xam.xex") : arg == handles) {
        *r3 = 0;
        if (name) wr32((u32)a->r[ord == 409 ? 3 : 1], handles);
        else if (ord == 407) {
            u32 proc = xb_dyn_import("xam.xex", (unsigned)a->r[1]);
            wr32((u32)a->r[2], proc);
            if (!proc) *r3 = XB_STATUS(0xc0000225u);
        }
        return 1;
    }
    for (unsigned i = 0; i < MODULE_COUNT; ++i) {
        const XbModule *m = xb_modules + i;
        u32 handle = handles + (i + 1u) * 0x80u;
        if (name ? _stricmp(name, m->name) != 0 : arg != handle) continue;
        EnterCriticalSection(&lock);
        *r3 = XB_STATUS(0xc0000225u);
        if (ord == 409) {
            TcArgs call = {0};
            call.sp[0] = a->sp[0] - 0x100u;
            call.r[0] = handle;
            call.r[1] = 1;
            if (refs[i] || (u32)tc_call(m->entry, &call)) {
                ++refs[i];
                wr32((u32)a->r[3], handle);
                *r3 = 0;
            }
            port_log("XexLoadImage %s entry %08x status %08x\n", name, m->entry, (u32)*r3);
        } else if (refs[i] && ord == 405) {
            wr32((u32)a->r[1], handle);
            *r3 = 0;
        } else if (refs[i] && ord == 407) {
            u32 idx = (u32)a->r[1] - 1u;
            u32 offset = idx < 2 ? rd32(m->exports + 44 + 4 * idx) : 0;
            u32 address = offset && offset < m->size ? m->base + offset : 0;
            wr32((u32)a->r[2], address);
            if (address) *r3 = 0;
            port_log("XexGetProcedureAddress %s #%u -> %08x\n", m->name, idx + 1, address);
        } else if (refs[i] && ord == 417) {
            if (!--refs[i]) {
                TcArgs call = {0};
                call.sp[0] = a->sp[0] - 0x100u;
                call.r[0] = handle;
                (void)tc_call(m->entry, &call);
            }
            *r3 = 0;
        }
        LeaveCriticalSection(&lock);
        return 1;
    }
    return 0;
}
#endif
