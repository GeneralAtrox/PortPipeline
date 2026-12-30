/* Private to sat_task.c. At a switch back to the scheduler every task is
 * suspended at a guest setjmp. Save just the live calls below it and the
 * arguments needed to re-enter the yielding function. The scheduler's
 * registers and device timing still use the normal SH2 and DEV blocks. */
#include "sat_game.h"
#include "sat_disc.h"

/* The same boot image can run with different discs. Bind rooms and saves
 * to the disc header as well as the generated register layouts and labels. */
u32 sat_task_revision(void)
{
#ifdef SAT_TASK_NATIVE
    static u32 revision;
    if (!revision) {
        u8 sector[SAT_SECTOR];
        u32 h = SAT_TASK_NATIVE;
        if (sat_disc_read(150, sector))
            for (unsigned i = 0; i < 256; ++i) h = (h ^ sector[i]) * 16777619u;
        revision = h ? h : 1;
    }
    return revision;
#else
    return 0;
#endif
}

static int known_label(u32 fn, const SatTaskLocal *local, u32 site)
{
#ifdef SAT_TASK_NATIVE
    static const struct { u32 fn, label, site; } labels[] = {
#include "sat_task_labels.h"
    };
    size_t lo = 0, hi = _countof(labels);
    if (site != local->site) return 0;
    while (lo < hi) {
        size_t m = lo + (hi - lo) / 2;
        if (labels[m].fn < fn || (labels[m].fn == fn && labels[m].label < local->label)) lo = m + 1;
        else hi = m;
    }
    for (; lo < _countof(labels) && labels[lo].fn == fn && labels[lo].label == local->label; ++lo)
        if (labels[lo].site == site) return 1;
#else
    (void)fn, (void)local, (void)site;
#endif
    return 0;
}

/* TcArgs as every state was written: with the 8 float registers the SH-2 does not have, as 0 */
typedef struct { u32 r[4], none[8], s[8], rlo[4]; } TaskArgs;
typedef struct {
    u32 entry, sp0, a0, depth, buf, spw, fn, top, entry_r[7], value;
    TaskArgs args;
} TaskRecord;
static TaskArgs args_out(const TcArgs *a)
{
    TaskArgs out = {0};
    memcpy(out.r, a->r, sizeof out.r), memcpy(out.s, a->s, sizeof out.s), memcpy(out.rlo, a->rlo, sizeof out.rlo);
    return out;
}
static TcArgs args_in(const TaskArgs *a)
{
    TcArgs in = {0};
    memcpy(in.r, a->r, sizeof in.r), memcpy(in.s, a->s, sizeof in.s), memcpy(in.rlo, a->rlo, sizeof in.rlo);
    return in;
}
u32 sat_task_return, sat_task_result;

SatTaskLocal *sat_task_local(void)
{
    return &ctx_cur()->locals[cpu_now()->depth];
}

typedef struct {
    u32 fn, site, top, popped, saved[7];
    SatTaskLocal local;
} TaskCall;
static struct {
    TaskRecord rec;
    TaskCall calls[MAXDEPTH];
} staged[CTXS];
static unsigned staged_count;
static int at_switch;
extern jmp_buf sat_state_jb;

int sat_task_safe(void) { return at_switch; }

static void task_point(Ctx *x)
{
    SjFrame *f = x->pending;
    if (x->cpu != MASTER || g_cur[SLAVE] || f != x->top || sat_net_silent()) return;
    at_switch = 1;
    sat_state_point(f->fn->addr, &f->args, g_sj, f->top);
    at_switch = 0;
}

/* A wire restore can arrive in a child task at VBlank. Only the original
 * fiber owns sat_state_jb. Park the child before releasing its stack. */
void sat_task_unwind(void)
{
    for (int i = 0; i < CTXS; ++i) {
        Ctx *x = &g_ctx[i];
        if (!x->used || !x->base || x->cpu != MASTER) continue;
        if (x->fiber != GetCurrentFiber()) {
            returning = 1;
            SwitchToFiber(x->fiber);
        }
        break;
    }
    returning = 0;
    longjmp(sat_state_jb, 1);
}

static BufRec *binding(const Ctx *x)
{
    if (!x->top || x->depth != x->top->depth || x->depth < 1 || x->depth > MAXDEPTH) return NULL;
    for (int i = 0; i < BUFS; ++i)
        if (g_buf[i].ctx == x && g_buf[i].serial == x->top->serial) return &g_buf[i];
    return NULL;
}

int sat_task_save(SaveStateOut *out)
{
    u32 revision = sat_task_revision();
    if (!at_switch || !save_state_begin(out, "TASKS", 1) || !save_state_put(out, &revision, 4)) return 0;
    for (int i = 0; i < CTXS; ++i) {
        const Ctx *x = &g_ctx[i];
        if (!x->used) continue;
        const SjFrame *f = x->top;
        const BufRec *b = binding(x);
        if (!b || x->cpu != MASTER || x->base != (i == 0)) return 0;
        TaskRecord r = {0};
        r.entry = x->entry, r.sp0 = x->sp0, r.a0 = x->a0, r.depth = (u32)x->depth;
        r.buf = b->buf, r.spw = b->spw, r.fn = f->fn->addr, r.top = f->top;
        r.value = x->base ? f->replay_val : 0;
        r.args = args_out(&f->args);
        memcpy(r.entry_r, f->entry_r, sizeof r.entry_r);
        if (!save_state_put(out, &r, sizeof r)) return 0;
        for (int j = 1; j <= x->depth; ++j) {
            TaskCall call = {x->stack[j-1], x->site[j], x->ftop[j], x->popped[j]};
            if (!x->base && j < x->depth) {
                call.local = x->locals[j];
                if (!known_label(call.fn, &call.local, x->site[j+1])) return 0;
            }
            memcpy(call.saved, x->saved[j], sizeof call.saved);
            if (!save_state_put(out, &call, sizeof call)) return 0;
        }
    }
    return save_state_end(out);
}

