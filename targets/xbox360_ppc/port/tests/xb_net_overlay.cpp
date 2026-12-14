/* Test replacement for netplay_ui.obj. Use the real Join button action
 * after selecting a loopback room from the same discovery API, headless. */
#include <windows.h>
#include "../../../../port/base/netplay_ui.cpp"
#include <cstring>

extern "C" int xb_test_select_room()
{
    NpDiscovery *d = np_discover_open(port,0);
    if (!d) return 0;
    NpRoom rooms[32]{};
    bool found = false;
    for (int i = 0; i < 6 && !found; ++i) {
        int count = np_discover_poll(d,rooms,32);
        for (int j = 0; j < count; ++j) {
            if (std::strncmp(rooms[j].address,"127.0.0.1:",10)) continue;
            std::snprintf(direct,sizeof direct,"%s",rooms[j].address);
            found = true;
            break;
        }
        if (!found) Sleep(25);
    }
    np_discover_close(d);
    if (found) {
        internet = false;
        launch(true);
    }
    return found;
}
