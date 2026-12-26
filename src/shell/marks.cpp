#include "marks.h"

#include <algorithm>
#include <cmath>
#include <cstddef>

#include "../common/run.h"
#include "apps.h"
#include "dots.h"
#include "launch.h"
#include "layout.h"
#include "log.h"
#include "motion.h"
#include "onbar.h"

namespace tbf {
namespace {

constexpr wchar_t kClass[] = L"TaskbarFolders.Mark";
constexpr UINT kCalmMs = 400, kMoveMs = 15;
constexpr ULONGLONG kBetweenMs = 1500, kAfterFailureMs = 60000, kBetweenDotsMs = 500;
constexpr int kFrames = 11;
constexpr float kLineThick = 2.0f, kLineLess = 4.0f, kLineGap = 1.0f;  // of Windows 10's; the last is between two buttons

// A window made on the taskbar's thread: a child from another thread would tie the two threads' input together.
struct {
    HWND made = nullptr;
    HINSTANCE instance = nullptr;
    DWORD error = 0;
} g_making;

HWND MakeWindow(HINSTANCE instance, HWND tray) {
    g_making.made = nullptr;
    g_making.error = 0;
    g_making.instance = instance;
    if (!OnBar(tray, [](HWND bar) {
            g_making.made = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_NOPARENTNOTIFY, kClass, L"",
                                            WS_CHILD, 0, 0, 1, 1, bar, nullptr, g_making.instance, nullptr);
            g_making.error = g_making.made ? 0 : GetLastError();
        }) &&
        !g_making.error)
        g_making.error = GetLastError();
    return g_making.made;
}

bool IsBar(HWND window) {
    wchar_t name[32] = {};
    DWORD process = 0;
    GetWindowThreadProcessId(window, &process);
    GetClassNameW(window, name, ARRAYSIZE(name));
    return process == GetCurrentProcessId() &&
           (wcscmp(name, L"Shell_TrayWnd") == 0 || wcscmp(name, L"Shell_SecondaryTrayWnd") == 0);
}

// What buttons are told of in: a taskbar, or Windows 10's list of them in one.
bool HasButtons(HWND window) {
    if (IsBar(window)) return true;
    wchar_t name[32] = {};
    return Windows10() && GetClassNameW(window, name, ARRAYSIZE(name)) && wcscmp(name, L"MSTaskListWClass") == 0 && IsBar(GetAncestor(window, GA_ROOT));
}

// All of the taskbar is on its screen, not tucked away behind the edge.
bool Up(HWND bar) {
    bar = GetAncestor(bar, GA_ROOT);
    RECT at = {}, visible = {};
    MONITORINFO monitor = {sizeof(monitor)};
    return GetWindowRect(bar, &at) && GetMonitorInfoW(MonitorFromWindow(bar, MONITOR_DEFAULTTONEAREST), &monitor) &&
           IntersectRect(&visible, &at, &monitor.rcMonitor) && EqualRect(&visible, &at);
}

// The taskbars: the main one, and those of the other screens.
std::vector<HWND> Taskbars() {
    std::vector<HWND> all;
    for (const wchar_t* name : {L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd"})
        for (HWND bar = FindWindowExW(nullptr, nullptr, name, nullptr); bar; bar = FindWindowExW(nullptr, bar, name, nullptr))
            if (IsBar(bar)) all.push_back(bar);
    return all;
}

// Where a bar goes that belongs to the button at `button`, in the window that has it.
struct Place {
    SIZE size;
    POINT at;
};
Place PlaceOf(HWND window, const RECT& button, const Mark& mark, float scale) {
    if (!Windows10()) {
        const SIZE size = {std::lround(mark.wide * scale), std::lround(mark.tall * scale)};
        return {size, {std::lround((button.left + button.right - size.cx) / 2.0f), (button.top + button.bottom) / 2 + std::lround((mark.down - mark.tall / 2) * scale)}};
    }
    // There it is a line along the button's edge, all but a little at its ends. (The button's place has the gap after it in it.)
    RECT at = {};
    MONITORINFO monitor = {sizeof(monitor)};
    const HWND bar = GetAncestor(window, GA_ROOT);
    GetWindowRect(bar, &at);
    GetMonitorInfoW(MonitorFromWindow(bar, MONITOR_DEFAULTTONEAREST), &monitor);
    const Side side = SideOf(at, monitor.rcMonitor);
    const LONG thick = std::lround(kLineThick * scale), less = std::lround(kLineLess * scale), both = 2 * less + std::lround(kLineGap * scale);
    if (Upright(side)) return {{thick, button.bottom - button.top - both}, {side == Side::Left ? button.left : button.right - thick, button.top + less}};
    return {{button.right - button.left - both, thick}, {button.left + less, side == Side::Top ? button.top : button.bottom - thick}};
}

unsigned long long Written(const std::wstring& path) {
    WIN32_FILE_ATTRIBUTE_DATA about = {};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &about)) return 0;
    return static_cast<unsigned long long>(about.ftLastWriteTime.dwHighDateTime) << 32 | about.ftLastWriteTime.dwLowDateTime;
}

}  // namespace

