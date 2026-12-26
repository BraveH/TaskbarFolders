// The program that shows directories, where the user has chosen one in Settings (FileManager in shell\config.h). What it is
// started with is a text of Settings', editor\FileManagers.cs, in which these stand for the path:
//   %1   as it is
//   %j   as JSON has it between quotes, for a program that is told what to do that way
#pragma once
#include <string>

#include "../shell/config.h"

namespace tbf::manager {

inline std::wstring Arguments(const std::wstring& given, const std::wstring& path) {
    const bool named = given.find(L"%1") != std::wstring::npos || given.find(L"%j") != std::wstring::npos;
    const std::wstring pattern = named ? given : given.empty() ? L"\"%1\"" : given + L" \"%1\"";
    const bool root = !path.empty() && path.back() == L'\\';  // C:\, the only directory with a backslash at its end
    std::wstring line;
    for (size_t at = 0; at < pattern.size(); ++at) {
        const wchar_t kind = pattern[at] == L'%' && at + 1 < pattern.size() ? pattern[at + 1] : L'\0';
        if (kind != L'1' && kind != L'j') {
            line += pattern[at];
            continue;
        }
        const wchar_t next = at + 2 < pattern.size() ? pattern[at + 2] : L'\0';
        ++at;
        if (kind == L'j') {
            for (const wchar_t c : path) line.append(c == L'\\' ? 2 : 1, c);
            if (root && (next == L'"' || next == L'\\')) line += L"\\\\";  // else half of them would go with the quote
        } else if (root && next == L'"' && !line.empty() && line.back() == L'"') {
            // With its backslash before a quote, that would be a letter of the path. A root needs no quotes.
            line.pop_back();
            line += path;
            ++at;
        } else {
            line += path;
            if (root && next == L'"') line += L'\\';
        }
    }
    return line;
}

// Has it show a directory, or a file in its directory. False if none has been chosen or it does not start: then it is up to
// Windows, as without this.
bool Open(const FileManager& chosen, const std::wstring& directory);
bool Show(const FileManager& chosen, const std::wstring& file);

// The name of the program that Windows opens this directory with. Empty for File Explorer, and if that cannot be told.
std::wstring OfWindows(const std::wstring& directory);

}  // namespace tbf::manager
