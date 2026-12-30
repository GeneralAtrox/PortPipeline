#ifndef W32_DXMATH_H
#define W32_DXMATH_H
#include "w32_packs.h"
int x_symbol(const char *name,void *out);
u32 x_buffer(u32 out,u32 size,const void *data);
u32 x_read(u32 path,int wide,u32 *size);
u32 x_write(u32 path,int wide,u32 data,u32 size);
enum { X_BUFFER=64,X_SPRITE,X_MESH,X_FONT,X_POOL,X_LINK,X_EFFECT,X_CTAB };
u32 x_table(void *table,u32 out);
void *x_device(void);
void *x_texture(u32 va);
u32 x_texture_release(void *ptr);
extern int x_detaching;
int x_open(void);
void x_state(struct Snapshot *s);
void x_cleanup(void);
void x_end(WObject *o);
u32 x_effect(WApi api,const u32 *a);
WMethod x_fx_method;
WMethod x_method;
void x_object_drop(WObject *o);
/* A font holds its description and recent strings, a sprite its matrix and
 * the quads that wait for End. Both live in guest memory, so F6 keeps them. */
enum { X_STRINGS=128,X_FONT_BYTES=64+X_STRINGS*36,X_SPRITE_BYTES=76 };
WMethod x_sprite,x_font;
void x_text_drop(WObject *o);
u32 x_create(WApi api,const u32 *a);
#endif