void Marks::Start(HINSTANCE instance, HWND panel, const std::wstring& dataDirectory) {
    instance_ = instance;
    panel_ = panel;
    config_ = dataDirectory + L"\\config.json";
    targets_ = dataDirectory + L"\\" + run::kTargetsFile;
    WNDCLASSEXW windowClass = {sizeof(windowClass)};
    windowClass.lpfnWndProc = DefWindowProcW;  // Windows' own: none of our code is called on the taskbar's thread
    windowClass.hInstance = instance;
    windowClass.lpszClassName = kClass;
    RegisterClassExW(&windowClass);
    heard_ = RegisterWindowMessageW(L"SHELLHOOK");
    if (!RegisterShellHookWindow(panel)) Log(L"marks: no notices of windows (%lu)", GetLastError());
    SetTimer(panel_, kTimer, kCalmMs, nullptr);
}

void Marks::Drop(Bar& bar) {
    if (bar.window && IsWindow(bar.window)) PostMessageW(bar.window, WM_CLOSE, 0, 0);  // destroys it, on its own thread
}

void Marks::Stop() {
    if (!panel_) return;
    KillTimer(panel_, kTimer);
    DeregisterShellHookWindow(panel_);
    folders_ = {};
    // From a taskbar that stays busy they are not taken: there is no code of ours in them that could be missed.
    for (const HWND bar : onIcons_)
        for (int i = 0; i < 10 && IsWindow(bar) && dots::Put(bar, {}, mark_) == dots::kBusy; ++i) Sleep(50);
    onIcons_ = {};
    dots_ = 0;
    for (Bar& bar : bars_) Drop(bar);
    for (const Bar& bar : bars_)
        for (int i = 0; i < 200 && IsWindow(bar.window); ++i) Sleep(10);
    bars_ = {};
    spots_ = {};
    up_ = {};
    UnregisterClassW(kClass, instance_);
    panel_ = nullptr;
}

void Marks::Set(std::vector<std::wstring> folders, const Mark& mark) {
    if (!panel_ || (folders == folders_ && mark == mark_)) return;
    folders_ = std::move(folders);
    mark_ = mark;
    Log(L"marks: %zu folders have something open", folders_.size());
    Dots();
    Arrange();
}

bool Marks::OnIcons(HWND bar) const { return std::find(onIcons_.begin(), onIcons_.end(), bar) != onIcons_.end(); }

// On the icons themselves, wherever there is a way to them. Tucked away or not: they are the same icons.
void Marks::Dots() {
    std::vector<HWND> now;
    int all = 0;
    for (const HWND bar : Taskbars()) {
        const int found = dots::Put(bar, folders_, mark_);
        if (found == dots::kNoWay || (found == dots::kBusy && !OnIcons(bar))) continue;
        now.push_back(bar);
        all += (std::max)(found, 0);
    }
    dots_ = all;
    if (now == onIcons_) return;
    Log(L"marks: on the icons themselves on %zu taskbars", now.size());
    if (now.size() < onIcons_.size()) ask_ = true;  // for where the windows go that stand in for them
    onIcons_ = std::move(now);
    Arrange();
}

