#include "dc_host.h"

DcHost dc_host;

void dc_host_install(const DcHost *services)
{
    static const DcHost defaults = {0};
    dc_host = services ? *services : defaults;
}

void dc_host_default_register(void) {}
#pragma comment(linker, "/alternatename:_dc_host_register=_dc_host_default_register")
