/* Ymir v18 BinaryArchive fields in serialization order, including uint64
 * vector lengths and offsets on the x64 reader. No native pointers. */
#ifndef SAT_QA_SNAPSHOT_H
#define SAT_QA_SNAPSHOT_H
#include "sat.h"
#pragma pack(push, 1)
typedef struct {
    u32 src, dst, count, src_inc, dst_inc;
    u8 src_update, dst_update, enabled, active, indirect, trigger, start;
    u32 delay, current[6];
    u8 end;
    u32 transfer[8];
    u8 started;
} QaDma;

typedef struct {
    QaDma dma[3];
    u32 program[256], data[4][64];
    u8 executing, paused, ended, step, pc, address;
    u32 next;
    u8 sign, zero, carry, overflow, ct[4];
    u64 alu, acc, product;
    u32 x, y;
    u16 lop;
    u8 top, looping, dma_flags[6];
    u32 ra, wa, increment, d0;
    u8 dma_pc;
    u64 spill;
    u32 cartridge, mask, status;
    u16 ack;
    u8 level, irq;
    u16 timer, compare, reload;
    u8 enable, mode, wram;
} QaScu;

typedef struct {
    u8 in[7], out[32], cmd, sr, sf, ports[6];
    u8 peripheral, optimize, mode1, mode2;
    u64 length; /* report bytes follow */
} QaSmpc;

typedef struct {
    u64 offset;
    u8 active, optimized, bus, reset;
    u64 rtc, ticks;
    u8 event;
} QaSmpcTail;

typedef struct {
    u8 data[2352];
    u16 size;
    u32 fad;
    u8 file, channel, submode, coding, part;
} QaSector;
typedef struct {
    u32 fad, count;
    u8 mode, file, channel, sm_mask, sm_value, ci_mask, ci_value, pass, fail;
} QaFilter;
typedef struct {
    u32 target, seek;
    u8 done;
    u16 command[4], response[4], hirq, mask;
    u8 status;
    u32 fad;
    u8 flags, repeat, ctrl, track, index, busy, ready;
    u32 cycles, period, seek_ticks, start_param, end_param;
    u8 repeat_param, direction, scan;
    u32 start, end;
    u8 max_repeat, file, full, pending, speed, auth, mpeg;
    u32 transfer, pos, length, count;
    u16 buffer[1176];
    u32 buffer_pos;
    u16 queue[6];
    u8 write, read;
    u32 sector, sector_end;
    u8 partition;
    u32 xfer_size, delete_count, sub_fad, sub_group, extra;
    QaSector sectors[201];
    u32 scratch, reserved;
    QaFilter filters[24];
    u8 connection, last;
    u32 actual, get, put;
    u8 processing;
    u32 directory, file_offset;
} QaCd;
#pragma pack(pop)

extern const char *sat_snapshot_path;
int sat_snapshot_option(const char *key, const char *value);
void sat_snapshot_poll(u32 vb);
void sat_snapshot_request(void);
void sat_snapshot_call(u32 target, const TcArgs *args, u32 site, u32 sp);
void sat_snapshot_prefix(void (*visit)(SatSt *), void *out, u32 size);
void sat_snapshot_scu(QaScu *s);
void sat_snapshot_smpc(QaSmpc *s, u8 report[64], QaSmpcTail *tail);
void sat_snapshot_cd(QaCd *c);
void sat_snapshot_buffers(QaCd *c);
#endif
