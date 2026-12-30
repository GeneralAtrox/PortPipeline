#include <stdio.h>
#include <string.h>
#include "platform.h"

s32 syRtcGetDate(void *out);

int port_setting_get_int(const char *key, int def) { (void)key; return def; }
void port_setting_set_int(const char *key, int value) { (void)key; (void)value; }
u64 port_guest_ticks(u32 hz) { (void)hz; return 0; }
s32 session_timer(s32 live) { return live; }

void host_local_time(HostTime *t)
{
    *t = (HostTime){2026, 12, 28, 21, 34, 56, 1};
}

int main(void)
{
    /* VMU saves copy ten bytes, including the byte following ageOfMoon. */
    static const u8 expected[10] = {0xea, 0x07, 12, 28, 21, 34, 56, 1, 0, 0};
    u16 storage[7];
    u8 *date = (u8 *)&storage[1];
    memset(storage, 0x7d, sizeof storage);
    if (syRtcGetDate(date) != 0) return 1;
    for (size_t i = 0; i < sizeof expected; ++i) {
        if (date[i] != expected[i]) {
            fprintf(stderr, "RTC byte %zu was %02x, expected %02x\n", i, date[i], expected[i]);
            return 1;
        }
    }
    return storage[0] != 0x7d7d || storage[6] != 0x7d7d;
}
