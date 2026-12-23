/* XB_WATCH: guest byte addresses in hex, comma apart; each change at a frame goes in the log. How a test run sees a state machine move. An address can
 * follow pointers: 833332e0>573 is the byte at 0x573 past the pointer stored at 833332e0, and each further >N follows the word there the same way
 * (a field of an object the game allocated). A null pointer on the way logs as null */
static u32 watch_at(const char *p, char **end)
{
    u32 at = (u32)strtoul(p, end, 16);
    while (**end == '>' && at) {
        u32 ptr = rd32(at);
        at = ptr < 0x10000u ? 0 : ptr + (u32)strtoul(*end + 1, end, 16);
        if (!at) while (**end && **end != ',' && **end != '/') (*end)++;
    }
    return at;
}

u32 xb_watch_resolve(const char *p)
{
    char *end;
    return watch_at(p, &end);
}

/* XB_PEEK: the same addresses as XB_WATCH, each with /<bytes in hex>, shown as words at every XB_SAMPLE line: the records a waiting state machine reads */
void xb_peek_dump(void)
{
    const char *p = getenv("XB_PEEK");
    while (p && *p) {
        char *end, line[600];
        const char *name = p;
        u32 at = watch_at(p, &end), n = 0x20, i;
        int k;
        if (*end == '/') n = (u32)strtoul(end + 1, &end, 16);
        if (n > 0x200) n = 0x200;
        k = sprintf_s(line, sizeof line, "peek %.*s = %08x:", (int)(end - name), name, at);
        for (i = 0; at && i < n && k > 0 && k < (int)sizeof line - 12; i += 4) k += sprintf_s(line + k, sizeof line - k, "%s%08x", i % 32 ? " " : (i ? " | " : " "), rd32(at + i));
        port_log("%s\n", line);
        p = *end ? end + 1 : end;
    }
}

/* XB_POKE: diagnostic only, chain=value pairs comma apart (chains as XB_WATCH). At every frame a word that resolves and differs is set to the value and
 * the change logged once per address: a test that a stuck flag is the only thing holding a state machine. Never set in play runs */
static void poke_poll(void)
{
    static u32 done[16];
    const char *p = getenv("XB_POKE");
    unsigned i = 0;
    while (p && *p && i < 16) {
        char *end;
        u32 at = watch_at(p, &end), v;
        while (*end && *end != '=' && *end != ',') end++;
        v = *end == '=' ? (u32)strtoul(end + 1, &end, 16) : 0;
        if (at && rd32(at) != v) {
            if (done[i] != at) port_log("poke frame %u %08x: %08x -> %08x\n", s_frame, at, rd32(at), v), done[i] = at;
            wr32(at, v);
        }
        while (*end && *end != ',') end++;
        p = *end ? end + 1 : end;
        i++;
    }
}

static void watch_poll(void)
{
    static int last[32];
    const char *p = getenv("XB_WATCH");
    int i = 0;
    poke_poll();
    if (!p) return;
    while (*p && i < 32) {
        char *end;
        const char *name = p;
        u32 at = watch_at(p, &end);
        int now;
        while (*end && *end != ',') end++;
        now = at ? rd8(at) : -1;
        if (s_frame == 0 || last[i] != now) {
            if (now < 0) port_log("watch frame %u %.*s: null\n", s_frame, (int)(end - name), name);
            else port_log("watch frame %u %.*s: %02x\n", s_frame, (int)(end - name), name, now);
        }
        last[i++] = now;
        p = *end ? end + 1 : end;
    }
}

/* XB_INTERVAL=1: each Swap is paced by the presentation interval the game asked for (2: every second blank, 30 a second), as on the
 * console; unset or 0: every Swap to the next 1/60 s, as before. For the 30-against-60 speed checks and the rate census */
u32 xb_present_per(void)
{
    static int on = -1;
    static u32 said;
    u32 v = s_mode.interval & 0x7fffffffu, per;
    if (on < 0) on = getenv("XB_INTERVAL") && atoi(getenv("XB_INTERVAL")) > 0;
    if (!on) return 1u;
    per = v == 2u ? 2u : v == 4u ? 3u : v == 8u ? 4u : 1u;
    if (said != per + 1u) port_log("XB_INTERVAL: interval %x paced as %u blanks a Swap\n", s_mode.interval, per), said = per + 1u;
    return per;
}

/* XB_RATE=addr:type,... (f f32, d f64, w u32; up to 8): read at every Swap on the real clock. Once a second of host time the log gets
 * "rate", the host seconds, the Swap count and per word its value and (f, d) the sum of its values over the Swaps: the game's own clock
 * against the real one. Read only; nothing without XB_RATE */
void xb_rate_tick(void)
{
    static int n = -1;
    static u32 at[8];
    static char ty[8];
    static double sum[8];
    static LONGLONG t0, last, hz;
    static unsigned long long swaps;
    LARGE_INTEGER q;
    double v[8];
    int i;
    if (n < 0) {
        const char *p = getenv("XB_RATE");
        char *e;
        for (n = 0; p && *p && n < 8; n++) {
            at[n] = (u32)strtoul(p, &e, 16);
            ty[n] = *e == ':' ? e[1] : 'w';
            while (*e && *e != ',') e++;
            p = *e ? e + 1 : e;
        }
    }
    if (!n) return;
    QueryPerformanceCounter(&q);
    if (!t0) {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f), hz = f.QuadPart, t0 = last = q.QuadPart;
    }
    swaps++;
    for (i = 0; i < n; i++) {
        union { u32 w; float f; } x;
        union { u64 w; double d; } y;
        if (ty[i] == 'd') y.w = rd64(at[i]), v[i] = y.d;
        else if (ty[i] == 'f') x.w = rd32(at[i]), v[i] = x.f;
        else v[i] = rd32(at[i]);
        if (ty[i] != 'w') sum[i] += v[i];
    }
    if (q.QuadPart - last >= hz) {
        char line[900];
        int k = sprintf_s(line, sizeof line, "rate %.4f s swaps %llu", (double)(q.QuadPart - t0) / (double)hz, swaps);
        last = q.QuadPart;
        for (i = 0; i < n && k > 0 && k < (int)sizeof line - 80; i++)
            k += ty[i] == 'w' ? sprintf_s(line + k, sizeof line - k, " %08x=%08x", at[i], (u32)v[i])
                              : sprintf_s(line + k, sizeof line - k, " %08x=%.7g sum %.6f", at[i], v[i], sum[i]);
        port_log("%s\n", line);
    }
}
