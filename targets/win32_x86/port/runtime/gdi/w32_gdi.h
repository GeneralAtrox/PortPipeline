typedef struct { u32 unused; } WState_gdi;
WHandler w_drawing,w_gdi,w_gdi_wide;
u32 w_load_bitmap(u32 name,u32 width,u32 height,u32 flags);
u32 w_surface_dc(WObject *surface,int acquire);
