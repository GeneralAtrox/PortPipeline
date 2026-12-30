/* Internal hardware clocked at tc_call boundaries. No guest address,
 * argument, dispatch override or game-provided callback. */
#ifndef DC_DEVICES_H
#define DC_DEVICES_H
typedef enum { DC_TA, DC_MAPLE, DC_MAPLE_CHAIN, DC_DEVICE_COUNT } DcDevice;
extern unsigned dc_devices_active;
void dc_device_start(DcDevice device);
unsigned dc_devices_step(unsigned index, int returning, unsigned before_observer);

void kamui_ta_step(void);
void maple_bus_step(void);
void sy_chain_maple_sample(void);
#endif
