#include "n64_state.h"
#include "console.h"
#include "rewind.h"

enum { PAGE=4096, PAGES=MAX_RAM/PAGE };
typedef struct { u32 refs; u8 data[PAGE]; } Page;
typedef struct { Machine regs; Page *pages[PAGES]; } Token;
static Page *latest[PAGES]; /* weak, cleared by the last owner */
static u64 retained;
static unsigned points;

void release_snapshot(void *token) {
    Token *t=token;
    if (!t) return;
    for (u32 i=0;i<t->regs.ram_size/PAGE;i++) {
        Page *page=t->pages[i];
        if (page && --page->refs==0) {
            if (latest[i]==page) latest[i]=NULL;
            retained-=sizeof(*page);
            free(page);
        }
    }
    retained-=sizeof(*t);
    points--;
    free(t);
}
void *snapshot(size_t *bytes) {
    Token *t=calloc(1,sizeof(*t));
    if (!t) return NULL;
    u64 before=retained;
    retained+=sizeof(*t);
    points++;
    t->regs=m;
    for (u32 i=0;i<m.ram_size/PAGE;i++) {
        Page *page=latest[i];
        if (!page || memcmp(page->data,ram+i*PAGE,PAGE)) {
            page=malloc(sizeof(*page));
            if (!page) { release_snapshot(t); return NULL; }
            retained+=sizeof(*page);
            memcpy(page->data,ram+i*PAGE,PAGE);
            page->refs=0;
            latest[i]=page;
        }
        page->refs++;
        t->pages[i]=page;
    }
    if (bytes) *bytes=retained-before;
    return t;
}
int restore_snapshot(void *token) {
    Token *t=token;
    if (!t || m.ram_size!=t->regs.ram_size) return 0;
    m=t->regs;
    for (u32 i=0;i<m.ram_size/PAGE;i++) memcpy(ram+i*PAGE,t->pages[i]->data,PAGE);
    state_reset_host();
    return 1;
}
static void *capture(u32 vi) { (void)vi; return snapshot(NULL); }
static void usage(RewindUsage *stats,unsigned seconds) {
    stats->points=points;
    stats->ram=retained;
    stats->estimated_ram=points?retained*seconds/points:0;
}
void rewind_register(void) {
    static const ConsoleRewindOps ops={.capture=capture,.restore=restore_snapshot,
        .release=release_snapshot,.usage=usage};
    console_rewind_ops=&ops;
}
