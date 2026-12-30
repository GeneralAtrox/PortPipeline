/* Address space beyond the arena, for games that reserve far more than they
   commit. The heap stays in the arena. Only VirtualAlloc hands out this range. */
#ifndef W64_SPACE_H
#define W64_SPACE_H
#include "w64.h"

#define SPACE_REGIONS 4096
#define PHYSICAL64 (8ull<<30) /* The guest's installed memory, see platform.c. */
typedef struct SpaceRegion { u64 base,size; u32 initial,shared; } SpaceRegion;
struct VSpace {
    u8 *exposed; /* Sticky 1 MiB tiles handed to guest code or host services. */
    u8 *ram,*page; /* One state per page: 0 free, PAGE_RESERVED64 or a protection. */
    u64 size,committed,revision;
    struct SpaceRun *runs;
    u64 nruns,allocated;
    int mapped;
    u32 count;
    SpaceRegion list[SPACE_REGIONS]; /* Sorted by address. */
};
typedef struct SpaceRun { u64 start,size,protection; } SpaceRun;
u64 w_space_bytes(VSpace *);
int w_space_validate(VSpace *,const u8 *,u64);
int w_space_restore(VSpace *,const u8 *,u64);
int w_space_open(Machine *,u32 gib);
void w_space_close(Machine *);
/* NULL when any page of the range refuses the access. */
u8 *w_space_ptr(Machine *,u64 a,u64 n,int write);
/* End of the readable run that holds an address, or 0. */
u64 w_space_end(Machine *,u64 a);
u64 w_space_committed(const Machine *);
u64 w_space_size(const Machine *); /* What the guest may reserve. */
int w_space_holds(const Machine *,u64 a);
u64 w_space_query(Machine *,u64 a,u64 dest,u64 len);
u64 w_space_call(Machine *,const char *name);
/* Memory a driver shares with the guest, such as a mapped upload buffer. Each
   block is a host allocation of its own, apart from the guest's reservations. */
u64 w_space_map(Machine *,u64 size);
void w_space_unmap(Machine *,u64 a);
#endif
