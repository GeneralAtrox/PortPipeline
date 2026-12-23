/* An XEX2 executable made into the image a play run loads (image.bin), for setup (x360_setup.h). The same steps as
 * tools/xex.py extract, written from the published XEX2 layout: the payload is decrypted (AES-128-CBC, zero IV, with
 * the title's file key, itself decrypted with a master key), expanded ("basic": runs of data then zeros; "normal":
 * LZX, x360_lzx.c), and each import slot is given the value the kit's loader expects (resolve_imports in xex.py:
 * a function's slot holds its thunk's address, a variable's the address of its own zeroed block at 0x7FFF8000 on).
 * Delta patches (title updates over a base file) are refused, as in xex.py. AES is Windows' own (CNG). */
#include <windows.h>
#include <bcrypt.h>
#include <stdlib.h>
#include <string.h>
#include "x360_setup.h"

#pragma comment(lib, "bcrypt.lib")

#define H_FILE_FORMAT 0x000003FFu
#define H_DELTA_PATCH 0x000005FFu
#define H_ENTRY_POINT 0x00010100u
#define H_IMPORT_LIBRARIES 0x000103FFu
#define KERNEL_VARS 0x7FFF8000u
#define KERNEL_VAR_SIZE 0x100u

static u32 be32(const u8 *p) { return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3]; }
static u16 be16(const u8 *p) { return (u16)(p[0] << 8 | p[1]); }
static void put_be32(u8 *p, u32 v) { p[0] = (u8)(v >> 24), p[1] = (u8)(v >> 16), p[2] = (u8)(v >> 8), p[3] = (u8)v; }

int xs_aes_decrypt(const u8 key[16], int cbc, u8 *data, size_t n)
{
    BCRYPT_KEY_HANDLE h = NULL;
    u8 iv[16] = {0};
    ULONG got = 0;
    int ok = n % 16 == 0 && n <= 0xFFFFFFF0u &&
             BCRYPT_SUCCESS(BCryptGenerateSymmetricKey(cbc ? BCRYPT_AES_CBC_ALG_HANDLE : BCRYPT_AES_ECB_ALG_HANDLE, &h, NULL, 0,
                                                       (PUCHAR)key, 16, 0));
    if (ok && n) ok = BCRYPT_SUCCESS(BCryptDecrypt(h, data, (ULONG)n, NULL, cbc ? iv : NULL, cbc ? 16 : 0, data, (ULONG)n, &got, 0)) && got == n;
    if (h) BCryptDestroyKey(h);
    return ok;
}

typedef struct {
    const u8 *d;
    size_t n;
    u32 pe, sec, count, image_size, load, entry, ff, imports;
    u16 encryption, compression;
} Xex;

static u32 header(const Xex *x, u32 key, int *found)
{
    for (u32 i = 0; i < x->count; i++)
        if (be32(x->d + 0x18 + 8 * i) == key) return *found = 1, be32(x->d + 0x1C + 8 * i);
    return *found = 0, 0;
}

static int parse(Xex *x, const u8 *d, size_t n, char *why, size_t cap)
{
    int found;
    memset(x, 0, sizeof *x);
    x->d = d, x->n = n;
    if (n < 0x18 || memcmp(d, "XEX2", 4)) return _snprintf_s(why, cap, _TRUNCATE, "default.xex is not an XEX2 file"), 0;
    x->pe = be32(d + 8), x->sec = be32(d + 0x10), x->count = be32(d + 0x14);
    if (x->count > 4096 || 0x18 + 8ull * x->count > n || x->sec + 0x184ull > n || x->pe > n)
        return _snprintf_s(why, cap, _TRUNCATE, "default.xex has a damaged header"), 0;
    x->image_size = be32(d + x->sec + 4), x->load = be32(d + x->sec + 0x110);
    header(x, H_DELTA_PATCH, &found);
    if (found) return _snprintf_s(why, cap, _TRUNCATE, "default.xex is a delta patch (a title update), not the game's own"), 0;
    x->entry = header(x, H_ENTRY_POINT, &found);
    x->imports = header(x, H_IMPORT_LIBRARIES, &found);
    if (!found) x->imports = 0;
    x->ff = header(x, H_FILE_FORMAT, &found);
    if (!found || x->ff + 8ull > n) return _snprintf_s(why, cap, _TRUNCATE, "default.xex has no file format header"), 0;
    x->encryption = be16(d + x->ff + 4), x->compression = be16(d + x->ff + 6);
    if (x->encryption > 1 || x->compression > 2)
        return _snprintf_s(why, cap, _TRUNCATE, "default.xex uses encryption %u, compression %u", x->encryption, x->compression), 0;
    if (!x->image_size || x->image_size > 0x10000000u) return _snprintf_s(why, cap, _TRUNCATE, "default.xex has an unusable image size"), 0;
    return 1;
}

