/* Park once. The preview owns only reconstructed pixels, never guest stacks,
 * devices or files. Immutable strips share unchanged rows across palette
 * animation, cursor motion and partial updates, with no chain to decode. */
#include "w32_history.h"
#include "rewind_preview.h"

enum { ROWS=4 };
typedef struct {
    u32 refs;
    u8 *data;
} Strip;

struct Image {
    u32 width,height,addr,site,bytes,colors[256];
    Strip **rows;
};

static size_t used;
Picture w_cached;
u32 w_selected;
int w_preview;
size_t w_image_bytes(void) { return used; }

static size_t image_size(u32 height)
{
    return sizeof(Image)+sizeof(Strip *)*((height+ROWS-1)/ROWS);
}

static u32 length(const Image *image,u32 y)
{
    u32 n=image->height-y;
    return image->bytes*image->width*(n<ROWS ? n : ROWS);
}

void w_drop_image(Image *image)
{
    if (!image) return;
    for (u32 y=0;image->bytes && y<image->height;y+=ROWS) {
        Strip *row=image->rows[y/ROWS];
        if (!--row->refs) {
            used-=sizeof *row+length(image,y);
            free(row);
        }
    }
    used-=image_size(image->height);
    free(image);
}

Image *w_save_image(Image *previous)
{
    u32 w=w_display.width,h=w_display.height;
    if (previous && (previous->width!=w || previous->height!=h)) previous=NULL;
    Image *image=malloc(image_size(h));
    if (!image) w_fail("history image",w_frames);
    used+=image_size(h);
    image->rows=(Strip **)(image+1);
    image->width=w; image->height=h;
    image->addr=w_display.addr; image->site=w_display.site;
    /* Live GPU frames are already in the base thumbnail ring. Resolve
     * only the selected frame during historical replay. */
    if (w_gpu_pending()) { image->bytes=0; return image; }
    const u8 *pixels=w_indexed(image->colors);
    image->bytes=pixels ? 1 : 4;
    if (!pixels) pixels=(const u8 *)w_display.pixels;
    if (previous && previous->bytes!=image->bytes) previous=NULL;
    for (u32 y=0;y<h;y+=ROWS) {
        Strip *row=previous ? previous->rows[y/ROWS] : NULL;
        u32 bytes=length(image,y);
        if (!row || memcmp(row->data,pixels+y*w*image->bytes,bytes)) {
            row=malloc(sizeof *row+bytes);
            if (!row) w_fail("history rows",w_frames);
            used+=sizeof *row+bytes;
            row->data=(u8 *)(row+1);
            memcpy(row->data,pixels+y*w*image->bytes,bytes);
            row->refs=0;
        }
        ++row->refs;
        image->rows[y/ROWS]=row;
    }
    return image;
}

void w_expand(const Image *image)
{
    if (w_cached.width!=image->width || w_cached.height!=image->height) {
        w_cached.width=image->width; w_cached.height=image->height;
        w_cached.pixels=realloc(w_cached.pixels,image->width*image->height*4);
        if (!w_cached.pixels) w_fail("preview image",w_frames);
    }
    w_cached.addr=image->addr; w_cached.site=image->site;
    if (!image->bytes) {
        w_resolve_display();
        if (image->width==w_display.width && image->height==w_display.height)
            memcpy(w_cached.pixels,w_display.pixels,(size_t)image->width*image->height*4);
        else memset(w_cached.pixels,0,(size_t)image->width*image->height*4);
        return;
    }
    for (u32 y=0;image->bytes && y<image->height;y+=ROWS) {
        const u8 *src=image->rows[y/ROWS]->data;
        u32 *dst=w_cached.pixels+y*image->width,n=length(image,y);
        if (image->bytes==4) memcpy(dst,src,n);
        else for (u32 x=0;x<n;++x) dst[x]=image->colors[src[x]];
    }
}

static int begin(void)
{
    if (w_preview || w_replaying || !w_lookup(w_frames)) return 0;
    w_pack_pause();
    w_preview=1;
    return 1;
}

static int seek(u64 target)
{
    if (!w_preview || target>w_frames) return 0;
    Image *image=w_lookup((u32)target);
    if (!image) return 0;
    /* Earlier GPU-only frames are expanded by historical_pick once
     * replay reaches the requested target. Never copy the live frame. */
    if (image->bytes || target==w_frames) w_expand(image);
    w_selected=(u32)target;
    return 1;
}

static void end(int commit)
{
    /* Base queues the commit separately, after restoring the session. */
    (void)commit;
    w_selected=0;
    w_preview=0;
    w_clock_resume();
}

static u64 bounds(u64 *first,u64 *last)
{
    *first=w_first_point();
    *last=w_frames;
    return *last>=*first && w_lookup(w_frames) ? *last-*first+1 : 0;
}

const ConsoleScrubOps w_scrub_ops={begin,seek,end,bounds};
