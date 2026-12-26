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

// The pins of Windows' taskbar. Windows keeps a little memory for each every time it is asked for them, and there is one
// here that goes on running: so they are only asked for again after they have changed.
const std::vector<std::wstring>& OnTaskbar() {
    static std::vector<std::wstring> identities;
    static ULONGLONG read = 0;
    HKEY key = nullptr;
    FILETIME written = {};
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Taskband", 0, KEY_QUERY_VALUE, &key) == ERROR_SUCCESS) {
        RegQueryInfoKeyW(key, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, &written);
        RegCloseKey(key);
    }
    const ULONGLONG now = static_cast<ULONGLONG>(written.dwHighDateTime) << 32 | written.dwLowDateTime;
    if (now && now == read) return identities;
    read = now;
    identities.clear();
    pinned::List taskbar;
    if (SUCCEEDED(taskbar.Open()))
        taskbar.Each([](PCIDLIST_ABSOLUTE, const std::wstring& identity) {
            identities.push_back(identity);
            return false;
        });
    return identities;
}

DWORD Starter() {
    PROCESS_BASIC_INFORMATION about = {};
    const auto ask = reinterpret_cast<decltype(&NtQueryInformationProcess)>(
        reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationProcess")));
    if (!ask || ask(GetCurrentProcess(), ProcessBasicInformation, &about, sizeof(about), nullptr) < 0) return 0;
    return static_cast<DWORD>(reinterpret_cast<ULONG_PTR>(about.Reserved3));
}

}  // namespace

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

std::wstring Program() {
    const std::vector<Island> islands = Islands();
    return islands.empty() ? std::wstring() : ProgramOf(islands.front().window);
}

bool RowOn(HMONITOR monitor, const std::vector<Island>& islands, Row& row) {
    MONITORINFO info = {sizeof(info)};
    if (!GetMonitorInfoW(monitor, &info)) return false;
    row = {};
    std::vector<Island> here;
    for (const Island& island : islands)
        if (MonitorFromWindow(island.window, MONITOR_DEFAULTTONEAREST) == monitor) here.push_back(island);
    if (here.empty()) return false;
    // The pins are on the longest one, and the way it lies says which edge the Dock is on.
    row.island = *std::max_element(here.begin(), here.end(), [](const Island& a, const Island& b) { return LengthOf(a.at) < LengthOf(b.at); });
    row.side = SideOf(row.island.at, info.rcMonitor);
    const bool upright = Upright(row.side);
    UINT dpiX = 96, dpiY = 96;
    GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dpiX, &dpiY);
    row.scale = dpiX / 96.0f;
    std::wstring settings;
    Places(row.island.window, settings, row.pinsFile, row.lookFile);
    const std::string written = Contents(settings);
    row.settings.assign(written.begin(), written.end());
    row.unit = row.scale * SizeOf(Setting(row.settings, L"dock_size"));
    row.peak = PeakOf(Setting(row.settings, L"dock_magnify"));
    // What a window has around its glass is not the same above it and below: there is more where its shadow would fall.
    row.beside = upright ? std::lround(4 * row.unit) - 1 : std::lround(10 * row.scale);
    LONG beyond = std::lround(10 * row.scale);
    for (const Island& island : here)
        if (island.window != row.island.window) {
            row.beside = upright ? island.at.top - island.whole.top : island.at.left - island.whole.left;
            beyond = upright ? island.whole.bottom - island.at.bottom : row.beside;
        }
    const RECT& whole = row.island.whole;
    const LONG growth = std::lround(kGrowth * row.unit), from = (upright ? whole.top : whole.left) + row.beside + growth,
               to = (upright ? whole.bottom : whole.right) - beyond - growth;
    row.plain = PlainRow(row.settings) && Adds(to - from, row.unit, row.icons, row.lines);
    // The glass keeps this far from the islands beside it, as wide as it may get. All are cut a pixel wider at each end.
    LONG room = growth;
    for (const Island& island : here) {
        if (island.window == row.island.window) continue;
        const LONG begin = upright ? island.at.top : island.at.left, end = upright ? island.at.bottom : island.at.right;
        room = (std::min)(room, (begin > from ? begin - to : from - end) + 2 - std::lround(kApart * row.unit));
    }
    row.room = (std::max)(room, 0L) / row.unit;
    return true;
}

std::vector<std::wstring> PinsOf(const Row& row, bool& own) {
    const std::string text = Contents(row.pinsFile);
    json::Value list;
    std::vector<std::wstring> identities;
    own = !text.empty() && json::Parse(text.data(), text.size(), list, nullptr) &&
          ListedIn(list, [](const std::wstring& file) { return GetFileAttributesW(file.c_str()) != INVALID_FILE_ATTRIBUTES; }, identities);
    return own ? identities : OnTaskbar();
}

