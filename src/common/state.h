// The crash-loop breaker, as a file in the data directory, so that it can be read and reset from
// outside explorer. There is no switch for turning folders off: they are on while installed.
#pragma once
#include <windows.h>

#include <string>

#include "util.h"

namespace tbf::state {

constexpr int kMostFailedLoads = 3;

inline void Create(const std::wstring& data) {
    CreateDirectoryW(data.c_str(), nullptr);
    CreateDirectoryW((data + L"\\state").c_str(), nullptr);
}

// Loads that did not last long enough to count as stable, in a row.
inline int FailedLoads(const std::wstring& data) {
    const Handle file(CreateFileW((data + L"\\state\\failed-loads").c_str(), GENERIC_READ,
                                  FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr));
    if (!file) return 0;
    char digit = 0;
    DWORD read = 0;
    if (!ReadFile(file.Get(), &digit, 1, &read, nullptr) || read != 1 || digit < '0' || digit > '9') return 0;
    return digit - '0';
}

inline void SetFailedLoads(const std::wstring& data, int count) {
    const Handle file(CreateFileW((data + L"\\state\\failed-loads").c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                                  CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!file) return;
    const char digit = static_cast<char>('0' + (count < 0 ? 0 : (count > 9 ? 9 : count)));
    DWORD written = 0;
    WriteFile(file.Get(), &digit, 1, &written, nullptr);
}

}  // namespace tbf::state
