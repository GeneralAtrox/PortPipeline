/* Interface objects that answer without a backend. W_INERT is their root in
   guest scratch, after the roots listed in services.h. */
enum { W_INERT=512,W_SCRATCH=576 };
/* INERT_VERSION is a version string, "0.0.0", not an object. */
/* Method tokens above this one in the stream range answer for inert objects. */
enum { INERT64=256,INERT_ANY=0,INERT_USER,INERT_ERROR,INERT_VERSION };
u64 w_inert(Machine *,u32 kind);
u64 w_inert_method(Machine *,u32);
