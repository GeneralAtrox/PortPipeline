/* Finding directories and files (part of gdfs.c, included once there). Each directory's path from the root is noted as
 * it is resolved, so a file opened by its name alone is still known by its whole path (--qa-vfs, base/qa_force.h). */
#define GD_PATH 256
#define GD_DIRS 128

static struct { u32 lba; char path[GD_PATH]; } g_dirs[GD_DIRS];
static int g_dir_n, g_dir_at;

static void path_set(char *path, const char *from)
{
    int n = 0;
    for (; n < GD_PATH - 1 && from[n]; n++) path[n] = from[n];
    path[n] = 0;
}

/* One component more (".." takes one off). */
static void path_step(char *path, const char *part)
{
    int n = 0;
    while (path[n]) n++;
    if (part[0] == '.' && part[1] == '.' && !part[2]) {
        while (n && path[n - 1] != '/') n--;
        path[n ? n - 1 : 0] = 0;
        return;
    }
    if (n && n < GD_PATH - 1) path[n++] = '/';
    for (int i = 0; n < GD_PATH - 1 && part[i]; i++) path[n++] = part[i];
    path[n] = 0;
}

/* The path of the directory at lba; "" for the root and for one not resolved by name. */
static const char *dir_path(u32 lba)
{
    for (int i = 0; i < g_dir_n; i++)
        if (g_dirs[i].lba == lba) return g_dirs[i].path;
    return "";
}

static void dir_note(u32 lba, const char *path)
{
    int i = 0;
    while (i < g_dir_n && g_dirs[i].lba != lba) i++;
    if (i == g_dir_n) i = g_dir_n < GD_DIRS ? g_dir_n++ : g_dir_at++ % GD_DIRS;
    g_dirs[i].lba = lba;
    path_set(g_dirs[i].path, path);
}

/* Resolves a directory path ("\\A\\B", "A/B", "X:\\A", ".", ".."; empty or NULL is the current directory). */
static s32 resolve_dir(const char *path, u32 *lba, u32 *size)
{
    const char *p = path;
    HostDirEnt e;
    char part[GD_NAME], where[GD_PATH];
    *lba = g_cur_lba;
    *size = g_cur_size;
    if (!p) return FS_ERR_OK;
    for (const char *q = p; *q; q++)
        if (*q == ':') p = q + 1;
    if (is_sep(*p)) {
        *lba = g_root_lba;
        *size = g_root_size;
    }
    path_set(where, is_sep(*p) ? "" : dir_path(*lba));
    while (*p) {
        int n = 0;
        while (is_sep(*p)) p++;
        while (*p && !is_sep(*p))
            if (n < GD_NAME - 1) part[n++] = *p++;
            else p++;
        part[n] = 0;
        if (!n || (n == 1 && part[0] == '.')) continue;
        if (!host_disc_find(*lba, *size, part, &e)) return FS_ERR_NOTFOUND;
        if (!e.is_dir) return FS_ERR_NOTDIR;
        *lba = e.lba;
        *size = e.size;
        path_step(where, part);
    }
    dir_note(*lba, where);
    return FS_ERR_OK;
}

/* Finds a file: in dirRec's entries when the name has no directory part, else through the path. */
static s32 find_file(const char *fileName, GDFS_DIRREC dirRec, u32 *lba, u32 *size)
{
    const char *base = fileName, *want;
    HostDirEnt e;
    char dir[GD_PATH], full[GD_PATH], to[GD_PATH];
    u32 dlba, dsize;
    int n = 0;
    s32 err;
    for (const char *q = fileName; *q; q++)
        if (is_sep(*q) || *q == ':') base = q + 1;
    /* --qa-vfs sees the path from the root: the directory the name is looked up in, then the name */
    for (const char *q = fileName; q < base && n < GD_PATH - 1; q++) dir[n++] = *q;
    dir[n] = 0;
    dlba = dirRec && !n ? dirRec->dir_lba : g_cur_lba;
    if (n && (err = resolve_dir(dir, &dlba, &dsize)) != FS_ERR_OK) return err;
    path_set(full, dir_path(dlba));
    path_step(full, base);
    want = qa_force_vfs(full, to, sizeof to);
    if (!want) return FS_ERR_NOTFOUND;
    if (want != full) { /* another file in its place, found from the root */
        fileName = base = want;
        for (const char *q = want; *q; q++)
            if (is_sep(*q)) base = q + 1;
        dirRec = NULL;
    }
    n = 0;
    if (want == to) dir[n++] = '/';
    if (base == fileName && dirRec) {
        for (s32 i = 0; i < dirRec->count; i++) {
            const GdfsEntry *d = &dirRec->entries[i];
            if ((d->flags & FS_ENTRY_DIR) || !same_name(d->name, fileName)) continue;
            *lba = d->fad - GD_FAD_OFFSET;
            *size = d->size;
            return FS_ERR_OK;
        }
        return FS_ERR_NOTFOUND;
    }
    for (const char *q = fileName; q < base && n < GD_PATH - 1; q++) dir[n++] = *q;
    dir[n] = 0;
    err = resolve_dir(n ? dir : NULL, &dlba, &dsize);
    if (err != FS_ERR_OK) return err;
    if (!host_disc_find(dlba, dsize, base, &e) || e.is_dir) return FS_ERR_NOTFOUND;
    *lba = e.lba;
    *size = e.size;
    return FS_ERR_OK;
}