LRESULT Marks::Take(const COPYDATASTRUCT& data) {
    if (!panel_ || !data.lpData || data.cbData < offsetof(Spots, spots)) return FALSE;
    const auto* const spots = static_cast<const Spots*>(data.lpData);
    if (spots->token != token_ || spots->count > kMostSpots || data.cbData != offsetof(Spots, spots) + spots->count * sizeof(Spot))
        return FALSE;
    std::vector<Spot> now(spots->spots, spots->spots + spots->count);
    for (Spot& spot : now) spot.appId[ARRAYSIZE(spot.appId) - 1] = L'\0';
    now.erase(std::remove_if(now.begin(), now.end(), [](const Spot& spot) { return !HasButtons(spot.bar); }), now.end());
    // A bar that is tucked away says nothing of its buttons: they are where they were.
    for (const Spot& spot : spots_)
        if (HasButtons(spot.bar) && !Up(spot.bar) &&
            std::none_of(now.begin(), now.end(), [&spot](const Spot& other) { return other.bar == spot.bar; }) && now.size() < kMostSpots)
            now.push_back(spot);
    spots_ = std::move(now);
    Arrange();
    return TRUE;
}

Mark Marks::Now() const {
    Mark mark = look::Latest().mark;
    if (!mark.colour) mark.colour = SystemTheme().bar;
    return mark;
}

bool Marks::Heard(UINT message, WPARAM wParam) {
    if (!heard_ || message != heard_) return false;
    constexpr WPARAM kCreated = 1, kDestroyed = 2, kActivated = 4, kReplaced = 13;
    const WPARAM what = wParam & 0x7FFF;
    if (what == kCreated || what == kDestroyed || what == kReplaced) {
        look_ = true;
        lookAt_ = GetTickCount64() + 120;  // the window's name and identity come a little after it
        SetTimer(panel_, kTimer, 130, nullptr);
    } else if (what == kActivated) {
        compare_ = true;  // another desktop, or a window that was hidden
    }
    return true;
}

void Marks::Told(WPARAM what, const wchar_t* area) {
    // The taskbar's own settings, and its colours. Programs send word of a good many others.
    const auto is = [area](const wchar_t* name) { return area && CompareStringOrdinal(area, -1, name, -1, TRUE) == CSTR_EQUAL; };
    if (what == SPI_SETWORKAREA || is(L"TraySettings")) ask_ = true;
    if (is(L"ImmersiveColorSet") || what == SPI_SETHIGHCONTRAST) look_ = changed_ = true;
}

