/* How long a room's host takes to answer, without joining it (np_probe.c). A PG2- code is asked with the punch packet
 * a joiner sends; an ip:port with the discovery question. A host answers both and changes nothing. Game thread only;
 * no call waits. Answers are read once a call, so a time is good to about one tick. */
#pragma once
#ifdef __cplusplus
extern "C" {
#endif
#define NP_PROBE_SLOTS 32
typedef struct NpProbe NpProbe;
NpProbe *np_probe_open(void);
void np_probe_close(NpProbe *p);
void np_probe_send(NpProbe *p, int slot, const char *code_or_address);
void np_probe_poll(NpProbe *p, int *ms, int count); /* sets ms[slot] for each answer that has come */
int np_probe_local(const char *address);            /* 1 if ip[:port] is one of this computer's own */
#ifdef __cplusplus
}
#endif
