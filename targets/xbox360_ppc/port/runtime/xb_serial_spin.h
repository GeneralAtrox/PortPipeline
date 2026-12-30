/* xb_serial.h (one translation unit with it): the check build's spin hand-over (xb_check_resv.h, tools/xb_check_units.py).
 *
 * SERIAL_SPIN loads in a row that read nothing new, with no guest call in between, are a wait (a call-free spin loop): the turn passes on as
 * a blocked one. A guest call starts the counts again, so taking and giving back a free lock over and over is no wait. */
#define SERIAL_SPIN 256u
enum { SPIN_WORDS = 8 };   /* the most words one plain wait may read each pass (a pointer, then the state behind it) */

/* Reservation loads: one word, its last value and how often in a row. Plain loads: the last few words and values */
static __declspec(thread) u32 t_spin_a, t_spin_n, t_load_n, t_load_at;
static __declspec(thread) u64 t_spin_v;
static __declspec(thread) struct { u32 a, used; u64 v; } t_load[SPIN_WORDS];

static void spin_reset(void) { t_spin_n = 0, t_load_n = 0; }

/* Each word a slot waits on is named once, up to 64 a run; the first eight waits alone used to be, and a stall came after them */
static void spin_say(u32 a, u64 v)
{
    static struct { u32 a; int slot; } said[64];
    static unsigned n;
    char st[SER_MAX + 1];
    int i, slots = s_ser_n < SER_MAX ? s_ser_n : SER_MAX;
    s_spin_last = a;
    for (unsigned k = 0; k < n; k++)
        if (said[k].a == a && said[k].slot == t_ser) return;
    if (n == 64) return;
    said[n].a = a, said[n++].slot = t_ser;
    for (i = 0; i < slots; i++) st[i] = "-HLD"[s_ser[i].state];
    st[slots] = 0;
    port_log("serial: slot %d spins on %08x reading %08llx at frame %u; slots %s\n", t_ser, a, (unsigned long long)v, xb_frame_number(), st);
}

int xb_check_spin(u32 a, u64 v)
{
    if (!s_serial || t_ser < 0) return 0;
    if (a != t_spin_a || v != t_spin_v) {
        t_spin_a = a;
        t_spin_v = v;
        t_spin_n = 0;
        return 0;
    }
    if (++t_spin_n < SERIAL_SPIN) return 0;
    t_spin_n = 0;
    spin_say(a, v);
    serial_block();
    return 1;
}

/* A plain load. The count goes on while every load reads a word and value already seen, so a wait that follows a pointer to its state counts
 * too, and a loop that walks memory never does. */
static int load_spins(u32 a, u64 v)
{
    for (u32 i = 0; i < SPIN_WORDS; i++)
        if (t_load[i].used && t_load[i].a == a && t_load[i].v == v) {
            if (++t_load_n < SERIAL_SPIN) return 0;
            t_load_n = 0;
            spin_say(a, v);
            return 1;
        }
    t_load[t_load_at].a = a, t_load[t_load_at].v = v, t_load[t_load_at].used = 1;
    t_load_at = (t_load_at + 1u) % SPIN_WORDS;
    t_load_n = 0;
    return 0;
}

int xb_check_load(u32 a, u64 v)
{
    if (!s_serial || t_ser < 0 || !load_spins(a, v)) return 0;
    serial_block();
    return 1;
}

/* The time base (Renegade Ops 82559e60 waits on it alone): virtual time stands still while one thread holds the turn, so the wait has a
 * deadline of its own, a millisecond on, for when nobody else can run. */
int xb_check_clock(u64 v)
{
    if (!s_serial || t_ser < 0 || !load_spins(0xFFFFFFFFu, v)) return 0;
    serial_switch(1, ser_now() + (s64)(VIRT_HZ / 1000u));
    return 1;
}

void xb_check_store(void) { t_load_n = 0; }
