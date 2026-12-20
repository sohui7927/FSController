// Forced into RequestSimVar.cpp (g++ -include) so that time and waiting follow the recording.
// ASCII only: it is compiled with the cp932 input charset of RequestSimVar.cpp.
#pragma once
#include <windows.h>
#include <cstdio>

ULONGLONG replay_tick(void);
DWORD replay_wait(HANDLE event, DWORD timeout);

#define GetTickCount64 replay_tick
#define WaitForSingleObject replay_wait
#define printf(...) ((void)0)// do not mix its per-message output into the results
