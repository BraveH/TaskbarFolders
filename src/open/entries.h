// What a program's list on the taskbar has in it (its jump list): what it can do, and the files it had last. For the panel's
// own menu, which is as the Dock of RustyFiles has it: TbfOpen.exe --entries (common\run.h). Only read, never changed.
#pragma once
#include <windows.h>

#include <string>

namespace tbf::entries {

struct Request {
    std::wstring data;  // the data directory: the shortcuts and pictures of what is found are kept there
    HWND panel = nullptr;
    DWORD token = 0;
    int pixels = 18;  // the pictures' side
    std::wstring target, args, workingDir;
};

// Tells the panel what there is, if there is any. COM must be initialised on this thread, single-threaded.
void Tell(const Request& request);

}  // namespace tbf::entries
