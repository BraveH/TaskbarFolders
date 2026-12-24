// The Dock of RustyFiles (github.com/gelenmedya/rustyfiles): a taskbar of its own, floating at an edge of the screen.
// A folder's icon there starts its shortcut, as any other, and so TbfOpen.exe.
#pragma once
#include <windows.h>

#include <string>

#include "../common/product.h"

namespace tbf::dock {

// Whether a folder that is being opened was clicked on the Dock; or, with the pointer on neither bar, whether the Dock
// is the only bar on that screen. If so, all of the request but the folder.
bool Find(DockRequest& request);

// Has TbfLoader.exe stand in for the open folder.
void StandIn(HWND panel, const DockRequest& request, const std::wstring& name);

}  // namespace tbf::dock
