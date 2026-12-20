// Keeping the taskbar up while the panel is open: the panel is part of it.
#pragma once
#include <windows.h>

namespace tbf {

// The auto-hiding taskbar `tray` does not hide, wherever the pointer is and whatever has the
// keyboard, until another is named or nullptr lets it be. Only for a taskbar of this process.
// Call from one thread only.
void HoldTaskbar(HWND tray);

// Before this code may be unloaded: lets go, and returns once the taskbar's thread is no longer
// inside it.
void EndTaskbarHold();

}  // namespace tbf
