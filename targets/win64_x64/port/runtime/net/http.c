#include "w64.h"

/* No handles or callbacks are created when networking is disabled. */
u64 w_offline(Machine *m,const char *name)
{
    if(IS("InternetGetConnectedState")){
        if(A(0)) PUT(A(0),4,0x20); /* INTERNET_CONNECTION_OFFLINE */
        return 0;
    }
    if(!strncmp(name,"WinHttp",7)){
        if(IS("WinHttpQueryDataAvailable") && A(1)) PUT(A(1),4,0);
        if((IS("WinHttpReadData") || IS("WinHttpWriteData")) && A(3)) PUT(A(3),4,0);
        PUT(m->d.scratch+48,4,IS("WinHttpOpen")?12029:6);
        return IS("WinHttpSetStatusCallback")?BAD64:0;
    }
    if(!strncmp(name,"curl_",5)){
        if(IS("curl_global_init_mem")) return 2; /* CURLE_FAILED_INIT */
        if(IS("curl_multi_perform") && A(1)) PUT(A(1),4,0);
        if(IS("curl_multi_info_read") && A(1)) PUT(A(1),4,0);
        if(IS("curl_easy_getinfo")) return 43;
        if(IS("curl_multi_init") || IS("curl_easy_escape") || IS("curl_multi_info_read") ||
           IS("curl_free")) return 0;
        return 1; /* CURLM_BAD_HANDLE */
    }
    PUT(m->d.scratch+48,4,10050);
    if(IS("getnameinfo")) return 11001;
    if((IS("WSASend") || IS("WSARecv")) && A(3)) PUT(A(3),4,0);
    return BAD64;
}
