/* Shared by np_lobby.c (the game's calls) and np_lobby_net.c (the worker thread). */
#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <winhttp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "np_lobby.h"

enum { LOBBY_IDLE_MS = 10000 };

typedef struct NpLobbyUrl { wchar_t host[256], base[128]; INTERNET_PORT port; int secure; } NpLobbyUrl;

typedef struct NpLobbyState {
    NpLobbyUrl url;
    char address[512];
    int on, status;
    /* host */
    int hosting, dirty, open_seats, code_count;
    char room[17], token[33], announce[768], leaving[96], codes[8][NP_LOBBY_CODE];
    ULONGLONG sent, collect_due, popped;
    /* guest */
    char query[256], signal[128];
    NpLobbyRoom rooms[NP_LOBBY_ROOMS];
    int room_count, tries;
    ULONGLONG browse_due, polled, signal_due, signalled;
} NpLobbyState;

/* The mailbox: every access holds np_lobby_lock. epoch is bumped with the address, so an older answer is dropped. */
extern NpLobbyState np_lobby_box;
extern SRWLOCK np_lobby_lock;
extern HANDLE np_lobby_wake;
extern uint32_t np_lobby_epoch;

int np_lobby_crack(const char *address, NpLobbyUrl *u);
DWORD WINAPI np_lobby_run(void *unused);
