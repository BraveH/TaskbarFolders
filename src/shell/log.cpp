#include "log.h"

#include <strsafe.h>

#include "../common/util.h"

namespace tbf {
namespace {

constexpr LONGLONG kLimit = 1 << 20;

SRWLOCK g_lock = SRWLOCK_INIT;
wchar_t g_path[MAX_PATH];
wchar_t g_older[MAX_PATH];

}  // namespace

void LogOpen(const std::wstring& dataDirectory) {
    Lock lock(g_lock);
    StringCchPrintfW(g_path, ARRAYSIZE(g_path), L"%s\\shell.log", dataDirectory.c_str());
    StringCchPrintfW(g_older, ARRAYSIZE(g_older), L"%s\\shell.old.log", dataDirectory.c_str());
}

void Log(const wchar_t* format, ...) {
    wchar_t line[1024];
    wchar_t* end = line;
    size_t remaining = ARRAYSIZE(line) - 2;
    SYSTEMTIME now;
    GetLocalTime(&now);
    StringCchPrintfExW(end, remaining, &end, &remaining, 0, L"%02u-%02u %02u:%02u:%02u.%03u  ", now.wMonth,
                       now.wDay, now.wHour, now.wMinute, now.wSecond, now.wMilliseconds);
    va_list args;
    va_start(args, format);
    StringCchVPrintfExW(end, remaining, &end, &remaining, 0, format, args);
    va_end(args);
    StringCchCatW(line, ARRAYSIZE(line), L"\r\n");

    char utf8[3072];
    const int bytes = WideCharToMultiByte(CP_UTF8, 0, line, -1, utf8, sizeof(utf8), nullptr, nullptr);
    if (bytes <= 1) return;

    Lock lock(g_lock);
    if (!g_path[0]) return;
    WIN32_FILE_ATTRIBUTE_DATA data;
    if (GetFileAttributesExW(g_path, GetFileExInfoStandard, &data) &&
        (static_cast<LONGLONG>(data.nFileSizeHigh) << 32 | data.nFileSizeLow) > kLimit)
        MoveFileExW(g_path, g_older, MOVEFILE_REPLACE_EXISTING);
    const Handle file(CreateFileW(g_path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                  nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!file) return;
    DWORD written = 0;
    WriteFile(file.Get(), utf8, bytes - 1, &written, nullptr);
}

}  // namespace tbf
