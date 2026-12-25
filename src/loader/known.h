// The places in every Taskbar.dll and windows.internal.shell.broker.dll there was when this was built (places.txt, made by
// tools\Get-Places.ps1 and carried inside TbfLoader.exe). Most computers have one of them, and so need nothing from
// Microsoft's symbol server, which some networks do not let through. Runs in TbfLoader, never in explorer.
#pragma once
#include <windows.h>

#include <string>

namespace tbf::known {

// The line of `text` that starts with `kind` and these two numbers, with its line end, or an empty string. The lines are
// those of offsets.txt ("TBF1"), look.txt ("TBFL2") and jump.txt ("TBFJ1").
std::string Line(const std::string& text, const char* kind, DWORD timeDateStamp, DWORD sizeOfImage);

// The table this program carries.
std::string Table();

}  // namespace tbf::known
