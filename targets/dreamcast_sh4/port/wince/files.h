#ifndef DC_CE_FILES_H
#define DC_CE_FILES_H

/* Only inspect the mounted image. Keep paths in the CE namespace and
 * never pass a title-provided name to host filesystem APIs. */
static u32 ce_last_error;

static int disc_entry(const char *source, HostDirEnt *entry)
{
    char name[MAX_PATH];
    ce_last_error = ERROR_INVALID_NAME;
    if (strlen(source) >= sizeof name) return 0;
    strcpy_s(name, sizeof name, source);
    for (char *c = name; *c; c++) if (*c == '/') *c = '\\';
    ce_last_error = ERROR_PATH_NOT_FOUND;
    if (_strnicmp(name, "\\CD-ROM", 7) || (name[7] && name[7] != '\\')) return 0;
    HostDirEnt e = {0};
    e.is_dir = 1;
    if (!host_disc_root(&e.lba, &e.size)) return 0;
    char *p = name + 7;
    while (*p) {
        while (*p == '\\') p++;
        if (!*p) break;
        char *end = strchr(p, '\\');
        if (end) *end = 0;
        if (!e.is_dir || !host_disc_find(e.lba, e.size, p, &e)) {
            if (!end) ce_last_error = ERROR_FILE_NOT_FOUND;
            return 0;
        }
        if (!end) break;
        p = end + 1;
    }
    ce_last_error = ERROR_SUCCESS;
    *entry = e;
    return 1;
}

static int narrow_path(u32 ptr, char *out)
{
    for (u32 i = 0; i < MAX_PATH; i++) {
        u16 c = *(u16 *)ce_span(ptr + i * 2u, 2);
        if (c > 127) break;
        out[i] = (char)c;
        if (!c) return 1;
    }
    ce_last_error = ERROR_INVALID_NAME;
    return 0;
}

static u32 file_attributes(u32 path)
{
    char name[MAX_PATH];
    HostDirEnt e;
    if (!narrow_path(path, name) || !disc_entry(name, &e)) return UINT32_MAX;
    return FILE_ATTRIBUTE_READONLY | (e.is_dir ? FILE_ATTRIBUTE_DIRECTORY : 0);
}

/* Opaque guest stream pointers. Keep at most one sector per open file,
 * including for sequential line reads. */
typedef struct {
    u32 handle, lba, size, pos, cached;
    u8 sector[GDI_DATA];
    int open, text;
} CeStream;
static CeStream streams[32];
static const char *ce_string(u32 address);

static u32 open_stream(const char *name, int text)
{
    HostDirEnt file;
    if (!disc_entry(name, &file) || file.is_dir) return 0;
    for (u32 i = 0; i < _countof(streams); i++) {
        CeStream *s = &streams[i];
        if (s->open) continue;
        if (!s->handle) s->handle = local_resize(0, 4, LMEM_ZEROINIT);
        if (!s->handle) return 0;
        s->open = 1;
        s->text = text;
        s->lba = file.lba;
        s->size = file.size;
        s->pos = 0;
        s->cached = UINT32_MAX;
        port_log("Windows CE: opened %s (%u bytes)\n", name, file.size);
        return s->handle;
    }
    return 0;
}

static CeStream *stream_for(u32 handle)
{
    for (u32 i = 0; i < _countof(streams); i++)
        if (streams[i].open && streams[i].handle == handle) return &streams[i];
    port_exit("invalid CE stream handle", PORT_EXIT_FAILED);
    return NULL;
}

static u32 read_binary(CeStream *s, u32 dst, u32 bytes, int line)
{
    u32 done = 0;
    while (done < bytes && s->pos < s->size) {
        u32 sector = s->pos / GDI_DATA, off = s->pos % GDI_DATA;
        if (sector != s->cached) {
            if (!host_disc_read(s->lba + sector, 1, s->sector)) break;
            s->cached = sector;
        }
        u32 n = GDI_DATA - off;
        if (n > bytes - done) n = bytes - done;
        if (n > s->size - s->pos) n = s->size - s->pos;
        const u8 *p = s->sector + off;
        const u8 *nl = line ? memchr(p, '\n', n) : NULL;
        if (nl) n = (u32)(nl - p) + 1;
        memcpy(ce_span(dst + done, n), p, n);
        s->pos += n;
        done += n;
        if (nl) break;
    }
    return done;
}

