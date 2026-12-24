/* Shinobi code can call translated gdFs accessors on a native handle.
 * CheckEof uses the sector cursor, GetNumRd the last completed request.
 * StopRd clears status, so a stopped read's end call never comes.
 * Keep host-only fields beyond the prefix these accessors dereference. */
#ifndef GDFS_HANDLE_H
#define GDFS_HANDLE_H

#include <stddef.h>

struct GdfsHandle {
    u32 reserved[2], fad, size;
    s32 sectors, pos, completed;
    u8 unused[0x4a - 0x1c];
    s16 transfer, used, pad, status, error;

    s32 logged;
    char name[GD_NAME];
    u32 end_func; /* gdFsEntryRdEndFunc: the read's end call, and its argument */
    void *end_obj;
    s32 end_due;
};

_Static_assert(offsetof(struct GdfsHandle, fad) == 0x08, "gdFsGetFileFad");
_Static_assert(offsetof(struct GdfsHandle, pos) == 0x14, "gdFsCheckEof");
_Static_assert(offsetof(struct GdfsHandle, completed) == 0x18, "gdFsGetNumRd");
_Static_assert(offsetof(struct GdfsHandle, used) == 0x4c, "gdFs handle validity");
_Static_assert(offsetof(struct GdfsHandle, status) == 0x50, "gdFsStopRd");
_Static_assert(offsetof(struct GdfsHandle, error) == 0x52, "gdFsGetErrStat");

#endif
