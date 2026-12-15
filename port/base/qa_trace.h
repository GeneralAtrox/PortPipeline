#pragma once
#include "base.h"
int qa_trace_option(const char *arg, const char *value);
void qa_trace_poll(u32 vb);
/* The guest dispatch loop may supply its current PC when tracing writes. */
extern __declspec(thread) u32 qa_guest_pc;
extern int qa_watching;
void qa_trace_pad(HostPad *pad, u32 vb);
