#pragma once
#include <windows.h>

// Puts two taskbars' elements into the window `bar`, on its own thread, which has to go on taking messages. `frames` get
// what the taskbar's frame is there.
bool MakeStyledBars(HWND bar, void* (&frames)[2]);
