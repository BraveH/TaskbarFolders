// Owners for the Win32 resources we use. Everything that runs inside explorer must hold what it
// acquires in one of these (or a ComPtr), so an early return or a fault cannot leak it.
#pragma once
#include <windows.h>

#include <shlobj.h>

#include <string>

namespace tbf {

class Handle {
public:
    Handle() = default;
    explicit Handle(HANDLE value) : value_(value) {}
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    ~Handle() { Reset(); }
    void Reset(HANDLE value = nullptr) {
        if (value_ && value_ != INVALID_HANDLE_VALUE) CloseHandle(value_);
        value_ = value;
    }
    HANDLE Get() const { return value_; }
    explicit operator bool() const { return value_ && value_ != INVALID_HANDLE_VALUE; }

private:
    HANDLE value_ = nullptr;
};

class Lock {
public:
    explicit Lock(SRWLOCK& lock) : lock_(lock) { AcquireSRWLockExclusive(&lock_); }
    Lock(const Lock&) = delete;
    Lock& operator=(const Lock&) = delete;
    ~Lock() { ReleaseSRWLockExclusive(&lock_); }

private:
    SRWLOCK& lock_;
};

// %LOCALAPPDATA%\TaskbarFolders, without a trailing backslash. Empty if Windows will not say.
inline std::wstring DefaultDataDirectory() {
    struct CoMemory {
        PWSTR value = nullptr;
        ~CoMemory() { CoTaskMemFree(value); }
    } path;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &path.value))) return std::wstring();
    return std::wstring(path.value) + L"\\TaskbarFolders";
}

// The directory holding the module that contains `address`, without a trailing backslash.
inline std::wstring ModuleDirectory(HMODULE module) {
    wchar_t path[MAX_PATH] = {};
    const DWORD length = GetModuleFileNameW(module, path, ARRAYSIZE(path));
    if (length == 0 || length >= ARRAYSIZE(path)) return std::wstring();
    std::wstring result(path, length);
    return result.substr(0, result.find_last_of(L'\\'));
}

}  // namespace tbf
