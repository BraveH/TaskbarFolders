#include "log.h"

#include <strsafe.h>

#include "../common/util.h"

namespace tbf {
namespace {

constexpr LONGLONG kLimit = 1 << 20;
constexpr LONGLONG kDetailedLimit = 4 << 20;
constexpr ULONGLONG kLookAgainMs = 1000;

SRWLOCK g_lock = SRWLOCK_INIT;
wchar_t g_path[MAX_PATH];
wchar_t g_older[MAX_PATH];
wchar_t g_detailed[MAX_PATH];
wchar_t g_detailedOlder[MAX_PATH];
wchar_t g_mark[MAX_PATH];
wchar_t g_who[64];         // "explorer 1234"
wchar_t g_home[MAX_PATH];  // the user's own directory, whose name is often theirs
ULONGLONG g_looked;        // when the mark was last looked for; 0: not yet
bool g_on;

// With the lock held.
bool Detailed() {
    if (!g_mark[0]) return false;
    const ULONGLONG now = GetTickCount64();
    if (!g_looked || now - g_looked >= kLookAgainMs) {
        g_looked = now;
        g_on = GetFileAttributesW(g_mark) != INVALID_FILE_ATTRIBUTES;
    }
    return g_on;
}

// With the lock held.
void Append(const wchar_t* path, const wchar_t* older, LONGLONG limit, const wchar_t* line) {
    char utf8[4096];
    const int bytes = WideCharToMultiByte(CP_UTF8, 0, line, -1, utf8, sizeof(utf8), nullptr, nullptr);
    if (bytes <= 1) return;
    WIN32_FILE_ATTRIBUTE_DATA data;
    if (GetFileAttributesExW(path, GetFileExInfoStandard, &data) &&
        (static_cast<LONGLONG>(data.nFileSizeHigh) << 32 | data.nFileSizeLow) > limit)
        MoveFileExW(path, older, MOVEFILE_REPLACE_EXISTING);
    const Handle file(CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                  OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!file) return;
    DWORD written = 0;
    WriteFile(file.Get(), utf8, bytes - 1, &written, nullptr);
}

// The text with %USERPROFILE% for the user's own directory: this file is meant for others to read.
void WithoutHome(const wchar_t* text, wchar_t* out, size_t size) {
    const int home = lstrlenW(g_home);
    int left = lstrlenW(text);
    size_t at = 0;
    while (left > 0 && at + 1 < size) {
        const bool here = home && left >= home && CompareStringOrdinal(text, home, g_home, home, TRUE) == CSTR_EQUAL;
        if (here) {
            StringCchCopyW(out + at, size - at, L"%USERPROFILE%");
            at += lstrlenW(out + at);
        } else {
            out[at++] = *text;
        }
        text += here ? home : 1;
        left -= here ? home : 1;
    }
    out[at] = L'\0';
}

void Write(const wchar_t* format, va_list args, bool always) {
    Lock lock(g_lock);
    if (!g_path[0]) return;
    const bool detailed = Detailed();
    if (!always && !detailed) return;

    wchar_t stamp[32], text[1024];
    SYSTEMTIME now;
    GetLocalTime(&now);
    StringCchPrintfW(stamp, ARRAYSIZE(stamp), L"%02u-%02u %02u:%02u:%02u.%03u  ", now.wMonth, now.wDay, now.wHour, now.wMinute,
                     now.wSecond, now.wMilliseconds);
    StringCchVPrintfW(text, ARRAYSIZE(text), format, args);
    wchar_t line[1200];
    if (always) {
        StringCchPrintfW(line, ARRAYSIZE(line), L"%s%s\r\n", stamp, text);
        Append(g_path, g_older, kLimit, line);
    }
    if (detailed) {
        wchar_t shown[1060];
        WithoutHome(text, shown, ARRAYSIZE(shown));
        StringCchPrintfW(line, ARRAYSIZE(line), L"%s%-16s %s\r\n", stamp, g_who, shown);
        Append(g_detailed, g_detailedOlder, kDetailedLimit, line);
    }
}

}  // namespace

void LogOpen(const std::wstring& dataDirectory) {
    wchar_t self[MAX_PATH] = {}, home[MAX_PATH] = {};
    const DWORD length = GetModuleFileNameW(nullptr, self, ARRAYSIZE(self));
    if (length >= ARRAYSIZE(self)) self[0] = L'\0';
    wchar_t* name = wcsrchr(self, L'\\');
    name = name ? name + 1 : self;
    if (wchar_t* const dot = wcsrchr(name, L'.')) *dot = L'\0';
    const DWORD homeLength = GetEnvironmentVariableW(L"USERPROFILE", home, ARRAYSIZE(home));

    Lock lock(g_lock);
    const wchar_t* const directory = dataDirectory.c_str();
    StringCchPrintfW(g_path, ARRAYSIZE(g_path), L"%s\\shell.log", directory);
    StringCchPrintfW(g_older, ARRAYSIZE(g_older), L"%s\\shell.old.log", directory);
    StringCchPrintfW(g_detailed, ARRAYSIZE(g_detailed), L"%s\\%s", directory, kDetailedLog);
    StringCchPrintfW(g_detailedOlder, ARRAYSIZE(g_detailedOlder), L"%s\\%s", directory, kDetailedOlder);
    StringCchPrintfW(g_mark, ARRAYSIZE(g_mark), L"%s\\%s", directory, kDetailedMark);
    StringCchPrintfW(g_who, ARRAYSIZE(g_who), L"%.20s %lu", name, GetCurrentProcessId());
    if (homeLength > 3 && homeLength < ARRAYSIZE(home)) StringCchCopyW(g_home, ARRAYSIZE(g_home), home);  // not "C:\"
    g_looked = 0;
}

void Log(const wchar_t* format, ...) {
    va_list args;
    va_start(args, format);
    Write(format, args, true);
    va_end(args);
}

void Detail(const wchar_t* format, ...) {
    va_list args;
    va_start(args, format);
    Write(format, args, false);
    va_end(args);
}

}  // namespace tbf
