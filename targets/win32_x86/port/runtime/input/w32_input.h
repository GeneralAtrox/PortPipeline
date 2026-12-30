enum { W_DI=4, W_DEVICE, W_DI8=32 };
typedef struct {
    u32 acquired,capacity,head,count,overflow,events,lost,offset,wide,absolute,axis[3];
} WState_input;
WHandler w_create_input;
WMethod w_dinput;
void w_input(u32 mouse,u32 offset,u32 value);