/* The payload expanded into img (image_size bytes, zeroed past the data). 1, or 0 with why. */
static int expand(const Xex *x, const u8 *payload, size_t n, u8 *img, char *why, size_t cap)
{
    memset(img, 0, x->image_size);
    if (x->compression == 0) {
        memcpy(img, payload, n < x->image_size ? n : x->image_size);
        return 1;
    }
    u32 ff_size = be32(x->d + x->ff);
    if (x->ff + (u64)ff_size > x->n) return _snprintf_s(why, cap, _TRUNCATE, "default.xex has a damaged file format header"), 0;
    if (x->compression == 2) {
        if (ff_size < 36) return _snprintf_s(why, cap, _TRUNCATE, "default.xex has a damaged file format header"), 0;
        const u8 *f = x->d + x->ff;
        return xs_lzx_expand(payload, n, be32(f + 12), f + 16, be32(f + 8), img, x->image_size, why, cap);
    }
    size_t pos = 0, out = 0;
    for (u32 o = x->ff + 8; o + 8 <= x->ff + ff_size; o += 8) {
        u32 data = be32(x->d + o), zeros = be32(x->d + o + 4);
        if (pos + data > n) return _snprintf_s(why, cap, _TRUNCATE, "basic compression block runs past the end of the file"), 0;
        size_t take = out >= x->image_size ? 0 : data < x->image_size - out ? data : x->image_size - out;
        memcpy(img + out, payload + pos, take);
        pos += data, out += (size_t)data + zeros;
    }
    return 1;
}

/* The name_index'th library name of the import header's string table (xex.py: NUL-terminated, each 4-byte aligned). */
static void lib_name(const u8 *blob, u32 str_size, u32 index, char *out, size_t cap)
{
    u32 pos = 12, end = 12 + str_size;
    _snprintf_s(out, cap, _TRUNCATE, "lib%u", index);
    for (u32 i = 0; pos < end; i++) {
        u32 e = pos;
        while (e < end && blob[e]) e++;
        if (i == index) {
            _snprintf_s(out, cap, _TRUNCATE, "%.*s", (int)(e - pos), (const char *)blob + pos);
            return;
        }
        pos = (e + 4) & ~3u;
    }
}

/* A variable's value: a new block in the game's own image (recorded in vars), the game's block in a title DLL's. */
static int var_value(XsVars *vars, const char *lib, u16 ord, u32 *k, u32 *value)
{
    if (vars && vars->fixed) {
        for (unsigned i = 0; i < vars->n; i++)
            if (vars->v[i].ord == ord && !_stricmp(vars->v[i].lib, lib)) return *value = vars->v[i].value, 1;
        return 0;
    }
    *value = KERNEL_VARS + KERNEL_VAR_SIZE * (*k)++;
    if (!vars) return 1;
    if (vars->n == vars->cap) {
        XsVar *grown = (XsVar *)realloc(vars->v, (vars->cap * 2 + 16) * sizeof *grown);
        if (!grown) return 0;
        vars->v = grown, vars->cap = vars->cap * 2 + 16;
    }
    XsVar *v = &vars->v[vars->n++];
    strncpy_s(v->lib, sizeof v->lib, lib, _TRUNCATE);
    v->ord = ord, v->value = *value;
    return 1;
}

/* The import records' slots given their values, in xex.py's order: libraries in turn, each one's ordinals by first
 * record. 1, or 0 with why. */
