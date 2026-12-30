/* cl /W4 /WX /std:c11 /I"%BASE%" "%BASE%/tests/test_port_log.c" "%BASE%/port_log.c"
 * No SDL or host objects. test_hitches.py controls the stdout pipe and checks the actual bytes. */
#include <windows.h>
#include <string.h>
#include <share.h>
#include <stdlib.h>
#include "base.h"

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "line %d: %s\n", __LINE__, #x); ExitProcess(1); } } while (0)

static DWORD WINAPI produce(void *arg)
{
    (void)arg;
    for (int i = 0; i < 128; ++i) port_log("%04d:%04096d\n", i, 7);
    CHECK(port_log_offset() == 128u * (4096u + 7u));
    return 0;
}

int main(int argc, char **argv)
{
    CHECK(argc >= 2);
    port_log_open("port.log");
    CHECK(g_port_log);
    if (!strcmp(argv[1], "exit")) {
        port_log("END: main returned\n");
        return 0;
    }
    if (!strcmp(argv[1], "stalled")) {
        produce(NULL);
        port_log("CRASH: unresponsive launcher\n");
        port_log_flush();
        ExitProcess(0);
    }
    if (!strcmp(argv[1], "live")) {
        _lock_file(g_port_log);
        HANDLE thread = CreateThread(NULL, 0, produce, NULL, 0, NULL);
        CHECK(thread && WaitForSingleObject(thread, 1500) == WAIT_OBJECT_0);
        CloseHandle(thread);
        _unlock_file(g_port_log);
        /* The parent does not read stdout until this producer has finished. */
        fputs("produced\n", stderr);
        port_log_flush();
        CHECK((u64)_ftelli64(g_port_log) == port_log_offset());
    } else if (!strcmp(argv[1], "overflow")) {
        _lock_file(g_port_log);
        for (int i = 0; i < 400; ++i) port_log("%04d:%04096d\n", i, 7);
        port_log("CRASH: sentinel\n");
        _unlock_file(g_port_log);
        port_log_flush();
        CHECK((u64)_ftelli64(g_port_log) == port_log_offset());
    } else {
        /* A synchronous producer must already have made the last line visible. */
        for (int i = 0; i < 300; ++i) port_log("%04d:%04096d\n", i, 7);
        FILE *f = _fsopen("port.log", "rb", _SH_DENYNO);
        CHECK(f);
        CHECK(!fseek(f, 0, SEEK_END) && ftell(f) == 300 * (4096 + 7));
        fclose(f);
    }
    port_log("END: stopped\n");
    port_log_flush();
    ExitProcess(0); /* deliberate: no CRT drain */
}
