// Live folders: what is in a directory at the moment, such as Downloads. The panel shows what it knows
// from the last time at once, and TbfOpen.exe looks at the disk (open\list.h, --list): a slow disk cannot
// hold explorer up, and the code that draws files' pictures, which is other programs', stays out of it.
//
// For each there is a directory <data>\live\<key> with the pictures and list.tsv: a line with "ok" or
// "unreadable", how many files there are and the directory's path, then a line a file: d or f, name, path,
// note, picture.
#pragma once
#include <string>

#include "config.h"

namespace tbf::live {

constexpr wchar_t kListFile[] = L"list.tsv";
constexpr wchar_t kFoundFile[] = L"found.tsv";  // what a search has found: "ok" or "part", how much, what was typed, then the same
constexpr wchar_t kOwnPicture[] = L"self.png";  // the directory's own

std::wstring DirectoryFor(const std::wstring& dataDirectory, const std::wstring& live);

enum class Known { Nothing, Unreadable, Listed, Partly };  // Partly: more is being found
// Fills in the folder's items: the files, directories among them as live folders themselves, and last what
// opens the whole of it. `manager` is what that opens in, as for OpenIn. Without it that is up to Windows, and
// whoever has read the directory has said what Windows would take.
Known Read(const std::wstring& dataDirectory, Item& folder, const wchar_t* manager = nullptr);
std::wstring OpenIn(const wchar_t* manager);  // in words; File Explorer has no name here
// Fills in what was found for `typed`. Nothing if that is not what the file is about; the items stay then.
Known ReadFound(const std::wstring& dataDirectory, Item& folder, const std::wstring& typed);

}  // namespace tbf::live