static int resolve_imports(const Xex *x, u8 *img, XsVars *vars, char *why, size_t cap)
{
    if (!x->imports) return 1;
    const u8 *blob = x->d + x->imports;
    if (x->imports + 12ull > x->n) return _snprintf_s(why, cap, _TRUNCATE, "default.xex has a damaged import header"), 0;
    u32 total = be32(blob), str_size = be32(blob + 4), count = be32(blob + 8), k = 0, o = 12 + str_size;
    if (x->imports + (u64)total > x->n || o > total) return _snprintf_s(why, cap, _TRUNCATE, "default.xex has a damaged import header"), 0;
    for (u32 lib = 0; lib < count; lib++) {
        if (o + 0x28 > total) return _snprintf_s(why, cap, _TRUNCATE, "default.xex has a damaged import header"), 0;
        u32 size = be32(blob + o), nrec = be16(blob + o + 0x26);
        if (size < 0x28 || o + (u64)size > total || 0x28 + 4ull * nrec > size)
            return _snprintf_s(why, cap, _TRUNCATE, "default.xex has a damaged import library"), 0;
        u32 *slot = (u32 *)calloc(nrec + 1, sizeof(u32)), *thunk = (u32 *)calloc(nrec + 1, sizeof(u32));
        u16 *ord = (u16 *)calloc(nrec + 1, sizeof(u16));
        u32 n = 0, ok = slot && thunk && ord, value;
        char lib_text[40];
        lib_name(blob, str_size, be16(blob + o + 0x24), lib_text, sizeof lib_text);
        for (u32 r = 0; ok && r < nrec; r++) {
            u32 addr = be32(blob + o + 0x28 + 4 * r), at = addr - x->load;
            if (addr < x->load || at + 4ull > x->image_size) { ok = 0; break; }
            u32 v = be32(img + at), kind = v >> 24, i = 0;
            while (i < n && ord[i] != (u16)v) i++;
            if (i == n) ord[n++] = (u16)v;
            if (kind == 0) slot[i] = addr;
            else if (kind == 1) thunk[i] = addr;
            else ok = 0;
        }
        for (u32 i = 0; ok && i < n; i++) {
            if (!slot[i]) continue;
            if (thunk[i]) value = thunk[i];
            else if (!var_value(vars, lib_text, ord[i], &k, &value)) {
                _snprintf_s(why, cap, _TRUNCATE, "it imports %s variable %u, which the game's own executable does not", lib_text, ord[i]);
                free(slot), free(thunk), free(ord);
                return 0;
            }
            put_be32(img + (slot[i] - x->load), value);
        }
        free(slot), free(thunk), free(ord);
        if (!ok) return _snprintf_s(why, cap, _TRUNCATE, "default.xex has an import record it cannot place"), 0;
        o += size;
    }
    return 1;
}

int xs_xex_image(const u8 *xex, size_t n, const u8 (*keys)[16], int nkeys, u8 **img, u32 *size, u32 *entry, u32 *load,
                 XsVars *vars, char *why, size_t cap)
{
    Xex x;
    *img = NULL;
    if (!parse(&x, xex, n, why, cap)) return 5;
    size_t len = n - x.pe;
    if (x.encryption) len -= len % 16; /* xex.py decrypts and keeps the whole 16-byte blocks only */
    u8 *payload = (u8 *)malloc(len ? len : 1), *out = (u8 *)malloc(x.image_size);
    int tries = x.encryption ? nkeys : 1, code = 5;
    if (!payload || !out) {
        _snprintf_s(why, cap, _TRUNCATE, "out of memory");
        code = 1, tries = 0;
    }
    for (int t = 0; t < tries; t++) {
        memcpy(payload, xex + x.pe, len);
        if (x.encryption) {
            u8 session[16];
            memcpy(session, xex + x.sec + 0x150, 16);
            if (!xs_aes_decrypt(keys[t], 0, session, 16) || !xs_aes_decrypt(session, 1, payload, len)) {
                _snprintf_s(why, cap, _TRUNCATE, "AES decryption failed");
                break;
            }
        }
        if (!expand(&x, payload, len, out, why, cap)) {
            if (x.compression == 2 && t + 1 < tries) continue; /* a wrong key shows as a failed block SHA-1 */
            break;
        }
        if (out[0] != 'M' || out[1] != 'Z') {
            _snprintf_s(why, cap, _TRUNCATE, "the decrypted image does not start with MZ (wrong key or a damaged file)");
            continue;
        }
        if (!resolve_imports(&x, out, vars, why, cap)) break;
        *img = out, *size = x.image_size, *entry = x.entry, *load = x.load;
        out = NULL, code = 0;
        break;
    }
    free(payload);
    free(out);
    return code;
}
