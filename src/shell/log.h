#pragma once
#include <string>

namespace tbf {

// Lines go to shell.log in the data directory, which is kept under a megabyte (one older copy).
//
// While the user keeps a detailed log, to be passed on when something does not work, they go to that as well, and so do
// those of Detail. Every part of the program writes to that one file (the settings window: editor\Logbook.cs), each line
// with the name and number of the process it comes from. It is switched on by a file, state\log.on, which is looked for
// once a second at most: so it needs no restart, in Explorer least of all.
constexpr wchar_t kDetailedLog[] = L"TaskbarFolders-log.txt";
constexpr wchar_t kDetailedOlder[] = L"TaskbarFolders-log-older.txt";
constexpr wchar_t kDetailedMark[] = L"state\\log.on";

void LogOpen(const std::wstring& dataDirectory);
void Log(const wchar_t* format, ...);
void Detail(const wchar_t* format, ...);

}  // namespace tbf
