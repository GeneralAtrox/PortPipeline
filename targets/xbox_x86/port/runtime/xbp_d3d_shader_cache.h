/* Shared disk store for Xbox D3D11 workers. The render thread never opens a shader file.
 * Only the worker making the requested shader reads it. Other titles cannot fill the live shader table. */
#include <d3dcompiler.h>
#include <wchar.h>
#include <stdlib.h>
#define SHADER_MAGIC 0x32535647u /* GVS2 */
#define SHADER_ABI 2u /* bump for changes to the converter contract not expressed in HLSL */
#define SHADER_LIMIT (32u << 20)
#define SHADER_FILES 512u
#define SHADER_MAX (4u << 20)

typedef struct ShaderFile {
    u32 magic, bytes;
    u64 key, checksum;
} ShaderFile;
static wchar_t s_shader_dir[MAX_PATH];
static u64 s_shader_seed;
static pD3DCompile s_compile;
static volatile LONG s_hits, s_compiles, s_rejected, s_render_compiles;
static DWORD s_render_tid;

static u64 shader_hash(u64 h, const void *p, size_t n)
{
    for (size_t i = 0; i < n; i++) h = (h ^ ((const u8 *)p)[i]) * 0x100000001B3ull;
    return h;
}

static u64 shader_key(const char *src, size_t n, const char *entry, const char *target, int debug)
{
    u64 key = shader_hash(s_shader_seed, entry, strlen(entry) + 1);
    key = shader_hash(key, target, strlen(target) + 1);
    key = shader_hash(key, &debug, sizeof debug);
    return shader_hash(key, src, n);
}

static void shader_path(wchar_t *path, u64 key)
{
    swprintf_s(path, MAX_PATH, L"%s\\%016llx.vsc", s_shader_dir, (unsigned long long)key);
}

/* Serialize prune and publish across workers and processes, including two games sharing userdata.
 * The lock is released by closing the handle, also on a crash. Readers can keep the old file open. */
static HANDLE shader_lock(void)
{
    wchar_t path[MAX_PATH];
    OVERLAPPED o = {0};
    swprintf_s(path, MAX_PATH, L"%s\\store.lock", s_shader_dir);
    HANDLE h = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS, 0, NULL);
    if (h != INVALID_HANDLE_VALUE && !LockFileEx(h, LOCKFILE_EXCLUSIVE_LOCK, 0, 1, 0, &o)) {
        CloseHandle(h);
        return INVALID_HANDLE_VALUE;
    }
    return h;
}

typedef struct ShaderAge { u64 key, bytes; FILETIME time; } ShaderAge;

static int shader_age(const void *a, const void *b)
{
    return CompareFileTime(&((const ShaderAge *)a)->time, &((const ShaderAge *)b)->time);
}

/* Oldest writes first. Include previous kit versions but never delete unrelated files.
 * Leave room for one new entry before publishing, even if the previous run was interrupted. */
static int shader_prune(u32 reserve)
{
    WIN32_FIND_DATAW d;
    wchar_t path[MAX_PATH];
    ShaderAge *list = NULL;
    size_t n = 0, cap = 0, removed = 0;
    u64 total = reserve;
    swprintf_s(path, MAX_PATH, L"%s\\*.vsc", s_shader_dir);
    HANDLE h = FindFirstFileW(path, &d);
    if (h == INVALID_HANDLE_VALUE) return GetLastError() == ERROR_FILE_NOT_FOUND;
    do {
        if ((d.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) ||
            wcsspn(d.cFileName, L"0123456789abcdefABCDEF") != 16 || _wcsicmp(d.cFileName + 16, L".vsc")) continue;
        if (n == cap) {
            cap = cap ? cap * 2 : 64;
            ShaderAge *more = (ShaderAge *)realloc(list, cap * sizeof *list);
            if (!more) {
                free(list);
                FindClose(h);
                return 0;
            }
            list = more;
        }
        list[n].key = _wcstoui64(d.cFileName, NULL, 16);
        list[n].time = d.ftLastWriteTime;
        list[n].bytes = ((u64)d.nFileSizeHigh << 32) | d.nFileSizeLow;
        total += list[n++].bytes;
    } while (FindNextFileW(h, &d));
    int ok = GetLastError() == ERROR_NO_MORE_FILES;
    FindClose(h);
    size_t max_files = SHADER_FILES - (reserve != 0);
    if (n > max_files || total > SHADER_LIMIT) {
        qsort(list, n, sizeof *list, shader_age);
        for (size_t i = 0; i < n && (n - removed > max_files || total > SHADER_LIMIT); i++) {
            shader_path(path, list[i].key);
            if (DeleteFileW(path)) {
                total -= list[i].bytes;
                removed++;
            }
        }
        port_log("d3d: pruned %zu cached shaders\n", removed);
    }
    free(list);
    return ok && n - removed <= max_files && total <= SHADER_LIMIT;
}

