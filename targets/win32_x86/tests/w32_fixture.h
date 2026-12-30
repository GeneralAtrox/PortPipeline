#ifndef W32_FIXTURE_H
#define W32_FIXTURE_H
#include "w32.h"
void test_code(void);
#define CHECK(x) do { if (!(x)) { fprintf(stderr,"check failed %s:%d %s\n",__FILE__,__LINE__,#x); exit(9); } } while(0)
#define ARGS(...) ((const u32[]){__VA_ARGS__})
#define CALL(fn,...) test_call(A_##fn,ARGS(__VA_ARGS__))
#define METHOD(o,s,...) test_method(o,s,ARGS(o,__VA_ARGS__),sizeof(ARGS(o,__VA_ARGS__))/4)
#define ZERO(o,s) test_method(o,s,ARGS(o),1)
u32 test_call(WApi api,const u32 *args);
u32 test_method(u32 obj,u32 slot,const u32 *args,u32 n);
void test_devices(void);
void test_wall(XbCpu *c);
#endif
