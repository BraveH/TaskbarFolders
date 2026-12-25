// The files of TbfShell.dll. It can still be mapped in explorer after it has left, and a mapped file can neither be
// written to nor loaded anew. It can be renamed, though: Setup gets a free copy in its place, and the loader loads
// the new one under another name.
#pragma once
#include <windows.h>

#include <string>
#include <vector>

#include "util.h"

namespace tbf::spare {

constexpr wchar_t kName[] = L"TbfShell.dll";

// TbfShell.dll, or a copy of it: TbfShell-2.dll and so on.
inline bool Ours(const wchar_t* name) {
    if (_wcsicmp(name, kName) == 0) return true;
    if (_wcsnicmp(name, L"TbfShell-", 9) != 0) return false;
    const wchar_t* at = name + 9;
    while (*at >= L'0' && *at <= L'9') ++at;
    return at > name + 9 && _wcsicmp(at, L".dll") == 0;
}

// What there is in the directory by that pattern, with full paths.
inline std::vector<std::wstring> Find(const std::wstring& directory, const wchar_t* pattern) {
    std::vector<std::wstring> found;
    WIN32_FIND_DATAW entry = {};
    const HANDLE search = FindFirstFileW((directory + L"\\" + pattern).c_str(), &entry);
    if (search == INVALID_HANDLE_VALUE) return found;
    do {
        if (!(entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) found.push_back(directory + L"\\" + entry.cFileName);
    } while (FindNextFileW(search, &entry));
    FindClose(search);
    return found;
}

// Where the user's temporary files go, without a backslash at the end; nothing if that cannot be told.
inline std::wstring Temporary() {
    wchar_t path[MAX_PATH + 1] = {};
    const DWORD length = GetTempPathW(ARRAYSIZE(path), path);
    return length && length < ARRAYSIZE(path) ? std::wstring(path, length - 1) : std::wstring();
}

// Deletes the copies and what was moved aside, as far as nothing has them mapped any more.
inline void Tidy(const std::wstring& directory) {
    if (directory.empty()) return;
    std::vector<std::wstring> files = Find(directory, L"TbfShell-*.dll");
    for (const std::wstring& where : {directory, Temporary()})
        if (!where.empty())
            for (const std::wstring& file : Find(where, L"TbfShell-*.old")) files.push_back(file);
    for (const std::wstring& file : files) DeleteFileW(file.c_str());
}

// Whether it can be replaced: nothing has it mapped, or open without letting others write.
inline bool IsFree(const std::wstring& file) {
    const Handle open(CreateFileW(file.c_str(), GENERIC_WRITE | DELETE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                  OPEN_EXISTING, 0, nullptr));
    return open || GetLastError() == ERROR_FILE_NOT_FOUND || GetLastError() == ERROR_PATH_NOT_FOUND;
}

// The same, given a moment: something may only be looking at it, as a virus scanner does.
inline bool ComesFree(const std::wstring& file) {
    for (int i = 0; i < 10; ++i) {
        if (IsFree(file)) return true;
        Sleep(100);
    }
    return IsFree(file);
}

// Moves a file out of the way: to the temporary files, or, should those be on another drive, to another name beside it.
// Where it is then, or nothing.
inline std::wstring MoveAside(const std::wstring& file) {
    LARGE_INTEGER now = {};
    QueryPerformanceCounter(&now);
    const std::wstring name = L"\\TbfShell-" + std::to_wstring(now.QuadPart) + L".old";
    for (const std::wstring& where : {Temporary(), file.substr(0, file.find_last_of(L'\\'))})
        if (!where.empty() && MoveFileExW(file.c_str(), (where + name).c_str(), 0)) return where + name;
    return std::wstring();
}

// Makes TbfShell.dll in the directory a file that can be replaced or deleted, with the same content, and takes the copies
// away. False if it can be neither; it is there all the same.
inline bool Free(const std::wstring& directory) {
    if (directory.empty()) return true;
    const std::wstring file = directory + L"\\" + kName;
    if (!ComesFree(file)) {
        const std::wstring aside = MoveAside(file);
        if (aside.empty()) return false;
        // Windows Installer compares with what is there, and puts it back if it does not get to the end.
        if (!CopyFileW(aside.c_str(), file.c_str(), TRUE)) {
            MoveFileExW(aside.c_str(), file.c_str(), 0);
            return false;
        }
        ComesFree(file);  // new, and so looked at by a virus scanner; nothing else has it
    }
    for (const std::wstring& copy : Find(directory, L"TbfShell-*.dll"))
        if (!DeleteFileW(copy.c_str())) MoveAside(copy);
    Tidy(directory);
    return true;
}

// A copy of the DLL under a name that is not `taken`, to be loaded in its place; the DLL itself if there can be none.
template <typename Taken>
std::wstring Another(const std::wstring& dll, Taken taken) {
    const std::wstring directory = dll.substr(0, dll.find_last_of(L'\\') + 1);
    for (int i = 2; i < 100; ++i) {
        const std::wstring name = L"TbfShell-" + std::to_wstring(i) + L".dll";
        if (!taken(name.c_str()) && CopyFileW(dll.c_str(), (directory + name).c_str(), FALSE)) return directory + name;
    }
    return dll;
}

}  // namespace tbf::spare
