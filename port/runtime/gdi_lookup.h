/* Finding a file on the disc by name (part of gdi.c, included once there: it walks directories with gdi.c's walk_dir). */
typedef struct {
    const char *name;
    size_t len;
    HostDirEnt *out;
} FindCtx;

static int find_visit(void *ctx, const HostDirEnt *e)
{
    FindCtx *f = (FindCtx *)ctx;
    if (strlen(e->name) != f->len || _strnicmp(e->name, f->name, f->len)) return 0;
    *f->out = *e;
    return 1;
}

/* Finds name (one path component, case-insensitive) in the directory at lba/size. */
int gdi_find_entry(PortDisc *d, u32 lba, u32 size, const char *name, size_t len, HostDirEnt *out)
{
    FindCtx f = {name, len, out};
    return walk_dir(d, lba, size, find_visit, &f) == 1;
}

u8 *disc_read_file(PortDisc *d, const char *path, u32 *size_out)
{
    HostDirEnt e;
    char vfs[260];
    if (!(path = qa_force_vfs(path, vfs, sizeof vfs))) return NULL; /* --qa-vfs */
    if (!gdi_root_dir(d, &e.lba, &e.size)) return NULL;
    for (const char *p = path; *p;) {
        size_t len = strcspn(p, "/");
        if (!gdi_find_entry(d, e.lba, e.size, p, len, &e)) return NULL;
        p += len;
        if (*p == '/') p++;
    }
    if (!e.size || e.size > UINT32_MAX - DATA) return NULL;
    u32 sectors = (e.size + DATA - 1) / DATA;
    u8 *buf = (u8 *)malloc((size_t)sectors * DATA + 1);
    if (!buf || !read_sectors(d, e.lba, sectors, buf)) {
        free(buf);
        return NULL;
    }
    *size_out = e.size;
    return buf;
}
