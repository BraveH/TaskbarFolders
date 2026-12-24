#include "dock.h"

#include <shellscalingapi.h>
#include <shlobj.h>
#include <winternl.h>

#include "../common/pinned.h"
#include "../common/run.h"
#include "../common/util.h"
#include "../shell/log.h"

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
    RECT whole = {};  // the window, which stays as it is while what is in it grows
    RECT at = {};     // the part of it that is there, on the screen
    DWORD process = 0;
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
    island = {window, whole, cut};
    GetWindowThreadProcessId(window, &island.process);
    return true;
}

LONG LengthOf(const RECT& at) {
    return (std::max)(at.right - at.left, at.bottom - at.top);
}

std::vector<Island> Islands() {
    std::vector<Island> islands;
    EnumWindows(
        [](HWND window, LPARAM data) -> BOOL {
            Island island;
            if (IsIsland(window, island)) reinterpret_cast<std::vector<Island>*>(data)->push_back(island);
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&islands));
    return islands;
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
void Places(HWND island, std::wstring& settings, std::wstring& pins, std::wstring& look) {
    wchar_t own[MAX_PATH] = {};
    const DWORD length = GetEnvironmentVariableW(L"RUSTYFILES_CONFIG_DIR", own, ARRAYSIZE(own));
    std::wstring data = length && length < ARRAYSIZE(own) ? own : L"";
    if (data.empty()) {
        std::wstring root = ProgramOf(island);
        for (int up = 0; up < 2; ++up) root = root.substr(0, root.find_last_of(L'\\') == std::wstring::npos ? 0 : root.find_last_of(L'\\'));
        if (!root.empty() && GetFileAttributesW((root + L"\\.portable").c_str()) != INVALID_FILE_ATTRIBUTES) data = root + L"\\data";
    }
    const std::wstring home = data.empty() ? Known(FOLDERID_RoamingAppData) + L"\\rustyfiles" : data;
    settings = home + L"\\settings.toml";
    pins = home + L"\\dock-pins.json";
    look = (data.empty() ? Known(FOLDERID_LocalAppData) + L"\\rustyfiles-addons" : data + L"\\addons") + L"\\look.json";
}

bool SystemIsLight() {
    DWORD value = 0, size = sizeof(value);
    return RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                        L"SystemUsesLightTheme", RRF_RT_REG_DWORD, nullptr, &value, &size) != ERROR_SUCCESS || value != 0;
}

// The folder's place among the Dock's pins, -1 if it cannot be told. Until its user changes something on it, the Dock
// shows those of Windows' taskbar.
int PlaceOf(const std::wstring& pins, const std::wstring& appId) {
    const std::string text = Contents(pins);
    json::Value list;
    if (!text.empty() && json::Parse(text.data(), text.size(), list, nullptr)) {
        bool kept = false;
        const int place = PlaceIn(
            list, appId, [](const std::wstring& file) { return GetFileAttributesW(file.c_str()) != INVALID_FILE_ATTRIBUTES; }, kept);
        if (kept) return place;
    }
    int place = 0;
    bool found = false;
    pinned::List taskbar;
    if (taskbar.Open())
        taskbar.Each([&](PCIDLIST_ABSOLUTE, const std::wstring& identity) {
            found = IsFolders(identity, appId);
            if (!found) ++place;
            return found;
        });
    return found ? place : -1;
}

DWORD Starter() {
    PROCESS_BASIC_INFORMATION about = {};
    const auto ask = reinterpret_cast<decltype(&NtQueryInformationProcess)>(
        reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationProcess")));
    if (!ask || ask(GetCurrentProcess(), ProcessBasicInformation, &about, sizeof(about), nullptr) < 0) return 0;
    return static_cast<DWORD>(reinterpret_cast<ULONG_PTR>(about.Reserved3));
}

}  // namespace

