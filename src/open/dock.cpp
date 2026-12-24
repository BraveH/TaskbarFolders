#include "dock.h"

#include <shellscalingapi.h>
#include <shlobj.h>

#include "../common/run.h"
#include "../common/util.h"
#include "dockplace.h"

namespace tbf::dock {
namespace {

std::wstring ProgramOf(HWND window) {
    DWORD process = 0;
    GetWindowThreadProcessId(window, &process);
    const HANDLE handle = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, process);
    if (!handle) return L"";
    wchar_t path[1024] = {};
    DWORD size = ARRAYSIZE(path);
    const bool read = QueryFullProcessImageNameW(handle, 0, path, &size) != FALSE;
    CloseHandle(handle);
    return read ? path : L"";
}

struct Island {
    HWND window = nullptr;
    RECT at = {};  // the part of it that is there, on the screen
};

// One of the Dock's islands: shown, on top, never in front, cut to a shape, and at an edge of its screen. RustyFiles'
// own windows are not, and neither is what opens above the Dock.
bool IsIsland(HWND window, Island& island) {
    constexpr LONG_PTR kStyle = WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE;
    RECT cut = {}, whole = {};
    if (!window || !IsWindowVisible(window) || (GetWindowLongPtrW(window, GWL_EXSTYLE) & kStyle) != kStyle ||
        GetWindowRgnBox(window, &cut) <= NULLREGION || !GetWindowRect(window, &whole))
        return false;
    OffsetRect(&cut, whole.left, whole.top);
    MONITORINFO info = {sizeof(info)};
    if (!GetMonitorInfoW(MonitorFromRect(&cut, MONITOR_DEFAULTTONEAREST), &info)) return false;
    const RECT& screen = info.rcMonitor;
    const LONG near_ = MulDiv(40, GetDpiForWindow(window), 96);
    if ((std::min)({cut.left - screen.left, cut.top - screen.top, screen.right - cut.right, screen.bottom - cut.bottom}) > near_)
        return false;
    const std::wstring program = ProgramOf(window);
    const size_t slash = program.find_last_of(L'\\');
    if (slash == std::wstring::npos || _wcsicmp(program.c_str() + slash + 1, L"rustyfiles.exe") != 0) return false;
    island = {window, cut};
    return true;
}

LONG LengthOf(const RECT& at) {
    return (std::max)(at.right - at.left, at.bottom - at.top);
}

// The longest island on a screen: which way it lies says which edge the Dock is on.
Island Longest(HMONITOR monitor) {
    struct Search {
        HMONITOR monitor;
        Island best;
    } search = {monitor, {}};
    EnumWindows(
        [](HWND window, LPARAM data) -> BOOL {
            Search& search = *reinterpret_cast<Search*>(data);
            Island island;
            if (MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST) == search.monitor && IsIsland(window, island) &&
                LengthOf(island.at) > LengthOf(search.best.at))
                search.best = island;
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&search));
    return search.best;
}

// Whether one of Explorer's taskbars is to be seen on a screen.
bool TaskbarShown(HMONITOR monitor) {
    for (const wchar_t* name : {L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd"})
        for (HWND bar = FindWindowExW(nullptr, nullptr, name, nullptr); bar; bar = FindWindowExW(nullptr, bar, name, nullptr))
            if (IsWindowVisible(bar) && MonitorFromWindow(bar, MONITOR_DEFAULTTONEAREST) == monitor) return true;
    return false;
}

std::vector<RECT> PartsOf(HWND window) {
    std::vector<RECT> parts;
    RECT whole = {};
    const HRGN region = CreateRectRgn(0, 0, 0, 0);
    if (region && GetWindowRect(window, &whole) && GetWindowRgn(window, region) > NULLREGION) {
        const DWORD size = GetRegionData(region, 0, nullptr);
        std::vector<DWORD> memory(size / sizeof(DWORD) + 1);
        auto* const data = reinterpret_cast<RGNDATA*>(memory.data());
        if (size && GetRegionData(region, size, data)) {
            const auto* const boxes = reinterpret_cast<const RECT*>(data->Buffer);
            parts.assign(boxes, boxes + data->rdh.nCount);
            for (RECT& part : parts) OffsetRect(&part, whole.left, whole.top);
        }
    }
    if (region) DeleteObject(region);
    return parts;
}

std::string Contents(const std::wstring& path) {
    std::string text;
    const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                    OPEN_EXISTING, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE) return text;
    LARGE_INTEGER size = {};
    DWORD read = 0;
    if (GetFileSizeEx(file, &size) && size.QuadPart > 0 && size.QuadPart < 1 << 20) {
        text.resize(static_cast<size_t>(size.QuadPart));
        if (!ReadFile(file, text.data(), static_cast<DWORD>(text.size()), &read, nullptr)) read = 0;
        text.resize(read);
    }
    CloseHandle(file);
    return text;
}

std::wstring Known(REFKNOWNFOLDERID id) {
    PWSTR path = nullptr;
    const std::wstring folder = SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &path)) ? path : L"";
    CoTaskMemFree(path);
    return folder;
}