static int shader_init(void)
{
    HMODULE dll = LoadLibraryW(L"d3dcompiler_47.dll");
    if (!dll) return 0;
    s_compile = (pD3DCompile)(void *)GetProcAddress(dll, "D3DCompile");
    if (!s_compile) return 0;
    s_render_tid = GetCurrentThreadId();
    const IMAGE_DOS_HEADER *dos = (const IMAGE_DOS_HEADER *)dll;
    const IMAGE_NT_HEADERS *nt = (const IMAGE_NT_HEADERS *)((const u8 *)dll + dos->e_lfanew);
    u32 id[] = {SHADER_ABI, nt->FileHeader.TimeDateStamp, nt->OptionalHeader.SizeOfImage, nt->OptionalHeader.CheckSum};
    s_shader_seed = shader_hash(0xCBF29CE484222325ull, id, sizeof id);
    const char *data = host_data_folder();
    wchar_t w[MAX_PATH];
    if (data && *data && MultiByteToWideChar(CP_UTF8, 0, data, -1, w, MAX_PATH - 48) > 0) {
        swprintf_s(s_shader_dir, MAX_PATH, L"%s\\gv_cache", w);
        if (!CreateDirectoryW(s_shader_dir, NULL) && GetLastError() != ERROR_ALREADY_EXISTS) s_shader_dir[0] = 0;
    }
    return 1;
}