Click Remember() {
    Click click;
    POINT cursor = {};
    GetCursorPos(&cursor);
    FILETIME made = {}, ended = {}, kernel = {}, user = {}, now = {};
    GetProcessTimes(GetCurrentProcess(), &made, &ended, &kernel, &user);
    GetSystemTimeAsFileTime(&now);
    const auto count = [](const FILETIME& time) { return static_cast<ULONGLONG>(time.dwHighDateTime) << 32 | time.dwLowDateTime; };
    const DWORD began = GetTickCount() - static_cast<DWORD>((count(now) - count(made)) / 10000);
    // Places left of the first screen or above it come as they do in 16 bits.
    MOUSEMOVEPOINT from = {cursor.x & 0xFFFF, cursor.y & 0xFFFF}, been[64] = {};
    const int found = GetMouseMovePointsEx(sizeof(from), &from, been, ARRAYSIZE(been), GMMP_USE_DISPLAY_POINTS);
    for (int i = 0; i < found; ++i)
        click.trail.push_back({{static_cast<short>(been[i].x), static_cast<short>(been[i].y)}, static_cast<LONG>(been[i].time - began)});
    if (click.trail.empty()) click.trail.push_back({cursor, 0});  // put there by a program: it has no past

    STARTUPINFOW startup = {sizeof(startup)};
    GetStartupInfoW(&startup);
    constexpr DWORD kNamesMonitor = 0x400;  // what ShellExecuteEx makes of SEE_MASK_HMONITOR
    MONITORINFO info = {sizeof(info)};
    const auto monitor = static_cast<HMONITOR>(startup.hStdOutput);
    if (startup.dwFlags & kNamesMonitor && !(startup.dwFlags & STARTF_USESTDHANDLES) && GetMonitorInfoW(monitor, &info)) click.monitor = monitor;
    click.starter = Starter();
    return click;
}

bool Find(const std::wstring& appId, const Click& click, DockRequest& request) {
    std::vector<Island> islands = Islands();
    if (islands.empty()) return false;
    POINT at = {};
    const bool known = Clicked(click.trail, at);
    const HMONITOR monitor = click.monitor ? click.monitor : MonitorFromPoint(at, MONITOR_DEFAULTTONEAREST);
    // Started by the Dock, or from its Start panel, a search or a key where there is no other bar.
    const bool dock = std::any_of(islands.begin(), islands.end(), [&](const Island& island) { return island.process == click.starter; });
    if (!dock && TaskbarShown(monitor)) return false;
    islands.erase(std::remove_if(islands.begin(), islands.end(),
                                 [monitor](const Island& island) { return MonitorFromWindow(island.window, MONITOR_DEFAULTTONEAREST) != monitor; }),
                  islands.end());
    MONITORINFO info = {sizeof(info)};
    if (islands.empty() || !GetMonitorInfoW(monitor, &info)) return false;
    // The pins are on the longest one, and the way it lies says which edge the Dock is on.
    const Island& row = *std::max_element(islands.begin(), islands.end(), [](const Island& a, const Island& b) { return LengthOf(a.at) < LengthOf(b.at); });
    const Side side = SideOf(row.at, info.rcMonitor);
    UINT dpiX = 96, dpiY = 96;
    GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dpiX, &dpiY);
    const float scale = dpiX / 96.0f;
    const Island* under = nullptr;
    LONG beside = std::lround(10 * scale);
    for (const Island& island : islands) {
        if (PtInRect(&island.whole, at)) under = &island;
        if (&island != &row) beside = Upright(side) ? island.at.top - island.whole.top : island.at.left - island.whole.left;
    }

    std::wstring settings, pins, look;
    Places(row.window, settings, pins, look);
    const std::string written = Contents(settings);
    const std::wstring toml(written.begin(), written.end());
    // The icon's place is worked out as the Dock does it. Should the pointer have been somewhere else on the Dock, then the
    // Dock is laid out in a way that is not known here, and the pointer is right.
    RECT icon = {};
    const bool worked = PlainRow(toml) && PinOn(row.whole, row.at, beside, PlaceOf(pins, appId), scale * SizeOf(Setting(toml, L"dock_size")), side, icon);
    const bool near_ = worked && std::any_of(click.trail.begin(), click.trail.end(), [&](const Moment& moment) { return Near(icon, row.whole, moment.at, side); });
    if (worked && (near_ || !known || !under)) {
        request.icon = icon;
    } else {
        const Island& island = under ? *under : row;
        request.icon = IconOn(island.at, PartsOf(island.window), at, side, scale);
    }
    request.side = static_cast<DWORD>(side);
    request.token = GetTickCount() ^ GetCurrentProcessId() << 16;
    if (!request.token) request.token = 1;

    const std::string shown = Contents(look);
    json::Value theme;
    const bool read = !shown.empty() && json::Parse(shown.data(), shown.size(), theme, nullptr);
    Dress(request, SystemIsLight(), toml, read ? &theme : nullptr);
#ifdef TBF_TEST
    Log(L"dock: %s, icon %ld..%ld, pointer %ld,%ld%s", worked && (near_ || !known || !under) ? (near_ ? L"worked out" : L"worked out, pointer elsewhere") : L"by the pointer",
        request.icon.left, request.icon.right, at.x, at.y, known ? L"" : L" (late)");
#endif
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
