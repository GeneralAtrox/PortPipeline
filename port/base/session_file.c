/* Recording I/O. A historical frame exports just its prefix without seeking
 * or mutating the live recording (including its event and clock sections). */
#include <stdlib.h>
#include <string.h>
#include "session_priv.h"
#define MAX_BYTES (256u << 20)

int session_write_prefix(const char *path, const char *header, const SessionCursor *c, u32 vb)
{
    if (!session_disk) return 0;
    FILE *f = NULL;
    u32 head = (u32)strlen(header), len = head + c->marks;
    if (c->full || c->marks >= MARKS || len >= SESSION_HEADER || fopen_s(&f, path, "wb") || !f) return 0;
    int ok = fwrite("PORTREC1", 8, 1, f) == 1 && fwrite(&len, 4, 1, f) == 1 && fwrite(header, 1, head, f) == head &&
             fwrite(session_marks, 1, c->marks, f) == c->marks;
    for (int s = 0; s < SECTIONS && ok; s++)
        ok = fwrite(&c->len[s], 4, 1, f) == 1 && (!c->len[s] || fwrite(session_rec[s].p, c->len[s], 1, f) == 1);
    ok = ok && fwrite(&c->reads, 4, 1, f) == 1 && fwrite(&vb, 4, 1, f) == 1;
    if (ok && (c->len[OTHERS] || c->events || c->clive))
        ok = fwrite(&c->len[OTHERS], 4, 1, f) == 1 &&
             (!c->len[OTHERS] || fwrite(session_rec[OTHERS].p, c->len[OTHERS], 1, f) == 1) &&
             session_events_write(f, c) && session_clock_write(f, c);
    return fclose(f) == 0 && ok;
}

int session_load(const char *path)
{
    FILE *f = NULL;
    char magic[8];
    u32 len = 0, end_vblank = 0;
    int ok;
    if (fopen_s(&f, path, "rb") || !f) {
        port_log("session: cannot open the recording %s\n", path);
        return 0;
    }
    ok = fread(magic, 8, 1, f) == 1 && !memcmp(magic, "PORTREC1", 8) && fread(&len, 4, 1, f) == 1;
    if (ok) {
        u32 keep = len < sizeof session_header - 1u ? len : (u32)sizeof session_header - 1u;
        session_header[keep] = 0;
        ok = (!keep || fread(session_header, keep, 1, f) == 1) && fseek(f, (long)(len - keep), SEEK_CUR) == 0;
    }
    for (int s = 0; s < SECTIONS && ok; s++) {
        ok = fread(&session_play[s].n, 4, 1, f) == 1 && session_play[s].n <= MAX_BYTES &&
             (session_play[s].p = (u8 *)malloc(session_play[s].n + 1u)) != NULL &&
             (!session_play[s].n || fread(session_play[s].p, session_play[s].n, 1, f) == 1);
    }
    ok = ok && fread(&session_play_reads, 4, 1, f) == 1 && fread(&end_vblank, 4, 1, f) == 1;
    if (ok && fread(&session_play[OTHERS].n, 4, 1, f) == 1) /* players 2..8, when the file has them */
        ok = session_play[OTHERS].n <= MAX_BYTES && (session_play[OTHERS].p = (u8 *)malloc(session_play[OTHERS].n + 1u)) != NULL &&
             (!session_play[OTHERS].n || fread(session_play[OTHERS].p, session_play[OTHERS].n, 1, f) == 1) &&
             session_events_load(f) && session_clock_load(f); /* the sixth section, EVENTS, and the seventh, CLOCK, when the file has them */
    else
        session_play[OTHERS].n = 0;
    fclose(f);
    if (!ok) {
        port_log("session: %s is not a whole recording\n", path);
        return 0;
    }
    port_log("session: replaying %s: %u pad reads to vertical blank %u, %u timer bytes, %u RTC reads, %u changes of players 2..8 and right sticks\n", path,
             session_play_reads, end_vblank, session_play[TIMER].n, session_play[RTC].n / (u32)sizeof(HostTime),
             session_play[OTHERS].n / (u32)sizeof(OtherEntry));
    return 1;
}

int session_marked(const char *word)
{
    size_t n = strlen(word);
    const char *p = session_header;
    while ((p = strstr(p, " mark=")) != NULL) {
        p += sizeof " mark=" - 1u;
        if (!strncmp(p, word, n) && (!p[n] || p[n] == ' ')) return 1;
    }
    return 0;
}