static u32 read_stream(CeStream *s, u32 dst, u32 bytes, int line)
{
    if (!s->text) return read_binary(s, dst, bytes, line);
    u32 done = 0;
    while (done < bytes && read_binary(s, dst + done, 1, 0)) {
        u8 *c = ce_span(dst + done, 1);
        if (*c == 0x1a) {
            s->pos--;
            break;
        }
        if (*c == '\r' && read_binary(s, dst + done, 1, 0) && *c != '\n') {
            *c = '\r';
            s->pos--;
        }
        done++;
        if (line && *c == '\n') break;
    }
    return done;
}

static u32 stream_call(const CeImport *imp, const PortTcArgs *args)
{
    const char *name = imp->name;
    const u32 *r = args->r;
    if (!strcmp(name, "ord_1145")) {
        char path[MAX_PATH];
        int text = wide_equal(r[1], L"rt") || wide_equal(r[1], L"r");
        if (!text && !wide_equal(r[1], L"rb")) return unsupported(imp, args);
        return narrow_path(r[0], path) ? open_stream(path, text) : 0;
    }
    if (!strcmp(name, "ord_1113") && !strcmp(ce_string(r[1]), "rb")) return open_stream(ce_string(r[0]), 0);
    if (!strcmp(name, "ord_1113") && !strcmp(ce_string(r[1]), "wb")) {
        /* Only the read-only GD-ROM is mounted. Development drive
         * letters have no mapping in the retail CE process. */
        ce_last_error = strchr(ce_string(r[0]), ':') ? ERROR_PATH_NOT_FOUND : ERROR_WRITE_PROTECT;
        return 0;
    }
    if (!strcmp(name, "ord_168") && r[1] == GENERIC_READ && args->s[4] == OPEN_EXISTING) {
        char path[MAX_PATH];
        if (!narrow_path(r[0], path)) return UINT32_MAX;
        u32 stream = open_stream(path, 0);
        return stream ? stream : UINT32_MAX;
    }
    if (!strcmp(name, "ord_172")) { /* GetFileSize */
        if (r[1]) *(u32 *)ce_span(r[1], 4) = 0;
        return stream_for(r[0])->size;
    }
    if (!strcmp(name, "ord_170") && !args->s[4] && r[3]) { /* synchronous ReadFile */
        CeStream *s = stream_for(r[0]);
        u32 n = read_stream(s, r[1], r[2], 0);
        *(u32 *)ce_span(r[3], 4) = n;
        if (n == r[2] || s->pos >= s->size) return TRUE;
        ce_last_error = ERROR_READ_FAULT;
        return FALSE;
    }
    if (!strcmp(name, "ord_1118") || !strcmp(name, "ord_553")) {
        CeStream *s = stream_for(r[0]);
        port_log("Windows CE: closed stream at %u of %u bytes\n", s->pos, s->size);
        s->open = 0;
        return !strcmp(name, "ord_553");
    }
    if (!strcmp(name, "ord_1120")) {
        if (!r[1] || r[2] > UINT32_MAX / r[1]) return 0;
        return read_stream(stream_for(r[3]), r[0], r[1] * r[2], 0) / r[1];
    }
    if (!strcmp(name, "ord_1109")) {
        if ((s32)r[1] <= 0) return 0;
        u32 n = read_stream(stream_for(r[2]), r[0], r[1] - 1u, 1);
        if (!n && r[1] != 1) return 0;
        *(u8 *)ce_span(r[0] + n, 1) = 0;
        return r[0];
    }
    if (!strcmp(name, "ord_1130") || !strcmp(name, "ord_173")) {
        CeStream *s = stream_for(r[0]);
        int handle = !strcmp(name, "ord_173");
        if (handle && r[2]) return unsupported(imp, args);
        u32 origin = handle ? r[3] : r[2];
        if (origin > SEEK_END) return UINT32_MAX;
        int64_t pos = origin == SEEK_SET ? 0 : origin == SEEK_CUR ? s->pos : s->size;
        pos += (s32)r[1];
        if (pos < 0 || pos > UINT32_MAX) return UINT32_MAX;
        s->pos = (u32)pos;
        return handle ? s->pos : 0;
    }
    return unsupported(imp, args);
}
#endif
