#ifndef W32_FILES_H
#define W32_FILES_H
#include <windows.h>
#include "w32.h"
typedef struct { char media[MAX_PATH],save[MAX_PATH]; int disc; } WPath;
extern const char *w_disc_label;
int w_private_file(const char *path);
int w_hive_path(char path[MAX_PATH],int temp);
int w_safe(char *path,int parents);
int w_path(WPath *path,const char *guest,int pattern);
static inline int w_media(const WHandle *h)
{
    return h && !h->overlay && h->access==GENERIC_READ;
}
int w_media_read(WHandle *h,void *dst,u32 size,u64 offset,DWORD *got);
void w_media_restore(WHandle *h);
void w_media_park(int park);
int w_resolve_file(char path[260],const char *input);
int w_hidden(const char *media);
#endif
