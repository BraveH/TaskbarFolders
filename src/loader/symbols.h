// Working out, from Microsoft's public symbols, where things are in the Windows DLLs that are used by
// place: Taskbar.dll for the folder click, the broker DLL for the right-click list. Runs in
// TbfLoader, never in explorer.
#pragma once
#include <string>

#include "../common/jumplayout.h"
#include "../common/route.h"
#include "../common/taskbar.h"

namespace tbf::symbols {

// `dll` is the Taskbar.dll to look into; its symbol file is kept under `cache`, and fetched from
// Microsoft's symbol server if it is not there yet and `mayDownload`. On failure `why` says why,
// and `worthRetrying` whether it was only the network.
bool Find(const std::wstring& dll, const std::wstring& cache, bool mayDownload, TaskbarOffsets& out, std::wstring& why,
          bool& worthRetrying);

// The same for the right-click list: `dll` is the windows.internal.shell.broker.dll to look into.
bool FindJump(const std::wstring& dll, const std::wstring& cache, bool mayDownload, jumplist::Layout& out,
              std::wstring& why, bool& worthRetrying);

// Writes jump.txt into the data directory, whole or not at all.
bool SaveJump(const std::wstring& dataDirectory, const jumplist::Layout& layout);

// The same for the way to the taskbar's elements, in the Taskbar.dll `dll`. A Find that found everything leaves the symbol
// file for this, which leaves none.
bool FindRoute(const std::wstring& dll, const std::wstring& cache, bool mayDownload, Route& out, std::wstring& why,
               bool& worthRetrying);

// Writes look.txt into the data directory, whole or not at all.
bool SaveRoute(const std::wstring& dataDirectory, const Route& route);

// Writes offsets.txt into the data directory, whole or not at all.
bool Save(const std::wstring& dataDirectory, const TaskbarOffsets& offsets);

}  // namespace tbf::symbols
