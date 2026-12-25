// Asks Windows to pin a folder, for where Explorer has not made the pin (shell\pins.h). Windows 11 can be asked since version
// 24H2, and by any program since its updates of the beginning of 2026. A program can only ask for a pin of itself, so this one takes on the folder's identity for it, and Windows
// asks the user, with the name and the picture that identity has in the Start menu (editor\Pins.cs puts it there).
//
//   TbfOpen.exe --pin <identity> <window of the settings>
//
// Only for a folder that has no pin yet: a pin that is there can still be replaced without a question (shell\pins.h).
#pragma once
#include <windows.h>

#include <string>

#include "../common/run.h"

namespace tbf::pinask {

// Returns once there is an answer. `settings` is the window to go back to, or null.
run::PinAnswer Ask(const std::wstring& appId, HWND settings);

}  // namespace tbf::pinask