bool Surely(const Row& row, int place, POINT at) {
    if (!row.plain || !PtInRect(&row.island.at, at)) return false;
    const bool upright = Upright(row.side);
    const LONG from = (upright ? row.island.whole.top : row.island.whole.left) + row.beside + std::lround(kGrowth * row.unit);
    return Surely(place, row.icons, row.lines, ((upright ? at.y : at.x) - from) / row.unit, row.peak, row.room);
}

void Ask(const Row& row, const std::wstring& appId, DockRequest& request) {
    wcsncpy_s(request.appId, appId.c_str(), _TRUNCATE);
    request.side = static_cast<DWORD>(row.side);
    static DWORD count = 0;
    request.token = (GetTickCount() + ++count) ^ GetCurrentProcessId() << 16;
    if (!request.token) request.token = 1;
    const std::string shown = Contents(row.lookFile);
    json::Value theme;
    const bool read = !shown.empty() && json::Parse(shown.data(), shown.size(), theme, nullptr);
    Dress(request, SystemIsLight(), row.settings, read ? &theme : nullptr);
}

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

bool Started(const Click& click) {
    const std::vector<Island> islands = Islands();
    return std::any_of(islands.begin(), islands.end(), [&](const Island& island) { return island.process == click.starter; });
}

bool Find(const std::wstring& appId, const Click& click, DockRequest& request) {
    const std::vector<Island> islands = Islands();
    if (islands.empty()) return false;
    POINT at = {};
    const bool known = Clicked(click.trail, at);
    const HMONITOR monitor = click.monitor ? click.monitor : MonitorFromPoint(at, MONITOR_DEFAULTTONEAREST);
    // Started by the Dock, or from its Start panel, a search or a key where there is no other bar.
    const bool dock = std::any_of(islands.begin(), islands.end(), [&](const Island& island) { return island.process == click.starter; });
    Row row;
    if ((!dock && TaskbarShown(monitor)) || !RowOn(monitor, islands, row)) return false;

    // The icon's place is worked out as the Dock does it, by its own list. Going by Windows' pins, which are not all on
    // the Dock, that has to agree with where the pointer was.
    bool own = false;
    RECT icon = {};
    const bool plain = row.plain && PinOn(row.island.whole, row.island.at, row.beside, PlaceIn(PinsOf(row, own), appId), row.unit, row.side, icon);
    const bool agrees = plain && std::any_of(click.trail.begin(), click.trail.end(),
                                             [&](const Moment& moment) { return Near(icon, row.island.whole, moment.at, row.side, row.room >= kWidens); });
    const auto under = std::find_if(islands.begin(), islands.end(), [&](const Island& island) { return PtInRect(&island.whole, at) != FALSE; });
    const bool worked = plain && (own || agrees || !known || under == islands.end());
    const Island& clicked = under != islands.end() && MonitorFromWindow(under->window, MONITOR_DEFAULTTONEAREST) == monitor ? *under : row.island;
    request.icon = worked ? icon : IconOn(clicked.at, PartsOf(clicked.window), at, row.side, row.scale);
    Ask(row, appId, request);
#ifdef TBF_TEST
    Log(L"dock: %s, icon %ld..%ld, pointer %ld,%ld%s", worked ? agrees ? L"worked out" : L"worked out, pointer elsewhere" : L"by the pointer",
        request.icon.left, request.icon.right, at.x, at.y, known ? L"" : L" (late)");
#endif
    return true;
}

bool Taken(const std::wstring& appId) {
    const HWND helper = FindWindowExW(HWND_MESSAGE, nullptr, kHelperClass, nullptr);
    DWORD_PTR taken = 0;
    return helper && SendMessageTimeoutW(helper, kClickTaken, 0, NumberOf(appId.c_str()), SMTO_ABORTIFHUNG, 500, &taken) && taken;
}

void Attend() {
    if (FindWindowExW(HWND_MESSAGE, nullptr, kHelperClass, nullptr)) return;
    const std::wstring program = ModuleDirectory(nullptr) + L"\\TbfLoader.exe";
    std::wstring line = L"\"" + program + L"\" " + run::kDock;
#ifdef TBF_TEST
    wchar_t host[256] = {};  // as in open.cpp
    if (GetEnvironmentVariableW(L"TBF_TEST_PANEL", host, ARRAYSIZE(host))) {
        run::Append(line, std::wstring(host, wcschr(host, L' ')));
        run::Append(line, wcschr(host, L' ') + 1);
    }
#endif
    STARTUPINFOW startup = {sizeof(startup)};
    PROCESS_INFORMATION process = {};
    if (!CreateProcessW(program.c_str(), line.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &process)) return;
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
}

}  // namespace tbf::dock
