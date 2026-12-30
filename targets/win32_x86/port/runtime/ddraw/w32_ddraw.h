enum { W_DD=1, W_SURFACE, W_PALETTE };
typedef struct { u32 width,height,pitch,palette,back,lost,dc,key[2][2],key_mask; } WState_ddraw;
WHandler w_create_ddraw;
WMethod w_ddraw,w_surface,w_palette;
void w_flip_draw(WObject *o);
void w_draw(WObject *o);
enum { W_DETECT=100,W_DIAG,W_CONTAINER };
WHandler w_detect;
WMethod w_detect_method,w_diagnose;
void w_identify(u32 p); /* DDDEVICEIDENTIFIER2 of the virtual adapter */
u32 w_provider(u32 cls,u32 iid,u32 out);
