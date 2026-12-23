/* The rate census recorder (rate_census.c) and the word write watch (word_watch.c), off by default.
 *
 * Census: a baseline copy of guest memory at one tick, then at every sample time on the console's clock, only the 4-byte
 * words that changed since the last sample, written to a small binary file that tools/rate_census.py reads. Two runs of
 * one route, one at the original tick rate and one at 60 from the same tick, are compared at the same clock times to
 * find which values keep time per second and which per tick.
 *   --rate-census FILE          turn it on and write FILE
 *   --rate-census-from FRAME    the baseline tick (default: the first tick); its memory hash is logged
 *   --rate-census-every MS      sample period on the console's clock (default 500)
 *   --rate-census-for MS        how long after the baseline to sample (default 30000)
 *   --rate-census-max MB        stop writing when the file reaches this size (default 45)
 * Watch: every write to up to 64 guest words, from one tick for a number of ticks, is traced to the host code that made
 * it (page protection and one single step per write), and each writer is logged once with its count and last value.
 *   --word-watch ADDR[,ADDR..]  hex guest addresses   --word-watch-from FRAME   --word-watch-for FRAMES (default 600)
 * A console supplies only its memory: rate_census_memory for the census and word_watch_resolver for the watch. */
#ifndef PORT_RATE_CENSUS_H
#define PORT_RATE_CENSUS_H
#include "base.h"
extern int rate_census_on, word_watch_on;
int rate_census_option(const char *arg, const char *value); /* 2 if it took the option and its value */
/* A block of guest memory: guest addresses guest..guest+size-1 live at host..host+size-1 (up to 4 blocks). */
void rate_census_memory(u32 guest, u8 *host, u32 size);
int rate_census_has_memory(void);
/* The tick ends: tick number and the console's clock in ms (the clock the game reads). */
void rate_census_tick(u32 frame, double clock_ms);

int word_watch_option(const char *arg, const char *value);
typedef u8 *(*WordWatchHost)(u32 addr); /* the host byte of a guest address, NULL if unmapped */
void word_watch_resolver(WordWatchHost fn);
void word_watch_tick(u32 frame);
#endif
