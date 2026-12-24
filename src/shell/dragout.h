// Dragging a file out of a live folder, into a mail, a browser or a directory. Whatever takes it gets the
// file's path and makes a copy; it is never moved.
#pragma once
#include <windows.h>

#include <string>

namespace tbf::dragout {

// Returns once the file has been let go of. True if something has taken it. The panel's thread goes on
// answering its messages meanwhile. `atOnce`: for the tests, let go of where it is.
bool Drag(const std::wstring& path, bool atOnce);
void Cancel();  // the panel has to go
void End();     // on the panel's thread, before it ends

}  // namespace tbf::dragout
