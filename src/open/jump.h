// The taskbar's own right-click list (its jump list) for an item of a folder, shown by TbfOpen.exe.
#pragma once
#include <windows.h>

#include <string>

namespace tbf::jump {

struct Request {
    std::wstring data;  // the data directory: shortcuts for plain programs are kept there
    HWND panel = nullptr;
    WPARAM token = 0;
    POINT at = {};  // the list's bottom middle, screen pixels
    std::wstring name, target, args, workingDir;
};

// Returns when the list is gone, having told the panel what became of it (common\run.h). COM must be
// initialised on this thread, single-threaded, and the process aware of per-monitor DPI.
void Show(const Request& request);

}  // namespace tbf::jump
