/* A shader header the game made itself (Too Human's CreateVertexShader 82758848 and CreatePixelShader 82758480 run as guest code): the
 * container is copied into the header, a vertex shader's (type 6) at +0x368 with its microcode's address at +0x20, a pixel shader's
 * (type 7) at +0x28 with it at +0x18. Its key is a hash of the container's bytes
 * (tools/shader_convert.py, made_key), the name the offline pass gave its HLSL when it took it from the game's packs, so nothing here reads
 * microcode but to capture it. A key with no converted copy is logged once; with XB_SHADER_CAPTURE naming a folder, the container and
 * microcode go there for the next offline pass. 0 when the header holds no container */
/* A container's magic: 102a1100 pixel, 102a1101 vertex (0x40 on those compiled at run time); older XDK builds' (Full Auto, 2417) 102a0e00 and 102a0e01,
 * the same layout (tools/shader_decode.py container_at reads both) */
static int container_magic(u32 w)
{
    return w == 0x102A1111u || (w & ~0x41u) == 0x102A1100u || (w & ~0x41u) == 0x102A0E00u;
}

static u32 container_key(u32 c, u32 code, u32 h);

static u32 made_shader_key(u32 h)
{
    u32 c, code;
    static unsigned said_bad;
    if (!h) return 0;
    c = h + ((rd32(h) & 15) == 6 ? 0x368 : 0x28);
    code = rd32(h + ((rd32(h) & 15) == 6 ? 0x20 : 0x18));
    if ((rd32(h) & 15) < 6 || (rd32(h) & 15) > 7 || !container_magic(rd32(c))) {   /* 1 a vertex shader; 0x40 on those the game compiles at run time */
        if (said_bad++ < 16)
            port_log("d3d shader header %08x has no container: %08x %08x %08x %08x %08x %08x %08x %08x | +28 %08x %08x %08x %08x | +368 %08x %08x %08x %08x\n", h,
                rd32(h), rd32(h + 4), rd32(h + 8), rd32(h + 12), rd32(h + 16), rd32(h + 20), rd32(h + 24), rd32(h + 28),
                rd32(h + 0x28), rd32(h + 0x2c), rd32(h + 0x30), rd32(h + 0x34), rd32(h + 0x368), rd32(h + 0x36c), rd32(h + 0x370), rd32(h + 0x374));
        return 0;
    }
    return container_key(c, code, h);
}

/* XB_CONTAINER_KEPT (on by default; =0 every key hashed again; =check hashed again and compared, none differing is the proof): the hash of the
 * container at c and its microcode at code, kept while no page of either was written since (xb_mem_write_gen, asked before the bytes are read, so a
 * write while they are read is a later one). The game sets the same few hundred shaders every frame, each a hash of its container byte by byte */
typedef struct { u32 c, code, key, size, micro; unsigned long long gen, micro_gen; } KeptKey;

static u32 container_hash(u32 c, u32 code, u32 size, u32 micro)
{
    u32 i, key = 2166136261u;
    for (i = 0; i < size; i++) key = (key ^ rd8(c + i)) * 16777619u;
    for (i = 0; i < micro; i++) key = (key ^ rd8(code + i)) * 16777619u;
    return XB_MADE_SHADER | (key & ~XB_MADE_SHADER);
}