bool Marks::Tick(bool open) {
    if (!panel_) return false;
    const bool moving = std::any_of(bars_.begin(), bars_.end(), [](const Bar& bar) { return bar.frame > 0; });
    if (moving) Move();
    const ULONGLONG now = GetTickCount64();
    if (++ticks_ % 5 == 0)
        if (const unsigned long long written = Written(config_) + Written(targets_); written != written_) {
            written_ = written;
            look_ = changed_ = true;
        }
    if (compare_) {
        compare_ = false;
        if (apps::Buttons() != windows_) look_ = true;
    }
    if (!folders_.empty()) {
        // Whether the pointer is on a bar, and which of them are up.
        POINT cursor = {};
        GetCursorPos(&cursor);
        const HWND under = GetAncestor(WindowFromPoint(cursor), GA_ROOT);
        const bool on = under && IsBar(under);
        if (onBar_ && !on) ask_ = true;  // buttons are moved, pinned and unpinned with the pointer there
        onBar_ = on;
        std::vector<HWND> up = Taskbars();
        up.erase(std::remove_if(up.begin(), up.end(), [](HWND bar) { return !Up(bar); }), up.end());
        for (const HWND bar : up)  // while it was away nobody could say where its buttons are
            if (std::find(up_.begin(), up_.end(), bar) == up_.end()) ask_ = true;
        up_ = std::move(up);
        // Buttons are made anew without a word to anyone, and a theme changes them. So they are looked at now and then, but
        // not while the panel is up, which has done so itself and may be moving.
        if (ticks_ % 10 == 0 && !open) {
            if (look::Styled()) look::Ask();
            if (!onIcons_.empty()) Dots();
        }
        if (ticks_ % 5 == 0 && !(Now() == mark_)) look_ = changed_ = ask_ = true;
        // One at a time, not in a row, and after one that got no answer not for a while.
        bool failed = false;
        const bool asking = launch::FindingSpots(&failed);
        if (failed) {
            Log(L"marks: the taskbar did not say where its buttons are");
            askAgain_ = now + kAfterFailureMs;
            ask_ = true;
        }
        const auto allOnIcons = [this] { return std::all_of(up_.begin(), up_.end(), [this](HWND bar) { return OnIcons(bar); }); };
        if (ask_ && !open && now >= dotsAt_) {
            dotsAt_ = now + kBetweenDotsMs;
            Dots();
            if (allOnIcons()) ask_ = false;
        }
        if (ask_ && !asking && !allOnIcons() && now >= askAgain_) {
            ask_ = false;
            askAgain_ = now + kBetweenMs;
            if (look::Styled()) look::Ask();  // another theme may have been chosen since
            launch::Request request;
            request.verb = launch::Verb::Spots;
            request.command = {run::kFindSpots, std::to_wstring(reinterpret_cast<INT_PTR>(panel_)), std::to_wstring(++token_)};
            launch::Post(std::move(request));
        }
    }
    bool look = false;
    // Another look or configuration does not wait for the names of windows that keep coming.
    const bool named = now >= lookAt_;
    if (look_ && (named || changed_)) {
        look_ = !named;
        // Most windows that come and go have no button on the taskbar, and leave the others where they are.
        const size_t windows = apps::Buttons();
        look = changed_ || windows != windows_;
        if (windows != windows_) ask_ = true;
        windows_ = windows;
        changed_ = false;
    }
    const bool still = std::none_of(bars_.begin(), bars_.end(), [](const Bar& bar) { return bar.frame > 0; });
    SetTimer(panel_, kTimer, !still ? kMoveMs : look_ ? 60 : kCalmMs, nullptr);
    return look;
}

// A bar under each button of a folder with something open, and none elsewhere.
void Marks::Arrange() {
    std::vector<Bar> kept;
    for (const Spot& spot : spots_) {
        const auto folder = std::find_if(folders_.begin(), folders_.end(), [&](const std::wstring& id) { return dots::Belongs(spot.appId, id); });
        if (folder == folders_.end() || !IsWindow(spot.bar) || OnIcons(spot.bar)) continue;
        const float scale = GetDpiForWindow(spot.bar) / 96.0f;
        const auto [size, to] = PlaceOf(spot.bar, spot.at, mark_, scale);
        if (size.cx <= 0 || size.cy <= 0) continue;
        const auto had = std::find_if(bars_.begin(), bars_.end(), [&](const Bar& bar) {
            return bar.window && bar.tray == spot.bar && bar.folder == *folder && IsWindow(bar.window);
        });
        Bar bar;
        if (had != bars_.end()) {
            bar = *had;
            had->window = nullptr;
        } else {
            bar.tray = spot.bar;
            bar.folder = *folder;
            bar.window = MakeWindow(instance_, spot.bar);
            if (!bar.window) {
                Log(L"marks: the taskbar did not take a window (%lu)", g_making.error);
                continue;
            }
        }
        if (bar.size.cx != size.cx || bar.size.cy != size.cy || !(bar.mark == mark_)) {
            bar.size = size;
            bar.mark = mark_;
            if (!Paint(bar, scale)) {
                Drop(bar);
                continue;
            }
        }
        constexpr UINT kQuietly = SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS | SWP_NOOWNERZORDER;
        if (had == bars_.end() || !motion::Wanted()) {
            bar.at = bar.from = bar.to = to;
            bar.frame = 0;
            SetWindowPos(bar.window, HWND_TOP, to.x, to.y, size.cx, size.cy, kQuietly | SWP_SHOWWINDOW);
        } else if (to.x != bar.to.x || to.y != bar.to.y) {
            bar.from = bar.at;
            bar.to = to;
            bar.frame = 1;
            SetTimer(panel_, kTimer, kMoveMs, nullptr);
        } else {
            SetWindowPos(bar.window, HWND_TOP, bar.at.x, bar.at.y, size.cx, size.cy, kQuietly | SWP_SHOWWINDOW);
        }
        kept.push_back(std::move(bar));
    }
    for (Bar& bar : bars_) Drop(bar);
    bars_ = std::move(kept);
}