static void shader_save(u64 key, const void *code, u32 bytes)
{
    if (!s_shader_dir[0] || !bytes || bytes > SHADER_MAX) return;
    HANDLE lock = shader_lock();
    if (lock == INVALID_HANDLE_VALUE) return;
    ShaderFile info = {SHADER_MAGIC, bytes, key, shader_hash(key, code, bytes)};
    wchar_t path[MAX_PATH], tmp[MAX_PATH];
    shader_path(path, key);
    swprintf_s(tmp, MAX_PATH, L"%s\\store.tmp", s_shader_dir);
    if (shader_prune(bytes + (u32)sizeof info)) {
        HANDLE f = CreateFileW(tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
        if (f != INVALID_HANDLE_VALUE) {
            DWORD put;
            int ok = WriteFile(f, &info, sizeof info, &put, NULL) && put == sizeof info &&
                     WriteFile(f, code, bytes, &put, NULL) && put == bytes;
            CloseHandle(f);
            if (!ok || !MoveFileExW(tmp, path, MOVEFILE_REPLACE_EXISTING)) DeleteFileW(tmp);
        }
    }
    CloseHandle(lock);
}

static void *shader_load(u64 key, u32 *bytes)
{
    if (!s_shader_dir[0]) return NULL;
    wchar_t path[MAX_PATH];
    shader_path(path, key);
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return NULL;
    ShaderFile info;
    LARGE_INTEGER size;
    DWORD got;
    void *code = NULL;
    if (ReadFile(f, &info, sizeof info, &got, NULL) && got == sizeof info &&
        info.magic == SHADER_MAGIC && info.key == key && info.bytes && info.bytes <= SHADER_MAX &&
        GetFileSizeEx(f, &size) && size.QuadPart == (LONGLONG)(sizeof info + info.bytes)) {
        code = malloc(info.bytes);
        if (code && ReadFile(f, code, info.bytes, &got, NULL) && got == info.bytes &&
            shader_hash(key, code, info.bytes) == info.checksum) *bytes = info.bytes;
        else {
            free(code);
            code = NULL;
        }
    }
    CloseHandle(f);
    if (!code) InterlockedIncrement(&s_rejected);
    return code;
}

/* A rejected blob is a miss even when its checksum passed. Only publish a successful device creation. */
static HRESULT shader_create(const char *target, const void *code, u32 bytes, void *out)
{
    if (*target == 'v') return ID3D11Device_CreateVertexShader(g_gfx.dev, code, bytes, NULL, (ID3D11VertexShader **)out);
    if (*target == 'p') return ID3D11Device_CreatePixelShader(g_gfx.dev, code, bytes, NULL, (ID3D11PixelShader **)out);
    return ID3D11Device_CreateGeometryShader(g_gfx.dev, code, bytes, NULL, (ID3D11GeometryShader **)out);
}

static int shader_make(const char *src, const char *entry, const char *target, void *out, void **readback, u32 *length)
{
    static const D3D_SHADER_MACRO dbg[] = {{"GV_DEBUG", "1"}, {NULL, NULL}};
    size_t n = strlen(src);
    u64 key = shader_key(src, n, entry, target, readback != NULL);
    ULONGLONG start = GetTickCount64();
    u64 xt = GetCurrentThreadId() == s_render_tid ? xl_io_begin() : 0; /* the worker thread is not the tick's time */
    u32 bytes = 0;
    void *saved = shader_load(key, &bytes);
    const void *data = saved;
    ID3DBlob *code = NULL, *err = NULL;
    HRESULT hr = saved ? shader_create(target, saved, bytes, out) : E_FAIL;
    int hit = SUCCEEDED(hr);
    if (hit) InterlockedIncrement(&s_hits);
    else {
        if (saved) InterlockedIncrement(&s_rejected);
        InterlockedIncrement(&s_compiles);
        if (GetCurrentThreadId() == s_render_tid) InterlockedIncrement(&s_render_compiles);
        hr = s_compile(src, n, entry, readback ? dbg : NULL, NULL, entry, target, 0, 0, &code, &err);
        if (SUCCEEDED(hr)) {
            data = ID3D10Blob_GetBufferPointer(code);
            bytes = (u32)ID3D10Blob_GetBufferSize(code);
            hr = shader_create(target, data, bytes, out);
            if (SUCCEEDED(hr)) shader_save(key, data, bytes);
        }
    }
    if (SUCCEEDED(hr) && readback) {
        *readback = malloc(bytes);
        if (*readback) {
            memcpy(*readback, data, bytes);
            *length = bytes;
        }
    }
    port_log("d3d: shader %s %016llx %s in %llu ms on %s\n", entry, (unsigned long long)key,
             FAILED(hr) ? "failed" : hit ? "loaded" : "compiled", GetTickCount64() - start,
             GetCurrentThreadId() == s_render_tid ? "render thread" : "worker");
    if (FAILED(hr)) port_log("d3d: %s failed (%08lx) %.600s\n", entry, (unsigned long)hr,
                             err ? (const char *)ID3D10Blob_GetBufferPointer(err) : "");
    if (err) ID3D10Blob_Release(err);
    if (code) ID3D10Blob_Release(code);
    free(saved);
    xl_end(XL_SHADER, xt);
    return SUCCEEDED(hr);
}

static int shader_pair(const char *src, ID3D11VertexShader **vs, ID3D11PixelShader **ps)
{
    return shader_make(src, "vs_main", "vs_5_0", vs, NULL, NULL) && shader_make(src, "ps_main", "ps_5_0", ps, NULL, NULL);
}
