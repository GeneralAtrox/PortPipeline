/* Legacy tc_call observers. Hardware steps do not consume observer slots. */
#ifndef DC_OBSERVE_H
#define DC_OBSERVE_H
#include "tx/tx_rt.h"
typedef struct DcObserveFrame {
    struct DcObserveFrame *parent;
    const PortTcArgs *args;
    uint32_t addr;
    int skip;
} DcObserveFrame;
extern unsigned dc_observers;
void dc_observe_enter(DcObserveFrame *frame, uint32_t addr, const PortTcArgs *args);
void dc_observe_leave(DcObserveFrame *frame);
uint32_t dc_guest_of_host(uint32_t host);
int dc_first_call(int words, uint32_t target);
#endif
