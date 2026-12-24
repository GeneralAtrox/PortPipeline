/* A scene dump as one archive (scene_bundle.h). */
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include "scene_bundle.h"
#include "console.h"
#include "host.h"
#include "scene_host.h"
#include "scene_json.h"
#include "scene_redact.h"
#include "zip_write.h"

#define PATH_N 600u
#define ITEMS 40u

void host_notice(const char *utf8);

enum { IT_MEM, IT_SCRUB, IT_FILE, IT_TEXT, IT_LOG, IT_FRAME };
typedef struct Item {
    char entry[72], path[PATH_N];
    char *data;
    size_t n;
    u32 max;
    int what;
} Item;

struct SceneBundle {
    int kind, whole;
    u32 vb, frame, items;
    char path[PATH_N], staging[PATH_N], utc[24];
    const char *cap[CAP_COUNT];
    Item item[ITEMS];
    char *clip;
    ZipWriter *zip;
    Json files, omitted, cut; /* the manifest's lists, as the entries go in */
    u32 frame_start;
};

static HANDLE g_worker;
static volatile LONG g_busy;

SceneBundle *bundle_begin(int kind, const char *dir, const char *stamp, u32 vb, u32 frame)
{
    SceneBundle *b = (SceneBundle *)calloc(1, sizeof *b);
    SYSTEMTIME t;
    char at[24] = "";
    if (!b) return NULL;
    b->kind = kind, b->vb = vb, b->frame = frame;
    if (vb != ~0u) sprintf_s(at, sizeof at, "-v%06u", vb);
    for (int n = 1; n < 100; n++) { /* two of one moment */
        char again[8] = "";
        if (n > 1) sprintf_s(again, sizeof again, "_%d", n);
        _snprintf_s(b->path, sizeof b->path, _TRUNCATE, "%s\\%s%s%s%s%s.zip", dir, kind == BUNDLE_CRASH ? "crash-" : "", stamp,
                    at, kind == BUNDLE_HISTORY ? "-hist" : "", again);
        if (port_file_attributes(b->path) == INVALID_FILE_ATTRIBUTES) break;
    }
    GetSystemTime(&t);
    sprintf_s(b->utc, sizeof b->utc, "%04u-%02u-%02uT%02u:%02u:%02uZ", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    for (int i = 0; i < CAP_COUNT; i++) b->cap[i] = "not_applicable";
    return b;
}

const char *bundle_path(const SceneBundle *b) { return b->path; }

void bundle_cap(SceneBundle *b, int cap, const char *word)
{
    if (b) b->cap[cap] = word;
}

void bundle_staging(SceneBundle *b, const char *dir)
{
    if (b) strcpy_s(b->staging, sizeof b->staging, dir);
}

static Item *add(SceneBundle *b, int what, const char *entry, const char *path)
{
    if (!b || b->items >= ITEMS) return NULL;
    Item *it = &b->item[b->items++];
    it->what = what;
    strncpy_s(it->entry, sizeof it->entry, entry, _TRUNCATE);
    if (path) strncpy_s(it->path, sizeof it->path, path, _TRUNCATE);
    return it;
}

void bundle_mem(SceneBundle *b, const char *entry, char *data, size_t n, int text)
{
    Item *it = data ? add(b, text ? IT_SCRUB : IT_MEM, entry, NULL) : NULL;
    if (it) it->data = data, it->n = n;
    else free(data);
}

void bundle_file(SceneBundle *b, const char *entry, const char *path, u32 max)
{
    Item *it = add(b, IT_FILE, entry, path);
    if (it) it->max = max;
}

void bundle_text(SceneBundle *b, const char *entry, const char *path) { add(b, IT_TEXT, entry, path); }

void bundle_log(SceneBundle *b, const char *entry, const char *path, u32 tail)
{
    Item *it = add(b, IT_LOG, entry, path);
    if (it) it->max = tail;
}

void bundle_frame(SceneBundle *b, const char *dir) { add(b, IT_FRAME, "frame/", dir); }

/* ---- packing: all of it on whichever thread packs ---- */

static void left_out(SceneBundle *b, const char *entry, const char *why)
{
    json_put(&b->omitted, b->omitted.n ? ",\n    {\"path\":" : "\n    {\"path\":");
    json_str(&b->omitted, entry, 200);
    json_put(&b->omitted, ",\"why\":");
    json_str(&b->omitted, why, 200);
    json_put(&b->omitted, "}");
}

static void cut_short(SceneBundle *b, const char *entry, u64 bytes, const char *rule)
{
    json_put(&b->cut, b->cut.n ? ",\n    {\"path\":" : "\n    {\"path\":");
    json_str(&b->cut, entry, 200);
    json_f(&b->cut, ",\"bytes_left_out\":%llu,\"rule\":", bytes);
    json_str(&b->cut, rule, 200);
    json_put(&b->cut, "}");
}

static void listed(SceneBundle *b, const char *entry, const ZipEntryStat *s)
{
    json_put(&b->files, b->files.n ? ",\n    {\"path\":" : "\n    {\"path\":");
    json_str(&b->files, entry, 200);
    json_f(&b->files, ",\"bytes\":%u,\"compressed_bytes\":%u,\"method\":\"%s\",\"crc32\":\"%08x\"}", s->bytes, s->packed,
           s->stored ? "store" : "deflate", s->crc);
}

static int put_mem(SceneBundle *b, const char *entry, const void *data, size_t n)
{
    ZipEntryStat s;
    if (!zip_add_mem(b->zip, entry, data, n, 0, &s)) {
        left_out(b, entry, "it could not be added");
        return 0;
    }
    listed(b, entry, &s);
    return 1;
}

static int ends(const char *s, const char *with)
{
    size_t a = strlen(s), n = strlen(with);
    return a >= n && !_stricmp(s + a - n, with);
}

static u64 size_of(const char *path) /* ~0: no such file */
{
    WIN32_FILE_ATTRIBUTE_DATA d = {0};
    wchar_t *w = port_wide(path);
    int ok = w && GetFileAttributesExW(w, GetFileExInfoStandard, &d) && !(d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY);
    free(w);
    return ok ? (u64)d.nFileSizeHigh << 32 | d.nFileSizeLow : ~0ull;
}

/* max: this entry's bytes at most. What is packed already (a state, a PNG) must fit as it is; the rest shrinks. */
static int put_file(SceneBundle *b, const char *entry, const char *path, u32 max)
{
    ZipEntryStat s;
    int packed = ends(entry, ".state") || ends(entry, ".png");
    u64 n = size_of(path);
    if (n == ~0ull) {
        left_out(b, entry, "the file is not there");
        return 0;
    }
    if (n > max || zip_size(b->zip) + (packed ? n : n / 4) > SCENE_ZIP_MAX) {
        cut_short(b, entry, n, n > max ? "over this entry's limit" : "over the bundle's limit");
        return 0;
    }
    if (!zip_add_file(b->zip, entry, path, packed, &s)) {
        left_out(b, entry, "refused by name, or it could not be read");
        return 0;
    }
    listed(b, entry, &s);
    return 1;
}

static int put_frame_file(SceneBundle *b, const char *dir, const char *name)
{
    char path[PATH_N], entry[200];
    int blob = !ends(name, ".png") && !ends(name, ".bmp") && strcmp(name, "summary.json") && strcmp(name, "frame.jsonl");
    int always = !strcmp(name, "summary.json") || !strcmp(name, "frame.jsonl") || !strcmp(name, "final.png");
    _snprintf_s(path, sizeof path, _TRUNCATE, "%s\\%s", dir, name);
    _snprintf_s(entry, sizeof entry, _TRUNCATE, blob ? "frame/blobs/%s" : "frame/%s", name);
    u64 n = size_of(path);
    if (!always && n != ~0ull && zip_size(b->zip) - b->frame_start + (blob ? n / 4 : n) > SCENE_FRAME_MAX) {
        cut_short(b, entry, n, "over the frame's limit");
        return 0;
    }
    return put_file(b, entry, path, ZIP_ENTRY_MAX);
}

/* The numbers, the records and the final picture first; then the passes and the console's own data while there is room. */
static void put_frame(SceneBundle *b, const char *dir)
{
    char path[PATH_N], name[MAX_PATH * 3];
    WIN32_FIND_DATAW d = {0};
    b->frame_start = zip_size(b->zip);
    if (!put_frame_file(b, dir, "summary.json")) {
        if (!strcmp(b->cap[CAP_FRAME], "captured")) b->cap[CAP_FRAME] = "failed";
        return;
    }
    put_frame_file(b, dir, "frame.jsonl");
    _snprintf_s(path, sizeof path, _TRUNCATE, "%s\\final.png", dir);
    put_frame_file(b, dir, size_of(path) != ~0ull ? "final.png" : "final.bmp"); /* both: one picture twice */
    for (int blobs = 0; blobs < 2; blobs++) {
        _snprintf_s(path, sizeof path, _TRUNCATE, "%s\\*", dir);
        wchar_t *w = port_wide(path);
        HANDLE h = w ? FindFirstFileW(w, &d) : INVALID_HANDLE_VALUE;
        free(w);
        if (h == INVALID_HANDLE_VALUE) return;
        do {
            if (d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            port_utf8(d.cFileName, name, sizeof name);
            if (!strcmp(name, "summary.json") || !strcmp(name, "frame.jsonl") || !strncmp(name, "final.", 6)) continue;
            if (!ends(name, ".png") == blobs) put_frame_file(b, dir, name);
        } while (FindNextFileW(h, &d));
        FindClose(h);
    }
}

static char *item_text(const Item *it, u32 *n, u32 *cut)
{
    if (it->what == IT_SCRUB) return scene_redact_text(it->data, it->n, n);
    if (it->what == IT_TEXT) return scene_redact_file(it->path, 1u << 20, n);
    if (!it->max) return scene_redact_log(it->path, 4u << 20, n, cut);
    u32 got = 0;
    u64 all = size_of(it->path);
    char *raw = scene_redact_allow_path(it->path) ? scene_read_file(it->path, it->max, &got) : NULL;
    char *text = raw ? scene_redact_text(raw, got, n) : NULL;
    if (all != ~0ull && all > got) *cut = (u32)(all - got);
    free(raw);
    return text;
}

static void put_item(SceneBundle *b, Item *it)
{
    if (it->what == IT_MEM) put_mem(b, it->entry, it->data, it->n);
    else if (it->what == IT_FRAME) put_frame(b, it->path);
    else if (it->what == IT_FILE) {
        if (!put_file(b, it->entry, it->path, it->max) && ends(it->entry, ".state")) b->cap[CAP_STATE] = "budget_exceeded";
    } else {
        u32 n = 0, cut = 0;
        char *text = item_text(it, &n, &cut);
        if (!text) left_out(b, it->entry, "the file is not there, or it may not be shared");
        else if (put_mem(b, it->entry, text, n) && cut) cut_short(b, it->entry, cut, "a long log keeps its start, its faults and its end");
        free(text);
    }
    free(it->data);
    it->data = NULL;
}

static void manifest(SceneBundle *b)
{
    static const char *const kinds[] = {"live_gameplay", "paused_menu", "scrub_history", "stopped_crash"};
    static const char *const caps[CAP_COUNT] = {"save_state", "frame_capture", "pixel_id", "audio_wav", "hitch_ring", "input_ptrec",
                                                "crash_minidump"};
    Json j = {0};
    json_f(&j, "{\n  \"schema\": \"pg_agent_bundle_v1\",\n  \"schema_rev\": 1,\n  \"bundle_kind\": \"%s\",\n  \"created_utc\": \"%s\",\n"
               "  \"console\": \"%s\",\n  \"game_id\": null,\n  \"game_title\": ", kinds[b->kind], b->utc, port_console.id);
    json_str(&j, port_console.game, 128);
    json_put(&j, ",\n  \"version\": ");
    json_str(&j, port_console.version, 256);
    if (b->vb == ~0u) json_put(&j, ",\n  \"vblank\": null,\n  \"frame\": null");
    else json_f(&j, ",\n  \"vblank\": %u,\n  \"frame\": %u", b->vb, b->frame);
    json_put(&j, ",\n  \"capabilities\": {");
    for (int i = 0; i < CAP_COUNT; i++) json_f(&j, "%s\n    \"%s\": \"%s\"", i ? "," : "", caps[i], b->cap[i]);
    json_put(&j, "\n  },\n  \"omissions\": [");
    json_put(&j, b->omitted.p ? b->omitted.p : "");
    json_put(&j, "],\n  \"truncations\": [");
    json_put(&j, b->cut.p ? b->cut.p : "");
    json_put(&j, "],\n  \"files\": [");
    json_put(&j, b->files.p ? b->files.p : "");
    json_put(&j, "\n  ]\n}\n");
    u32 n = 0;
    char *text = j.p ? scene_redact_text(j.p, j.n, &n) : NULL;
    ZipEntryStat s;
    b->whole = text && zip_add_mem(b->zip, "manifest.json", text, n, 0, &s);
    free(text);
    free(j.p);
}

/* The files of a folder this dump made, then the folder. Its frame's folder is one level down. */
static void drop_folder(const char *dir, int depth)
{
    char path[PATH_N], name[MAX_PATH * 3];
    WIN32_FIND_DATAW d = {0};
    if (!strstr(dir, "\\.staging_")) return; /* nothing else is ever deleted here */
    _snprintf_s(path, sizeof path, _TRUNCATE, "%s\\*", dir);
    wchar_t *w = port_wide(path);
    HANDLE h = w ? FindFirstFileW(w, &d) : INVALID_HANDLE_VALUE;
    free(w);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (!wcscmp(d.cFileName, L".") || !wcscmp(d.cFileName, L"..")) continue;
            port_utf8(d.cFileName, name, sizeof name);
            _snprintf_s(path, sizeof path, _TRUNCATE, "%s\\%s", dir, name);
            if (!(d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) port_delete_file(path);
            else if (depth) drop_folder(path, depth - 1);
        } while (FindNextFileW(h, &d));
        FindClose(h);
    }
    if ((w = port_wide(dir)) != NULL) RemoveDirectoryW(w);
    free(w);
}

static int pack(SceneBundle *b)
{
    char tmp[PATH_N + 8], note[300];
    ULONGLONG t0 = GetTickCount64();
    u32 bytes = 0;
    int ok = 0, clip = 0;
    sprintf_s(tmp, sizeof tmp, "%s.tmp", b->path);
    if ((b->zip = zip_open(tmp)) != NULL) {
        for (u32 i = 0; i < b->items; i++) put_item(b, &b->item[i]);
        manifest(b);
        if (b->whole) ok = zip_close_atomic(b->zip, b->path);
        else zip_abort(b->zip);
    }
    if (ok) bytes = (u32)size_of(b->path);
    if (ok && b->staging[0]) drop_folder(b->staging, 1);
    if (ok && b->clip) {
        Json j = {0};
        json_put(&j, "Bundle: ");
        json_put(&j, b->path);
        json_f(&j, " (%.1f MB)\n", bytes / 1048576.0);
        json_put(&j, b->clip);
        clip = j.p && scene_clipboard_bundle(j.p, b->path);
        free(j.p);
    }
    const char *name = strrchr(b->path, '\\');
    name = name ? name + 1 : b->path;
    if (ok)
        port_log("scene: bundle %s (%u bytes, %llu ms)%s\n", b->path, bytes, GetTickCount64() - t0,
                 !b->clip ? "" : clip ? ", copied to the clipboard" : ", NOT copied to the clipboard");
    else port_log("scene: cannot write the bundle %s%s%s\n", b->path, b->staging[0] ? "; its files stay in " : "", b->staging);
    _snprintf_s(note, sizeof note, _TRUNCATE, ok ? clip ? "Copied agent bundle %s" : "Saved agent bundle %s" : "Could not save %s", name);
    host_notice(note);
    for (u32 i = 0; i < b->items; i++) free(b->item[i].data);
    free(b->files.p), free(b->omitted.p), free(b->cut.p), free(b->clip);
    free(b);
    return ok;
}

static DWORD WINAPI worker(LPVOID b)
{
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    pack((SceneBundle *)b);
    InterlockedExchange(&g_busy, 0);
    return 0;
}

int bundle_finish(SceneBundle *b, const char *clip, int async)
{
    if (!b) return 0;
    b->clip = clip ? _strdup(clip) : NULL;
    if (async && !InterlockedCompareExchange(&g_busy, 1, 0)) {
        if (g_worker) CloseHandle(g_worker);
        g_worker = CreateThread(NULL, 0, worker, b, 0, NULL);
        if (g_worker) return 1;
        InterlockedExchange(&g_busy, 0);
    }
    return pack(b);
}

int bundle_busy(void) { return g_busy != 0; }

void bundle_wait(u32 ms)
{
    if (g_busy && g_worker) WaitForSingleObject(g_worker, ms);
}
