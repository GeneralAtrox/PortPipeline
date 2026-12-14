#include "n64_gbi.h"
#include "present.h"

/* A hardware event closes the interval only once the GPU is done.
 * Headless replay has a virtual host clock, so measure with QPC. */
static ID3D11Query *done;
static LARGE_INTEGER start,freq;
static u32 previous,count,missed,undrawn;
static double total,peak;
extern u32 draws;
void measure_start(void) {
    if (!done) {
        D3D11_QUERY_DESC desc={D3D11_QUERY_EVENT,0};
        if (FAILED(ID3D11Device_CreateQuery(g_gfx.dev,&desc,&done))) port_exit("GPU query",1);
        QueryPerformanceFrequency(&freq);
    }
    previous=draws;
    QueryPerformanceCounter(&start);
}
void measure_end(void) {
    ID3D11DeviceContext *ctx=g_gfx.ctx;
    ID3D11DeviceContext_End(ctx,(ID3D11Asynchronous *)done);
    HRESULT hr;
    do {
        hr=ID3D11DeviceContext_GetData(ctx,(ID3D11Asynchronous *)done,NULL,0,0);
    } while (hr==S_FALSE);
    if (FAILED(hr)) port_exit("GPU timing",1);
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    double ms=(double)(now.QuadPart-start.QuadPart)*1000/(double)freq.QuadPart;
    if (ms>peak) peak=ms;
    if (ms>1000.0/60) missed++;
    if (draws!=previous+1) undrawn++;
    total+=ms;
    count++;
}
void measure_report(void) {
    if (!done) return;
    ID3D11Query_Release(done);
    port_log("GPU complete: %u VIs, %u without exactly one draw, %u over 16.67 ms, "
             "mean %.3f ms, max %.3f ms, %.2f VIs/s\n",count,undrawn,missed,total/count,peak,1000*count/total);
}
