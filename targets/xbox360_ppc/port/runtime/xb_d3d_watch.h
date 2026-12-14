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
