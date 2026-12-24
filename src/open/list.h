// What is in a directory, for a live folder: TbfOpen.exe --list, or --find (common\run.h). It writes the names and the
// files' pictures where the panel reads them (shell\live.h), the names first, and tells the panel each time
// there is more to show.
#pragma once
#include <windows.h>

#include <string>

namespace tbf::list {

struct Request {
    std::wstring data;  // the data directory
    HWND panel = nullptr;
    WPARAM token = 0;
    std::wstring live;  // a path, or shell:Downloads and the like
    int most = 23;
    bool byName = false;
    bool finds = false;  // what has a name that `find` fits, here and in the directories inside (find.cpp)
    std::wstring find;
    int pixels = 48;  // the pictures' side
};

// COM must be initialised on this thread. True if the directory could be read.
bool Make(const Request& request);

}  // namespace tbf::list
