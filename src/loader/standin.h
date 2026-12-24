// While a folder is open from the Dock of RustyFiles, a window that has the folder's identity (common\product.h), so
// that the Dock does with its icon what it does with any program's: a mark under it, and a second click puts it away.
//
// It is here and not in TbfOpen.exe because the Dock also goes by the program: every folder's shortcut starts that one,
// and the first of them would be marked for whichever is open.
#pragma once
#include <string>

namespace tbf::standin {

// TbfLoader.exe --stand-in <panel window> <token> <AppUserModelID> <name>. Stays until the folder is closed.
int Run(const wchar_t* panel, const wchar_t* token, const wchar_t* appId, const wchar_t* name);

}  // namespace tbf::standin
