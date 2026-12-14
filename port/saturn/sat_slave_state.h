/* The local registers of the slave's outer block loop live on its
 * fiber. Keep only guest values in a save, never the fiber pointers. */
#ifndef SAT_SLAVE_STATE_H
#define SAT_SLAVE_STATE_H
#include "sat_blocks.h"

typedef struct {
    u32 entry, pc;
    Ctx x;
} SatSlaveWait;

int sat_slave_worker_wait(void);
int sat_slave_worker_resume(void);
int sat_slave_polling(void);
void sat_slave_finish_poll(void);
void sat_slave_poll_reset(void);
int sat_slave_capture(SatSlaveWait *wait);
void sat_slave_restore(const SatSlaveWait *wait);
#endif
