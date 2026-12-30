/* Boot and live anchors use full snapshots. Periodic checkpoints pair
 * this stream with a shared page directory and a same-fiber continuation. */
#include "w32_history.h"
#include "w32_threads.h"
#include "w32_packs.h"

void w_bytes(Snapshot *s,void *data,size_t size)
{
    if (s->at+size>s->capacity) {
        if (s->load) w_fail("snapshot bounds",0);
        s->capacity=s->at+size+1048576;
        s->bytes=realloc(s->bytes,s->capacity);
        if (!s->bytes) w_fail("snapshot allocation",0);
    }
    if (s->load) memcpy(data,s->bytes+s->at,size);
    else memcpy(s->bytes+s->at,data,size);
    s->at+=size;
}

void w_machine(Snapshot *s,int load)
{
    s->at=0; s->load=load;
    SAVE(threads); SAVE(w_thread); SAVE(handles); SAVE(w_object_count);
    if (s->pages) {
        if (load) memset(w_objects+w_object_count,0,(w_object_limit-w_object_count)*sizeof *w_objects);
        if (w_object_count) w_bytes(s,w_objects,w_object_count*sizeof *w_objects);
        w_clock_cursor(s); w_input_cursor(s); w_io_cursor(s); w_jump_cursor(s);
    } else w_bytes(s,w_objects,w_object_limit*sizeof *w_objects);
    if (!w_has_audio) {
        /* The mixer owns these when linked. Core-only boots need them too. */
        SAVE(w_pcm_hash); SAVE(w_samples); SAVE(w_nonzero_samples);
    }
    if (load) w_reindex_objects();
    w_state_loader(s);
    w_state_heap(s);
    w_state_user(s);
    w_state_console(s);
    w_state_process(s);
    w_state_clock(s);
    w_state_timer(s);
    w_state_tls(s);
    w_state_messages(s);
    w_state_input(s);
    w_state_packs(s);
    if (w_has_d3d7 && !w_has_d3d9 && s->pages && load) w_gpu_state(s);
    w_state_video(s);
    w_state_mem(s);
    if (load && host_fixed_clock()) *host_virt_ptr()=(u64)w_ms*VIRT_HZ/1000;
}