static u32 container_hash_kept(u32 c, u32 code, u32 size, u32 micro)   /* micro: the microcode's bytes the key takes in, 0 for a vertex shader */
{
    static int mode = -1;
    static volatile LONG64 asks, bad;
    static __declspec(thread) KeptKey kept[1024];
    KeptKey *e = &kept[((c * 2654435761u) ^ (code * 40503u)) >> 22];
    unsigned long long now = 0, micro_now = 0, top, micro_top = 0;
    u32 key;
    if (mode < 0) { const char *v = getenv("XB_CONTAINER_KEPT"); mode = v && v[0] == '0' ? 0 : v && v[0] == 'c' ? 2 : 1; }
    if (!mode) return container_hash(c, code, size, micro);
    top = xb_mem_write_gen(c, size, &now);
    if (micro && top != ~0ull) micro_top = xb_mem_write_gen(code, micro, &micro_now);
    if (top == ~0ull || micro_top == ~0ull) return container_hash(c, code, size, micro);
    if (e->key && e->c == c && e->code == code && e->size == size && e->micro == micro && top <= e->gen && micro_top <= e->micro_gen) {
        if (mode == 2) {
            LONG64 n = InterlockedIncrement64(&asks);
            if (container_hash(c, code, size, micro) != e->key && InterlockedIncrement64(&bad) <= 8) port_log("container check (XB_CONTAINER_KEPT): %08x kept as %08x, its bytes give another key\n", c, e->key);
            if (!(n & 0xffff)) port_log("container check (XB_CONTAINER_KEPT): %lld kept keys, %lld differ\n", n, bad);
        }
        return e->key;
    }
    key = container_hash(c, code, size, micro);
    e->c = c, e->code = code, e->size = size, e->micro = micro, e->gen = now, e->micro_gen = micro_now, e->key = key;
    return key;
}

/* The key of the container at c with its microcode at code (h the header that holds it, for the log; 0 for none): see made_shader_key. 0 when c is no container */
static u32 container_key(u32 c, u32 code, u32 h)
{
    static u32 said[1024];
    static unsigned said_n;
    u32 size, x, key, i;
    static const char *s_env;
    static volatile long s_env_read;   /* read once: getenv each draw cost 0.5 ms a gameplay frame */
    const char *dir;
    static char own[300];
    if (!s_env_read) s_env = getenv("XB_SHADER_CAPTURE"), s_env_read = 1;
    dir = s_env;
    /* Without XB_SHADER_CAPTURE the data folder's shader_capture keeps them, so every run (the user's too) gathers the shaders the game made that
     * the build has no copy of, and the next build converts them (the user's run of 2026-11-12: 9 such keys, 90,000 draws left black or missing,
     * one in the opening scene). XB_SHADER_CAPTURE=0 turns it off. A few KB a shader, each once */
    if (dir && dir[0] == '0' && !dir[1]) dir = 0;
    else if (!dir) {
        if (!own[0]) sprintf_s(own, sizeof own, "%s\\shader_capture", host_data_folder()), port_create_directory(own, 0);
        dir = own;
    }
    if (!container_magic(rd32(c))) return 0;
    size = rd32(c + 4);
    x = rd32(c + 8);
    key = container_hash_kept(c, code, size, rd8(c + 3) & 1 ? 0 : x);   /* a pixel shader's microcode too (tools/shader_decode.py made_key) */
    for (i = 0; i < said_n; i++)
        if (said[i] == key) return key;
    if (said_n < sizeof said / sizeof *said) said[said_n++] = key;
    if (xb_shader_find(key)) return key;
    port_log("d3d shader header %08x (container %08x): %s container %08x has no converted copy (%u bytes, microcode %u at %08x)\n", h, c, rd8(c + 3) & 1 ? "vertex" : "pixel", key, size, x, code);
    if (dir) {
        char path[260];
        FILE *f;
        sprintf_s(path, sizeof path, "%s/%08x.bin", dir, key);
        if (fopen_s(&f, path, "wb") == 0) {
            for (i = 0; i < size; i++) fputc(rd8(c + i), f);
            for (i = 0; i < x; i++) fputc(rd8(code + i), f);
            fclose(f);
        }
    }
    return key;
}

/* A shader the kit's create made (xb_d3d_res.h 821cd9a0, xb_d3d_draw.h 821cd7b8) from a container that is no row of the build's table by address: one the
 * game read at run time. Full Auto reads all of its shaders from vshaders.dat into one buffer and makes each from there, so by its first draw the address
 * holds another. Its row is the container's key, taken while the bytes are there, the microcode right after the container (as in the packs) */
static void made_from_container(u32 guest, u32 f)
{
    XbRes *r = find_res(guest);
    u32 key;
    if (!r || !f || xb_shader_find(f) || !container_magic(rd32(f))) return;
    key = container_key(f, f + rd32(f + 4), 0);
    if (key) r->arg[0] = key;
}
