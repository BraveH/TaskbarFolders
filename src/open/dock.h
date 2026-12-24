// The Dock of RustyFiles (github.com/gelenmedya/rustyfiles): a taskbar of its own, floating at an edge of the screen.
// A folder's icon there starts its shortcut, as any other, and so TbfOpen.exe.
#pragma once
#include <windows.h>

#include <string>
#include <vector>

#include "../common/product.h"
#include "dockplace.h"

namespace tbf::dock {

// What is known of the click that started this program.
struct Click {
    std::vector<Moment> trail;   // where the pointer has been
    HMONITOR monitor = nullptr;  // the one that whoever started us named, if it did
    DWORD starter = 0;           // its process
};

// To be asked at once: Windows remembers the pointer's last 64 places, and no more.
Click Remember();

// Whether a folder that is being opened was clicked on the Dock, or the Dock is the only bar on that screen. If so, all of
// the request but the folder.
bool Find(const std::wstring& appId, const Click& click, DockRequest& request);

// Has TbfLoader.exe stand in for the open folder.
void StandIn(HWND panel, const DockRequest& request, const std::wstring& name);

}  // namespace tbf::dock
