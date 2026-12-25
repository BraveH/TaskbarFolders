// Has something done on the thread of a taskbar's window: that is the only one that can make a child window of it without
// tying two threads' input together, and the only one that may touch the taskbar's elements.
#pragma once
#include <windows.h>

namespace tbf {

// This process' taskbar on that monitor: the primary one, or one of the secondary ones.
HWND TaskbarOn(HMONITOR monitor);

// Calls `work` with `tray` on the thread of that window, a taskbar of this process, and waits for it. False if that thread
// did not get to it within half a second. For one thread at a time, the panel's.
bool OnBar(HWND tray, void (*work)(HWND tray));

// Nothing is being done there any more, so the DLL can go.
void OnBarOver();

}  // namespace tbf
