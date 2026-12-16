/* Stream the exact directory and padded payloads through SHA-256 before publication. */
#include <windows.h>
#include <bcrypt.h>
#include <stdlib.h>
#include <string.h>
#include "path_utf8.h"
#include "qa_snapshot.h"
#pragma comment(lib, "bcrypt.lib")

typedef char QaSizes[(sizeof(QaSnapHeader) == 64 && sizeof(QaSnapChunk) == 32) ? 1 : -1];
struct QaSnapshot {
    QaSnapHeader h;
    QaSnapChunk *entries;
    uint32_t used;
    int failed;
    FILE *file;
    char *path, *pending;
};

void qa_snapshot_abort(QaSnapshot *w)
{
    if (!w) return;
    if (w->file) {
        fclose(w->file);
        port_delete_file(w->pending);
    }
    free(w->path);
    free(w->pending);
    free(w->entries);
    free(w);
}

QaSnapshot *qa_snapshot_open(const char *path, QaSnapHeader h)
{
    if (!path || !*path || !h.chunk_count || h.chunk_count > 65536 ||
        !h.console_id || h.console_id > QA_CON_SAT ||
        !(h.tier == QA_SNAP_TIER_MACHINE ? !h.frame_span :
          h.tier == QA_SNAP_TIER_GPUPACK && h.frame_span)) return NULL;
    QaSnapshot *w = calloc(1, sizeof *w);
    if (!w) return NULL;
    memcpy(h.magic, QA_SNAP_MAGIC, 8);
    h.version = QA_SNAP_VERSION;
    h.reserved[0] = h.reserved[1] = 0;
    w->h = h;
    size_t cap = strlen(path) + 32;
    w->path = _strdup(path);
    w->pending = malloc(cap);
    w->entries = calloc(h.chunk_count, sizeof *w->entries);
    if (w->path && w->pending && w->entries) {
        snprintf(w->pending, cap, "%s.%lu.tmp", path, GetCurrentProcessId());
        w->file = port_fopen(w->pending, "w+b");
        if (w->file && !_fseeki64(w->file, sizeof h + h.chunk_count * sizeof *w->entries, SEEK_SET))
            return w;
    }
    qa_snapshot_abort(w);
    return NULL;
}

static int align_chunk(QaSnapshot *w)
{
    if (!w->used) return 1;
    QaSnapChunk *c = &w->entries[w->used - 1];
    __int64 end = _ftelli64(w->file);
    if (end < 0 || (uint64_t)end <= c->file_offset || (uint64_t)end - c->file_offset > UINT32_MAX)
        return 0;
    c->raw_bytes = c->stored_bytes = (uint32_t)((uint64_t)end - c->file_offset);
    static const unsigned char zeros[16] = {0};
    size_t pad = (16u - (c->raw_bytes & 15u)) & 15u;
    return fwrite(zeros, 1, pad, w->file) == pad && !ferror(w->file);
}

FILE *qa_snapshot_begin(QaSnapshot *w, const char *tag, uint16_t region)
{
    if (!w || w->failed) return NULL;
    w->failed = 1;
    if (!tag || !*tag || strlen(tag) > 8 || w->used >= w->h.chunk_count || !align_chunk(w)) return NULL;
    QaSnapChunk *c = &w->entries[w->used];
    memcpy(c->tag, tag, strlen(tag));
    for (uint32_t i = 0; i < w->used; i++)
        if (region == w->entries[i].region_id && !memcmp(c->tag, w->entries[i].tag, 8)) return NULL;
    __int64 pos = _ftelli64(w->file);
    if (pos < 0) return NULL;
    c->sub_version = 1;
    c->region_id = region;
    c->file_offset = (uint64_t)pos;
    w->used++;
    w->failed = 0;
    return w->file;
}

int qa_snapshot_add(QaSnapshot *w, const char *tag, uint16_t region, const void *bytes, uint32_t size)
{
    FILE *f = qa_snapshot_begin(w, tag, region);
    if (!f) return 0;
    w->failed = !bytes || !size || fwrite(bytes, 1, size, f) != size;
    return !w->failed;
}

static int seal(FILE *f, uint64_t length)
{
    BCRYPT_ALG_HANDLE alg = NULL;
    BCRYPT_HASH_HANDLE hash = NULL;
    unsigned char buffer[65536], digest[32];
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, NULL, 0) < 0) return 0;
    int ok = BCryptCreateHash(alg, &hash, NULL, 0, NULL, 0, 0) >= 0 && !_fseeki64(f, 0, SEEK_SET);
    while (ok && length) {
        ULONG n = length < sizeof buffer ? (ULONG)length : (ULONG)sizeof buffer;
        ok = fread(buffer, 1, n, f) == n && BCryptHashData(hash, buffer, n, 0) >= 0;
        length -= n;
    }
    ok = ok && BCryptFinishHash(hash, digest, sizeof digest, 0) >= 0 &&
         !_fseeki64(f, 0, SEEK_END) && fwrite(digest, sizeof digest, 1, f) == 1;
    if (hash) BCryptDestroyHash(hash);
    BCryptCloseAlgorithmProvider(alg, 0);
    return ok;
}

int qa_snapshot_finish(QaSnapshot *w)
{
    if (!w) return 0;
    FILE *f = w->file;
    int ok = !w->failed && w->used == w->h.chunk_count && align_chunk(w);
    __int64 size = _ftelli64(f);
    w->h.total_bytes = (uint64_t)size + 32;
    ok = ok && size > 0 && !_fseeki64(f, 0, SEEK_SET) && fwrite(&w->h, sizeof w->h, 1, f) == 1 &&
         fwrite(w->entries, sizeof *w->entries, w->used, f) == w->used && seal(f, (uint64_t)size);
    if (fclose(f)) ok = 0;
    w->file = NULL;
    ok = ok && port_move_file(w->pending, w->path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
    if (!ok) port_delete_file(w->pending);
    qa_snapshot_abort(w);
    return ok;
}
