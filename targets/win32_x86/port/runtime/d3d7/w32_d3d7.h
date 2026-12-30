/* Only guest addresses, never host pointers, in rewindable object state. */
typedef struct {
    u32 width,height,bits,mask[4],caps2,levels,child,z,clipper,lost,external,generation,keyed,key[2],fourcc;
    s32 pitch;
    u32 fvf,stride,count;
} WState_d3d7;
WHandler w_dx7;