static int guest_word(u32 addr)
{
    return !(addr & 3u) && sat_fallback_ok(addr);
}

/* Decode separately so a malformed block cannot tear down a running
 * scheduler, even when it came from another process. */
int sat_task_prepare(const SaveStateIn *in, u32 depth)
{
    u32 left;
    const u8 *p = save_state_find(in, "TASKS", 1, &left);
    u32 revision = sat_task_revision();
    if (!p || left < 4 || memcmp(p, &revision, 4)) return 0;
    p += 4, left -= 4;
    staged_count = 0;
    while (left) {
        if (staged_count >= CTXS || left < sizeof(TaskRecord)) return 0;
        TaskRecord *r = &staged[staged_count].rec;
        memcpy(r, p, sizeof *r);
        p += sizeof *r, left -= sizeof *r;
        int idx = fn_index(r->fn);
        if (idx < 0 || sat_fns[idx].addr != r->fn || !sat_task_flags[idx] ||
            !r->depth || r->depth > MAXDEPTH || !guest_word(r->buf) ||
            !guest_word(r->top) || !guest_word(r->spw)) return 0;
        if (!staged_count) {
            if (r->entry || r->sp0 || r->depth != depth) return 0;
        } else {
            idx = fn_index(r->entry);
            if (idx < 0 || sat_fns[idx].addr != r->entry || !guest_word(r->sp0)) return 0;
        }
        for (unsigned j = 0; j < staged_count; ++j)
            if (staged[j].rec.buf == r->buf) return 0;
        u32 bytes = r->depth * sizeof(TaskCall);
        if (left < bytes) return 0;
        TaskCall *calls = staged[staged_count].calls;
        memcpy(calls, p, bytes);
        if (calls[r->depth - 1].fn != r->fn) return 0;
        for (u32 j = 0; j < r->depth; ++j) {
            if (staged_count && j+1 < r->depth &&
                !known_label(calls[j].fn, &calls[j].local, calls[j+1].site)) return 0;
            if (!sat_fallback_ok(calls[j].fn) || !guest_word(calls[j].top & ~3u) ||
                (j && (calls[j].site == SAT_PR_NONE || !sat_fallback_ok(calls[j].site)))) return 0;
        }
        p += bytes, left -= bytes;
        ++staged_count;
    }
    return staged_count > 0;
}

/* Recreate the ordinary longjmp path on a new fiber. Once the yield
 * returns, resume its caller at the SH-2 return address. Future yields
 * create real SjFrames again. No host return address crosses a load. */
static VOID CALLBACK restart_task(PVOID arg)
{
    Ctx *x = arg;
    sat_stack_clean(1);
    SjFrame *f = &x->cold;
    SatCpu *c = cpu_now();
    x->pending = NULL;
    c->depth = f->depth, c->sp = f->top - f->fn->frame, sat_entry_sp = f->top;
    for (int j = 0; j < 4; ++j) c->r[4+j] = f->args.r[j], c->in_r[j] = f->args.rlo[j];
    memcpy(c->r + 8, f->entry_r, sizeof f->entry_r);
    u32 r = sat_task_run(f->fn, f->top, &f->args);

    c->last_top = f->top;
    while (--c->depth) {
        int k = c->depth;
        if (x->locals[k].site != c->site[k+1]) port_exit("task: no label at saved call", 1);
        u32 top = c->ftop[k] & ~3u;
        r = sat_task_continue(c->stack[k-1], top, r);
        c->last_top = top;
    }
    if (!x->base) task_proc(x);
    port_exit("task: scheduler returned", 1);
}

void sat_task_resume(void)
{
    at_switch = 0;
    for (int i = 0; i < CTXS; ++i) if (g_ctx[i].used) ctx_kill(&g_ctx[i]);
    memset(g_buf, 0, sizeof g_buf);
    g_serial = 0;
    for (unsigned i = 0; i < staged_count; ++i) {
        TaskRecord *r = &staged[i].rec;
        Ctx *x = ctx_new(MASTER);
        x->base = !i, x->entry = r->entry, x->sp0 = r->sp0, x->a0 = r->a0;
        x->depth = (int)r->depth;
        for (int j = 1; j <= x->depth; ++j) {
            TaskCall *call = &staged[i].calls[j-1];
            x->stack[j-1] = call->fn, x->site[j] = call->site;
            x->ftop[j] = call->top, x->popped[j] = (u8)call->popped;
            x->locals[j] = call->local;
            memcpy(x->saved[j], call->saved, sizeof call->saved);
        }
        SjFrame *f = x->top = &x->cold;
        f->args = args_in(&r->args), f->top = r->top, f->fn = &sat_fns[fn_index(r->fn)];
        f->serial = ++g_serial, f->depth = x->depth;
        f->replay_buf = r->buf, f->replay_val = r->value;
        memcpy(f->entry_r, r->entry_r, sizeof f->entry_r);
        g_buf[i] = (BufRec){r->buf, f->serial, r->fn, r->spw, x, 0};
        x->fiber = i ? CreateFiberEx(0, 16u << 20, 0, restart_task, x) : GetCurrentFiber();
        if (!x->fiber) port_exit("task: could not restore task fiber", 1);
    }
    g_cur[MASTER] = g_ctx;
    g_cpu[MASTER].fiber = g_ctx->fiber;
    restart_task(g_ctx);
}
