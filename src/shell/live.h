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
constexpr wchar_t kOwnPicture[] = L"self.png";  // the directory's own

std::wstring DirectoryFor(const std::wstring& dataDirectory, const std::wstring& live);

enum class Known { Nothing, Unreadable, Listed };
// Fills in the folder's items: the files, directories among them as live folders themselves, and last what
// opens the whole of it in File Explorer.
Known Read(const std::wstring& dataDirectory, Item& folder);

}  // namespace tbf::live
