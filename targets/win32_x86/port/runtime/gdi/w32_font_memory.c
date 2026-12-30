/* Memory fonts are private to this process. Guest tokens survive rewind,
 * host handles do not. The application can free its input after Add. */
#include "dc.h"

enum { FONT_SLOTS=32, FONT_BUDGET=32<<20 };
typedef struct { u32 token,size; u8 *bytes; HANDLE handle; } Font;
static Font fonts[FONT_SLOTS];
static u32 serial,used;

static void discard(Font *f)
{
    if (f->handle && !RemoveFontMemResourceEx(f->handle)) w_fail("remove memory font",f->token);
    free(f->bytes);
    used-=f->size;
    *f=(Font){0};
}

void g_font_clear(void)
{
    for (u32 i=0;i<FONT_SLOTS;++i) discard(fonts+i);
}

void g_font_state(Snapshot *s)
{
    if (s->load) g_font_clear();
    SAVE(serial);
    for (u32 i=0;i<FONT_SLOTS;++i) {
        Font *f=fonts+i;
        SAVE(f->token);
        if (!f->token) continue;
        SAVE(f->size);
        if (s->load) {
            f->bytes=malloc(f->size);
            if (!f->bytes) w_fail("memory font allocation",f->size);
            used+=f->size;
        }
        w_bytes(s,f->bytes,f->size);
        if (s->load) {
            DWORD count;
            f->handle=AddFontMemResourceEx(f->bytes,f->size,NULL,&count);
            if (!f->handle) w_fail("restore memory font",f->token);
        }
    }
}

u32 g_memory_font(WApi api,const u32 *a)
{
    if (api==A_RemoveFontMemResourceEx) {
        for (u32 i=0;i<FONT_SLOTS;++i) if (a[0] && fonts[i].token==a[0]) {
            discard(fonts+i);
            return 1;
        }
        return w_error(ERROR_INVALID_HANDLE);
    }
    if (!w_span(a[3],4,1)) return w_error(ERROR_INVALID_PARAMETER);
    wr32(a[3],0);
    if (a[2] || !a[1] || a[1]>FONT_BUDGET-used || !w_span(a[0],a[1],0))
        return w_error(ERROR_INVALID_PARAMETER);
    for (u32 i=0;i<FONT_SLOTS;++i) if (!fonts[i].token) {
        u8 *bytes=malloc(a[1]);
        if (!bytes) break;
        memcpy(bytes,w_ptr(a[0],a[1],0),a[1]);
        DWORD count=0;
        HANDLE handle=AddFontMemResourceEx(bytes,a[1],NULL,&count);
        if (!handle) { free(bytes); return w_error(ERROR_INVALID_DATA); }
        used+=a[1];
        fonts[i]=(Font){0x67000000u+(++serial),a[1],bytes,handle};
        wr32(a[3],count);
        return fonts[i].token;
    }
    return w_error(ERROR_NOT_ENOUGH_MEMORY);
}
