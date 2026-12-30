/* Host time of each frame and of its history work, for the route report. */
static struct { u32 *frame,*history,n; u64 last; } timing;

static int by_time(const void *a,const void *b)
{
    u32 x=*(const u32 *)a,y=*(const u32 *)b;
    return (x>y)-(x<y);
}

static void timing_line(const char *name,u32 *us)
{
    u64 sum=0;
    u32 n=timing.n;
    for (u32 i=0;i<n;++i) sum+=us[i];
    qsort(us,n,4,by_time);
    fprintf(stderr,"route %s_us mean=%llu p50=%u p95=%u p99=%u max=%u n=%u\n",
            name,sum/n,us[n/2],us[n*95/100],us[n*99/100],us[n-1],n);
}

static void timing_frame(u64 begin)
{
    enum { MOST=1<<16 };
    u64 end=host_ticks(1000000);
    if (timing.frame && timing.last && timing.n<MOST) {
        timing.frame[timing.n]=(u32)(end-timing.last);
        timing.history[timing.n++]=(u32)(end-begin);
    } else if (!timing.frame) {
        timing.frame=malloc(MOST*4); timing.history=malloc(MOST*4);
        if (!timing.frame || !timing.history) w_fail("route timing",MOST);
    }
    timing.last=end;
}
