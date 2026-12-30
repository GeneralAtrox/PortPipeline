#pragma once
int gl_open(Machine *);
int gl_present(Machine *);
u64 gl_token(Machine *,const char *);
u64 gl_invoke(Machine *,u64);
