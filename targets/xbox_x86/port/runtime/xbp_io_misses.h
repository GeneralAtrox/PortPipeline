/* The disc is immutable for the run. Cache absent parent directories as
 * well as individual files: each shader variant has a different name.
 * Never cache a redirected path or a positive result (overlays can change). */
#include "qa_force.h"
#include "xbp_net.h"
#include "xbp_rewind_internal.h"

typedef struct MissingPath {
    char name[300];
    u32 status;
    u64 generation;
} MissingPath;
static MissingPath disc_missing[128], disk_missing[64];
static u32 disc_hits, disk_hits, disc_probes, muted;
static char absent[8][300];
static unsigned replace_dir;
static int private_scratch;
static u32 shader_requests, shader_probes;

static unsigned path_hash(const char *name)
{
    unsigned h = 0;
    for (; *name; ++name) h = h * 31u + (unsigned)tolower((u8)*name);
    return h;
}

static int disc_lookup(const char *full, XbpDiscEnt *e)
{
    if (_strnicmp(full, "\\Device\\CdRom0", 14)) return 0;
    const char *path = full + 14, *sep = strrchr(path, '\\');
    char buf[300];
    if (qa_force_tracing() || qa_force_redirect(path, buf, sizeof buf) != path)
        return xbp_disc_find(path, e);
    const char *ext = strrchr(path, '.');
    int shader = ext && !_stricmp(ext, ".sch");
    if (shader) ++shader_requests;
    MissingPath *m = &disc_missing[path_hash(path) % _countof(disc_missing)];
    if (m->status && !_stricmp(m->name, path)) { ++disc_hits; return 0; }
    size_t len = sep ? (size_t)(sep - path) : 0;
    if (len) {
        for (unsigned i = 0; i < _countof(absent); ++i)
            if (absent[i][0] && strlen(absent[i]) == len && !_strnicmp(path, absent[i], len)) {
                ++disc_hits;
                return 0;
            }
    }
    ++disc_probes;
    if (shader) ++shader_probes;
    if (xbp_disc_find(path, e)) return 1;
    strcpy_s(m->name, sizeof m->name, path);
    m->status = 1;
    if (len) {
        char parent[300];
        memcpy(parent, path, len);
        parent[len] = 0;
        if (qa_force_redirect(parent, buf, sizeof buf) == parent && !xbp_disc_find(parent, e))
            strcpy_s(absent[replace_dir++ % _countof(absent)], sizeof parent, parent);
    }
    return 0;
}

/* Only the room's private scratch drive has no external writers. A
 * successful create/rename advances rw_disk_generation. State replay,
 * local saves and every create or truncate always take the full path. */
static u32 disk_open(const char *full, u32 access, u32 ph, u32 iosb, u32 disp, u32 opts)
{
    static const char prefix[] = "\\Device\\Harddisk0\\partition";
    if (!private_scratch || disp != 1 || !xbp_net_active() || xbp_state_loading ||
        full[sizeof prefix - 1] < '3' || full[sizeof prefix - 1] > '5' || full[sizeof prefix] != '\\')
        return xbp_hdd_open(full, access, ph, iosb, disp, opts);
    MissingPath *m = &disk_missing[path_hash(full) % _countof(disk_missing)];
    if (m->status && m->generation == rw_disk_generation && !strcmp(full, m->name)) {
        ++disk_hits;
        if (iosb) wr32(iosb, m->status), wr32(iosb + 4, 0);
        return m->status;
    }
    u32 st = xbp_hdd_open(full, access, ph, iosb, disp, opts);
    if (st == 0xc0000034u || st == 0xc000003au) {
        strcpy_s(m->name, sizeof m->name, full);
        m->generation = rw_disk_generation;
        m->status = st;
    }
    return st;
}

void xbp_io_new_disk(int private_disk)
{
    private_scratch = private_disk;
    memset(disk_missing, 0, sizeof disk_missing);
}

static int log_missing(void)
{
    static unsigned samples;
    if (xbp_trace_files() || samples++ < 12) return 1;
    ++muted;
    return 0;
}
