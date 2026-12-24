// Where the buttons of the folders are on the taskbars: TbfOpen.exe --spots (common\run.h). The asking is done
// here: explorer only answers, as it does any screen reader.
#pragma once
#include <windows.h>

#include <string>
#include <vector>

namespace tbf::spots {

// Tells the panel once the buttons have come to rest, and again if they move within the next moment.
// COM must be initialised on this thread, for many threads.
void Tell(HWND panel, DWORD token);

}  // namespace tbf::spots