// Where that copy of RustyFiles keeps its settings, and what it writes for other programs: a copy with a folder of its
// own says so in the environment, which we have from it, and a portable one has them beside it.
void Places(HWND island, std::wstring& settings, std::wstring& look) {
    wchar_t own[MAX_PATH] = {};
    const DWORD length = GetEnvironmentVariableW(L"RUSTYFILES_CONFIG_DIR", own, ARRAYSIZE(own));
    std::wstring data = length && length < ARRAYSIZE(own) ? own : L"";
    if (data.empty()) {
        std::wstring root = ProgramOf(island);
        for (int up = 0; up < 2; ++up) root = root.substr(0, root.find_last_of(L'\\') == std::wstring::npos ? 0 : root.find_last_of(L'\\'));
        if (!root.empty() && GetFileAttributesW((root + L"\\.portable").c_str()) != INVALID_FILE_ATTRIBUTES) data = root + L"\\data";
    }
    settings = (data.empty() ? Known(FOLDERID_RoamingAppData) + L"\\rustyfiles" : data) + L"\\settings.toml";
    look = (data.empty() ? Known(FOLDERID_LocalAppData) + L"\\rustyfiles-addons" : data + L"\\addons") + L"\\look.json";
}

bool SystemIsLight() {
    DWORD value = 0, size = sizeof(value);
    return RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                        L"SystemUsesLightTheme", RRF_RT_REG_DWORD, nullptr, &value, &size) != ERROR_SUCCESS || value != 0;
}

}  // namespace

bool Find(DockRequest& request) {
    POINT cursor = {};
    if (!GetCursorPos(&cursor)) return false;
    const HMONITOR monitor = MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST);
    Island island;
    if (!IsIsland(GetAncestor(WindowFromPoint(cursor), GA_ROOT), island)) {
        if (TaskbarShown(monitor)) return false;
        island = Longest(monitor);  // started from the Start panel, a search or a key
        if (!island.window) return false;
    }
    MONITORINFO info = {sizeof(info)};
    if (!GetMonitorInfoW(monitor, &info)) return false;
    Island longest = Longest(monitor);
    const Side side = SideOf(longest.window ? longest.at : island.at, info.rcMonitor);
    UINT dpiX = 96, dpiY = 96;
    GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dpiX, &dpiY);
    request.icon = IconOn(island.at, PartsOf(island.window), cursor, side, dpiX / 96.0f);
    request.side = static_cast<DWORD>(side);
    request.token = GetTickCount() ^ GetCurrentProcessId() << 16;
    if (!request.token) request.token = 1;

    std::wstring settings, look;
    Places(island.window, settings, look);
    const std::string toml = Contents(settings), written = Contents(look);
    json::Value theme;
    const bool read = !written.empty() && json::Parse(written.data(), written.size(), theme, nullptr);
    Dress(request, SystemIsLight(), std::wstring(toml.begin(), toml.end()), read ? &theme : nullptr);
    return true;
}

void StandIn(HWND panel, const DockRequest& request, const std::wstring& name) {
    const std::wstring program = ModuleDirectory(nullptr) + L"\\TbfLoader.exe";
    std::wstring line = L"\"" + program + L"\"";
    for (const std::wstring& word : {std::wstring(run::kStandIn), std::to_wstring(reinterpret_cast<INT_PTR>(panel)),
                                     std::to_wstring(request.token), std::wstring(request.appId), name})
        run::Append(line, word);
    STARTUPINFOW startup = {sizeof(startup)};
    PROCESS_INFORMATION process = {};
    if (!CreateProcessW(program.c_str(), line.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &process)) return;
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
}

}  // namespace tbf::dock
