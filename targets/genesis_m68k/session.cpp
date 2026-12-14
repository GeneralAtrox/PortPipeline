#include "phangrade_session.hpp"

extern "C" void genesis_attach_session(HWND window)
{
    static phangrade::Session session;
    session.attach(window);
}
