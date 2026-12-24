// Beside the Dock of RustyFiles, for as long as that is there: what makes a folder's icon on it do as any program's.
//
// Quickly: the Dock takes up to a second or two to start something, and Windows a good part of one to get a program going.
// So a click on a folder's icon is heard of here as it is made, from the notice Windows gives of a window that has the mouse
// to itself, and the panel is asked for the folder at once. What the Dock then starts for the same click finds it seen to
// (common\product.h). Only a click that is surely on that icon is acted on; any other goes the long way, which is never wrong.
//
// With its mark: the Dock marks an icon as running by the windows of its identity. A folder has one, of no size and in no
// list of Windows', while a program in it is open or the folder is. While the folder is, that window owns the panel. The
// card the Dock shows of an icon's windows is kept from coming for a folder's.
//
// It is here and not in TbfOpen.exe because the Dock also goes by the program: every folder's icon starts that one, and the
// first of them would be marked for all.
#pragma once
#include <windows.h>

#include <string>

namespace tbf::helper {

// TbfLoader.exe --dock. Ends some minutes after the Dock has, or at once if there is one already. `host` is the process
// that has the panel, if that is not Explorer: for the tests.
int Run(const std::wstring& data, DWORD host);

// Whether RustyFiles is on this computer, so that there is something to wait for.
bool Wanted();

}  // namespace tbf::helper