// One step after the buttons, quickly at first, as they go themselves.
void Marks::Move() {
    for (Bar& bar : bars_) {
        if (!bar.frame) continue;
        const float left = 1.0f - static_cast<float>(bar.frame) / kFrames, along = 1.0f - left * left * left;
        bar.at = {bar.from.x + std::lround((bar.to.x - bar.from.x) * along), bar.from.y + std::lround((bar.to.y - bar.from.y) * along)};
        if (++bar.frame > kFrames) {
            bar.at = bar.to;
            bar.frame = 0;
        }
        SetWindowPos(bar.window, nullptr, bar.at.x, bar.at.y, 0, 0,
                     SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS | SWP_NOOWNERZORDER);
    }
}

// The bar's picture: one colour, round at the ends but on Windows 10.
bool Marks::Paint(Bar& bar, float scale) {
    const HDC screen = GetDC(nullptr);
    const HDC memory = CreateCompatibleDC(screen);
    BITMAPINFO info = {};
    info.bmiHeader = {sizeof(info.bmiHeader), bar.size.cx, -bar.size.cy, 1, 32, BI_RGB};
    void* bits = nullptr;
    const HBITMAP bitmap = memory ? CreateDIBSection(memory, &info, DIB_RGB_COLORS, &bits, nullptr, 0) : nullptr;
    bool done = false;
    if (bitmap && bits) {
        const float radius = Windows10() ? 0.0f : (std::min)({bar.mark.round * scale, bar.size.cx / 2.0f, bar.size.cy / 2.0f});
        for (LONG y = 0; y < bar.size.cy; ++y)
            for (LONG x = 0; x < bar.size.cx; ++x) {
                int in = 0;  // of sixteen points of the pixel
                for (int k = 0; k < 16; ++k) {
                    const float px = x + (k % 4 + 0.5f) / 4, py = y + (k / 4 + 0.5f) / 4;
                    const float dx = (std::max)({radius - px, px - (bar.size.cx - radius), 0.0f});
                    const float dy = (std::max)({radius - py, py - (bar.size.cy - radius), 0.0f});
                    in += dx * dx + dy * dy <= radius * radius;
                }
                const UINT32 alpha = in * (bar.mark.colour >> 24) / 16;
                const auto part = [&](int shift) { return ((bar.mark.colour >> shift & 0xFF) * alpha / 255) << shift; };
                static_cast<UINT32*>(bits)[y * bar.size.cx + x] = alpha << 24 | part(16) | part(8) | part(0);
            }
        const HGDIOBJ before = SelectObject(memory, bitmap);
        POINT from = {};
        BLENDFUNCTION blend = {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
        done = UpdateLayeredWindow(bar.window, screen, nullptr, &bar.size, memory, &from, 0, &blend, ULW_ALPHA) != FALSE;
        if (!done) Log(L"marks: could not be drawn (%lu)", GetLastError());
        SelectObject(memory, before);
    }
    if (bitmap) DeleteObject(bitmap);
    if (memory) DeleteDC(memory);
    ReleaseDC(nullptr, screen);
    return done;
}

}  // namespace tbf
