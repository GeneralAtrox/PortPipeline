#include "w32_packs.h"
#include "w32_history.h"

/* Shared evidence stays at the empty stream values without a mixer. */
u32 w_pcm_hash=2166136261u;
u64 w_samples,w_nonzero_samples;

void w_pack_focus(u32 on)
{
    for (u32 i=0;w_packs[i];++i) if (w_packs[i]->focus) w_packs[i]->focus(on);
}

void w_pack_event(u32 mouse,u32 offset,u32 value)
{
    for (u32 i=0;w_packs[i];++i) if (w_packs[i]->event) w_packs[i]->event(mouse,offset,value);
}

void w_pack_tick(u32 ms)
{
    for (u32 i=0;w_packs[i];++i) if (w_packs[i]->tick) w_packs[i]->tick(ms);
}

void w_pack_pause(void)
{
    for (u32 i=0;w_packs[i];++i) if (w_packs[i]->pause) w_packs[i]->pause();
}

void w_pack_close(void)
{
    for (u32 i=0;w_packs[i];++i) if (w_packs[i]->close) w_packs[i]->close();
}
