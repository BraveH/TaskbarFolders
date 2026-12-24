#include "helper.h"

#include <dwmapi.h>
#include <imm.h>
#include <propkey.h>
#include <propvarutil.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include <algorithm>
#include <set>
#include <thread>
#include <vector>

#include "../common/inject.h"
#include "../common/product.h"
#include "../open/dock.h"
#include "../shell/config.h"
#include "../shell/log.h"

namespace tbf::helper {
namespace {

constexpr UINT_PTR kLookTimer = 1, kPointerTimer = 2;
constexpr UINT kLookMs = 2000;
constexpr UINT kOwnerTaken = WM_APP + 5;  // to the helper from itself: whether the panel has taken the window; and of which opening
constexpr ULONGLONG kPatience = 3 * 60 * 1000;  // for a Dock that is not there yet, or not any more
constexpr ULONGLONG kStillTheSame = 10 * 1000;  // so long the Dock may take to do something about a click
constexpr ULONGLONG kSlowStart = 3 * 1000;      // and mostly takes less than this
constexpr ULONGLONG kJustNow = 250;
constexpr ULONGLONG kAsking = 450;              // so long after the pointer has come to rest the Dock may still show a card
constexpr ULONGLONG kLeaving = 700;             // or after it has left the icon, or a press on it, as the Dock lays itself out anew
constexpr ULONGLONG kTelling = 120;             // so often it is told to look at the windows again while they take turns
constexpr ULONGLONG kForgotten = 500;           // and so long after that it does not know one that had gone by then
constexpr UINT kTurn = 30;                      // for one of them: less than the Dock waits before it shows a card
constexpr size_t kSpare = 16;                   // so many of them come and go in that time

struct Standing {  // one of a folder's windows
    HWND window;
    ULONGLONG told;  // when the Dock was first told to look again after it had gone; 0 if it has not been
};

struct Known {  // a folder
    LPARAM number = 0, older = 0;  // by its identifier, and by the identity it may have had before there were any
    std::wstring appId, name;
    std::wstring identity;      // the Dock's for it; its own if it is not among the pins
    bool pinned = false;
    int place = -1;             // among the pins
    std::vector<Standing> windows;  // alike, and one of them is there to be seen: see TakeTurns
    size_t shown = 0;
    HWND owner = nullptr;       // the one the panel has, while the folder is open
    bool open = false;
    bool taken = false;         // and the panel has it by now
    DWORD token = 0;            // of that opening
    ULONGLONG asked = 0;        // when the panel was asked to open it; 0 once it has
    ULONGLONG closed = 0;       // when it was
    bool under = false;         // the pointer is at its icon
    ULONGLONG until = 0;        // its windows take turns, wherever the pointer is
    ULONGLONG told = 0;         // when the Dock was last told of them
    ULONGLONG turned = 0;       // and when one last took over from another
    bool opening = false;       // what the last click seen to was for: else to close it
    std::vector<ULONGLONG> seen;  // the clicks seen to that the Dock has not come with yet
    ULONGLONG came = 0;         // when it last did
};

struct Press {  // of the mouse on a folder's icon
    LPARAM number = 0;
    POINT at = {};
    LONG slack = 0;       // moved further, it is a drag
    bool wasOpen = false;
    DockRequest request = {};
    ULONGLONG when = 0;
};

std::wstring g_data;
DWORD g_host, g_dock;
HWND g_window, g_panel;
HWINEVENTHOOK g_hook;
ConfigStore g_store;
std::vector<Known> g_folders;
std::set<LPARAM> g_running;
Press g_press, g_last;
std::vector<dock::Row> g_rows;  // on each of its screens
unsigned long long g_stamp;    // of what the pins were read from
bool g_own, g_agreed;          // the Dock's list is its own; it has been seen to be laid out as worked out
int g_unheard, g_wrong;        // clicks seen to that the Dock never came with, and those it came with for another, in a row
ULONGLONG g_lastDock, g_pressedAt;
Microsoft::WRL::ComPtr<ITaskbarList> g_taskbar;
bool g_watching;               // where the pointer is
constexpr int kMostWrong = 2;  // more, and the Dock is not laid out as worked out
HWND g_before;                 // what was in front when the Dock was pressed, which takes the keyboard from nobody

Known* Folder(LPARAM number) {
    const auto found = std::find_if(g_folders.begin(), g_folders.end(), [number](const Known& folder) { return folder.number == number || folder.older == number; });
    return found == g_folders.end() ? nullptr : &*found;
}

Known* Folder(HWND window) {
    const auto found = std::find_if(g_folders.begin(), g_folders.end(), [window](const Known& folder) {
        return std::any_of(folder.windows.begin(), folder.windows.end(), [window](const Standing& one) { return one.window == window; });
    });
    return window && found != g_folders.end() ? &*found : nullptr;
}

DWORD PanelProcess() {
    DWORD process = 0;
    GetWindowThreadProcessId(g_panel, &process);
    return process;
}

void PutAway(const Known& folder) {
    PostMessageW(g_panel, kStandInMessage, 0, folder.token);  // which tells us when it has
}

// The panel answers once it has opened the folder. That is not waited for here: windows are to take turns meanwhile.
void AskFor(const DockRequest& request) {
    AllowSetForegroundWindow(PanelProcess());
    std::thread([panel = g_panel, asked = request]() mutable {
        COPYDATASTRUCT message = {kDockRequest, sizeof(asked), &asked};
        DWORD_PTR taken = 0;
        SendMessageTimeoutW(panel, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&message), SMTO_ABORTIFHUNG, 1000, &taken);
    }).detach();
}

// The Dock comes with a click on this folder. Whether it has been seen to; and if not, whether it was where the icon was
// thought to be, which is how a layout is learnt to be as worked out, or not to be.
bool SeenTo(Known& folder) {
    const ULONGLONG now = GetTickCount64();
    while (!folder.seen.empty() && now - folder.seen.front() > kStillTheSame) folder.seen.erase(folder.seen.begin());
#ifdef TBF_TEST
    Log(L"helper: the Dock comes for %s, seen to %zu", folder.name.c_str(), folder.seen.size());
#endif
    if (!folder.seen.empty()) {
        folder.seen.erase(folder.seen.begin());
        g_unheard = g_wrong = 0;
        g_agreed = true;
        return true;
    }
    if (g_last.number && now - g_last.when < kStillTheSame) {
        if (g_last.number == folder.number) g_wrong = 0, g_agreed = true;
        else ++g_wrong;
    }
    g_last = {};
    return false;
}

// To the program that was in front: we have been brought there for nothing.
void GiveBack() {
    if (g_before && IsWindowVisible(g_before) && !IsIconic(g_before) && SetForegroundWindow(g_before)) return;
    for (HWND window = GetTopWindow(nullptr); window; window = GetWindow(window, GW_HWNDNEXT)) {
        DWORD process = 0, cloaked = 0;
        RECT at = {};
        GetWindowThreadProcessId(window, &process);
        if (process == GetCurrentProcessId() || !IsWindowVisible(window) || IsIconic(window) || !IsWindowEnabled(window) ||
            (GetWindowLongPtrW(window, GWL_EXSTYLE) & (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE)) || !GetWindowRect(window, &at) || IsRectEmpty(&at) ||
            (SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked))
            continue;
        SetForegroundWindow(window);
        return;
    }
}

// The Dock takes a folder with a window for a program that runs: it brings it forward, or puts it away.
void Clicked(Known& folder) {
    const ULONGLONG now = GetTickCount64();
    // Once for each click, or by a key; but it may try more than one way to bring a window forward. And Windows may bring us
    // forward too, when a program closes. That is no click.
    const bool key = GetAsyncKeyState(VK_LWIN) < 0 || GetAsyncKeyState(VK_RWIN) < 0;
#ifdef TBF_TEST
    Log(L"helper: %s brought forward, %llu ms after the press, open %d, came for it %d", folder.name.c_str(), now - g_pressedAt, folder.open, folder.came >= g_pressedAt);
#endif
    if (!key && (folder.came >= g_pressedAt || now - g_pressedAt > kSlowStart)) {
        if (!folder.open) return GiveBack();
        AllowSetForegroundWindow(PanelProcess());
        PostMessageW(g_panel, kTakeFocus, 0, 0);
        return;
    }
    folder.came = now;
    if (SeenTo(folder)) {
        if (!folder.opening) return GiveBack();
        AllowSetForegroundWindow(PanelProcess());
        PostMessageW(g_panel, kTakeFocus, 0, 0);
        return;
    }
    if (folder.open) return PutAway(folder);
    // Not surely on the icon, as far as could be told here: the pointer is still near it.
    dock::Click click;
    POINT cursor = {};
    GetCursorPos(&cursor);
    click.trail.push_back({cursor, 0});
    click.starter = g_dock;
    DockRequest request = {};
    if (dock::Find(folder.appId, click, request)) AskFor(request);
    else GiveBack();
}

HWND Shown(const Known& folder) { return folder.windows.empty() ? nullptr : folder.windows[folder.shown].window; }

// Only those that matter: with a program in the way that looks at each such call, all of them take a while.
void Stand(const Known& folder, HWND after) {
    for (const HWND window : {Shown(folder), folder.owner == Shown(folder) ? nullptr : folder.owner})
        if (window) SetWindowPos(window, after, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
}

bool Identify(HWND window, const std::wstring& identity) {
    Microsoft::WRL::ComPtr<IPropertyStore> store;
    PROPVARIANT id;
    if (FAILED(SHGetPropertyStoreForWindow(window, IID_PPV_ARGS(&store))) || FAILED(InitPropVariantFromString(identity.c_str(), &id))) return false;
    const HRESULT set = store->SetValue(PKEY_AppUserModel_ID, id);
    PropVariantClear(&id);
    return SUCCEEDED(set);
}

// Explorer's own taskbar, should it be there too, and Alt+Tab are not to show what is no program.
void KeepOffLists(HWND window) {
    if (!g_taskbar && (FAILED(CoCreateInstance(CLSID_TaskbarList, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&g_taskbar))) || FAILED(g_taskbar->HrInit())))
        g_taskbar = nullptr;
    if (g_taskbar) g_taskbar->DeleteTab(window);
}

void Drop(Known& folder) {
    const std::vector<Standing> windows = std::move(folder.windows);
    folder.windows.clear();
    folder.owner = nullptr;
    folder.shown = 0;
    folder.open = false;
    for (const Standing& one : windows) DestroyWindow(one.window);
}

// One more window for a folder, hidden as yet.
bool Make(Known& folder) {
    // Of no size: there is nothing to see. It has a name, without which the Dock takes it for nothing. And it is disabled, as a
    // window with a question open is: Windows does not bring it forward by itself, when a program closes and it is the next.
    RECT at = g_rows.empty() ? RECT() : g_rows.front().island.at;
    if (folder.open) GetWindowRect(g_panel, &at);
    const HWND window = CreateWindowExW(WS_EX_APPWINDOW | WS_EX_NOACTIVATE, kStandInClass, folder.name.c_str(), WS_POPUP | WS_DISABLED, at.left, at.top,
                                        0, 0, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!window) return false;
    if (!Identify(window, folder.identity)) return DestroyWindow(window), false;
    KeepOffLists(window);
    folder.windows.push_back({window, 0});
    return true;
}

// Shows or hides a window without a word to anyone.
void Quietly(HWND window, bool shown) {
    const LONG_PTR style = GetWindowLongPtrW(window, GWL_STYLE);
    SetWindowLongPtrW(window, GWL_STYLE, shown ? style | WS_VISIBLE : style & ~static_cast<LONG_PTR>(WS_VISIBLE));
}

// A program's icon on the Dock shows a card with a picture of each of its windows, 80 ms after the pointer has come to it, or
// 200 ms if there is another's card. A folder has none to show. The Dock looks once more, before the card is there, whether the
// windows are still those it knew as the pointer came, and lets it be if not one is: so for that moment those of a folder take
// turns, and none has another before it is forgotten. There always is one, and the mark stays. It asks for a card once more as
// the pointer leaves an icon that was clicked: it is drawn anew, and is then taken to have the pointer on it.
//
// Nothing is said of it when one takes over from another: for that the Dock would look at all windows there are, which keeps it
// busy just when it has a click to see to. It is told so now and then, and one comes back only after that.
void TakeTurns(Known& folder, bool make = true) {
    const ULONGLONG now = GetTickCount64();
    const size_t before = folder.shown;
    size_t next = 0;
    while (next < folder.windows.size() && (next == before || !folder.windows[next].told || now - folder.windows[next].told < kForgotten)) ++next;
    if (next == folder.windows.size() && (!make || !Make(folder))) return;
    folder.shown = next;
    Quietly(folder.windows[next].window, true);
    Quietly(folder.windows[before].window, false);
    folder.windows[before].told = 0;
#ifdef TBF_TEST
    if (now - folder.turned > 80 && now - folder.turned < 900) Log(L"helper: LATE for %s, %llu ms since the last turn", folder.name.c_str(), now - folder.turned);
#endif
    folder.turned = now;
    if (now - folder.told < kTelling) return;
    folder.told = now;
    for (Standing& one : folder.windows)
        if (!one.told) one.told = now;
    folder.windows[next].told = 0;
    NotifyWinEvent(EVENT_OBJECT_SHOW, folder.windows[next].window, OBJID_WINDOW, CHILDID_SELF);
}

// The timer is the last to be heard: what comes with a click keeps it from it for as long as a card takes.
bool Due(const Known& folder) {
    const ULONGLONG now = GetTickCount64();
    return now < folder.until && now - folder.turned >= kTurn && Shown(folder);
}

LRESULT CALLBACK StandIn(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
        case kStandInOver:
            if (Known* const folder = Folder(window)) {
                Stand(*folder, HWND_BOTTOM);
                folder->open = false;
                folder->owner = nullptr;
                folder->closed = GetTickCount64();
                PostMessageW(g_window, WM_TIMER, 0, 0);
            }
            return 0;
        case WM_WINDOWPOSCHANGED:  // the Dock may still know one that has had its turn, and shows that to bring it forward
            if (Known* const folder = Folder(window); folder && window != Shown(*folder) && IsWindowVisible(window)) {
                Quietly(window, false);
                for (Standing& one : folder->windows)
                    if (one.window == window) one.told = 0;
            }
            return 0;
        case WM_ACTIVATEAPP:  // to each of them
            if (Known* const folder = Folder(window); folder && Due(*folder)) TakeTurns(*folder, false);
            return 0;
        case WM_CLOSE:  // "Close" on the icon's menu; there is nothing to close of a folder that is not open
            if (const Known* const folder = Folder(window); folder && folder->open) PutAway(*folder);
            return 0;
        case WM_ACTIVATE:
            if (Known* const folder = Folder(window); folder && LOWORD(wParam) != WA_INACTIVE) Clicked(*folder);
            return 0;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

// A click on the icon of a program in front makes its window small. Were ours made so, Windows would hide the panel with it
// at once: so that is not let happen, and the folder closes as it always does.
LRESULT CALLBACK Refuse(int code, WPARAM wParam, LPARAM lParam) {
    if (code == HCBT_MINMAX) {
        const WORD how = LOWORD(lParam);
        Known* const folder = Folder(reinterpret_cast<HWND>(wParam));
        if (folder && (how == SW_MINIMIZE || how == SW_SHOWMINIMIZED || how == SW_SHOWMINNOACTIVE || how == SW_FORCEMINIMIZE)) {
            folder->came = GetTickCount64();
            if (!SeenTo(*folder) && folder->open) PutAway(*folder);
            return 1;
        }
    }
    return CallNextHookEx(nullptr, code, wParam, lParam);
}

// On another of Windows' desktops than the one in view, which its windows belong to one of.
bool Elsewhere(HWND window) {
    DWORD cloaked = 0;
    return SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked;
}

// A window for each folder that is to have one, and none for the others.
void Arrange() {
    bool any = false;
    for (Known& folder : g_folders) {
        const bool wanted = folder.open || (folder.pinned && g_dock && g_running.count(folder.number));
        if (Shown(folder) && (!wanted || (!folder.open && Elsewhere(Shown(folder))))) Drop(folder);
        if (wanted && !Shown(folder) && Make(folder) && !folder.open) {
            Stand(folder, HWND_BOTTOM);
            ShowWindow(Shown(folder), SW_SHOWNA);
        }
        for (Standing& one : folder.windows)
            if (one.window != Shown(folder) && IsWindowVisible(one.window)) {
                ShowWindow(one.window, SW_HIDE);
                one.told = 0;
            }
        any = any || Shown(folder);
    }
    if (any && !g_watching) SetTimer(g_window, kPointerTimer, USER_TIMER_MINIMUM, nullptr);
    if (!any && g_watching) KillTimer(g_window, kPointerTimer);
    g_watching = any;
}

// Where the pointer is. Nobody tells of it but by a message for every bit of its way: so it is looked for, often while it is
// moved or near the Dock.
void Watch() {
    static POINT last = {};
    static ULONGLONG moved = 0;
    const ULONGLONG now = GetTickCount64();
    POINT at = {};
    GetCursorPos(&at);
    if (at.x != last.x || at.y != last.y) moved = now;
    last = at;
    bool near_ = false;
    for (Known& folder : g_folders) {
        bool under = false;
        for (const dock::Row& row : g_rows) {
            RECT icon = {};
            if (!PtInRect(&row.island.whole, at)) continue;
            const bool known = row.plain && dock::PinOn(row.island.whole, row.island.at, row.beside, folder.place, row.unit, row.side, icon);
            under = under || !known || dock::Near(icon, row.island.whole, at, row.side, row.room >= dock::kWidens);
        }
        if (folder.under && !under) folder.until = (std::max)(folder.until, now + kLeaving);
        folder.under = under;
        const bool turns = now < folder.until || (under && now - moved <= kAsking);
        if (turns && Shown(folder)) TakeTurns(folder);
        near_ = near_ || turns;
    }
    for (const dock::Row& row : g_rows) {
        RECT around = row.island.whole;
        InflateRect(&around, 300, 300);
        near_ = near_ || PtInRect(&around, at);
    }
    const UINT next = near_ || now - moved < 1000 ? kTurn : now - moved < 30000 ? 120 : 200;
    SetTimer(g_window, kPointerTimer, next, nullptr);
}

// The panel has opened this folder from the Dock: it is that window's from now on.
void Opened(LPARAM number, DWORD token) {
    Known* const folder = Folder(number);
    if (!folder) return;
    if (Shown(*folder) && Elsewhere(Shown(*folder))) Drop(*folder);
    folder->open = true;
    folder->taken = false;
    folder->token = token;
    folder->asked = 0;
    if (!Shown(*folder) && !Make(*folder)) {
        folder->open = false;
        return;
    }
    folder->owner = Shown(*folder);
    Stand(*folder, HWND_TOPMOST);  // as the panel is, which would otherwise go down among the other windows with its owner
    std::thread([panel = g_panel, helper = g_window, owner = folder->owner, token] {
        DWORD_PTR taken = 0;
        SendMessageTimeoutW(panel, kStandInMessage, reinterpret_cast<WPARAM>(owner), token, SMTO_ABORTIFHUNG, 1000, &taken);
        PostMessageW(helper, kOwnerTaken, taken == 1, token);
    }).detach();
}

void Taken(bool taken, DWORD token) {
    const auto folder = std::find_if(g_folders.begin(), g_folders.end(), [token](const Known& one) { return one.open && !one.taken && one.token == token; });
    if (folder == g_folders.end()) return;
    folder->taken = taken;
    if (taken) {
        ShowWindow(Shown(*folder), SW_SHOWNA);
    } else {  // closed again by then
        Stand(*folder, HWND_BOTTOM);
        folder->open = false;
        folder->owner = nullptr;
    }
    Arrange();
}

void ReadFolders() {
    const std::shared_ptr<const Config> config = g_store.Load(g_data);
    if (!config || g_rows.empty()) return;
    const std::vector<std::wstring> pins = dock::PinsOf(g_rows.front(), g_own);
    unsigned long long stamp = g_store.Written() + g_own;
    for (const std::wstring& identity : pins) stamp = stamp * 1099511628211ull + static_cast<unsigned long long>(NumberOf(identity.c_str())) + identity.size();
    if (stamp == g_stamp) return;
    g_stamp = stamp;
    g_agreed = false;
    g_unheard = g_wrong = 0;
    std::vector<Known> now;
    for (const tbf::Folder& folder : config->folders) {
        Known known;
        known.number = NumberOf(folder.id.empty() ? folder.appId.c_str() : folder.id.c_str());
        if (Known* const had = Folder(known.number)) {
            known = std::move(*had);
            had->windows.clear();
        }
        known.older = NumberOf(folder.appId.c_str());
        known.appId = folder.id.empty() ? folder.appId : kAppIdPrefix + folder.id;
        if (dock::PlaceIn(pins, known.appId) < 0 && dock::PlaceIn(pins, folder.appId) >= 0) known.appId = folder.appId;
        const int place = dock::PlaceIn(pins, known.appId);
        const std::wstring identity = place < 0 ? known.appId : pins[place], name = folder.name.empty() ? L"Taskbar Folders" : folder.name;
        known.pinned = place >= 0;
        known.place = place;
        if (Shown(known) && !known.open && (identity != known.identity || name != known.name)) Drop(known);
        known.identity = identity;
        known.name = name;
        now.push_back(std::move(known));
    }
    for (Known& folder : g_folders) Drop(folder);
    g_folders = std::move(now);
}

void CALLBACK Captured(HWINEVENTHOOK, DWORD event, HWND window, LONG, LONG, DWORD, DWORD);

void FindDock() {
    const std::vector<dock::Island> islands = dock::Islands();
    const DWORD process = islands.empty() ? 0 : islands.front().process;
    std::vector<HMONITOR> monitors;
    g_rows.clear();
    for (const dock::Island& island : islands) {
        const HMONITOR monitor = MonitorFromWindow(island.window, MONITOR_DEFAULTTONEAREST);
        if (std::find(monitors.begin(), monitors.end(), monitor) != monitors.end()) continue;
        monitors.push_back(monitor);
        dock::Row row;
        if (dock::RowOn(monitor, islands, row)) g_rows.push_back(std::move(row));
    }
    if (process) g_lastDock = GetTickCount64();
    if (process == g_dock) return;
    if (g_hook) UnhookWinEvent(g_hook);
    g_dock = process;
    g_stamp = 0;
    g_hook = process ? SetWinEventHook(EVENT_SYSTEM_CAPTURESTART, EVENT_SYSTEM_CAPTUREEND, nullptr, Captured, process, 0, WINEVENT_OUTOFCONTEXT) : nullptr;
}

void FindPanel() {
    if (g_panel && IsWindow(g_panel) && GetWindowTextLengthW(g_panel)) return;  // one that has stood down has no name
    inject::Taskbar taskbar;
    const HWND panel = g_host ? inject::PanelOf(g_host) : inject::FindTaskbar(taskbar) ? inject::PanelOf(taskbar.process) : nullptr;
    g_panel = nullptr;
    g_running.clear();
    for (Known& folder : g_folders) Drop(folder);
    DWORD_PTR taken = 0;
    if (!panel) return;
    g_panel = panel;  // it says at once what is open
    if (!SendMessageTimeoutW(panel, kHelperMessage, reinterpret_cast<WPARAM>(g_window), 0, SMTO_ABORTIFHUNG, 1000, &taken) || taken != 1) g_panel = nullptr;
}

void Look() {
    FindDock();
    FindPanel();
    ReadFolders();
    for (Known& folder : g_folders)  // the panel lets go of us before it says so; and Explorer may have ended
        if (folder.open && folder.taken && GetWindow(g_panel, GW_OWNER) != folder.owner) folder.open = false;
    // One takes long enough to make that they are better there before they are needed.
    for (Known& folder : g_folders)
        for (int more = 0; more < 4 && Shown(folder) && folder.windows.size() < kSpare && Make(folder); ++more) {}
    Arrange();
    if (GetTickCount64() - g_lastDock > kPatience) DestroyWindow(g_window);
}

bool Held() {
    return GetAsyncKeyState(GetSystemMetrics(SM_SWAPBUTTON) ? VK_RBUTTON : VK_LBUTTON) < 0;
}

// Whether it was the main button. A tap on a touchpad can be over by now: then by which of them have been down since they
// were last asked for, and if that is more than one, no.
bool ByMainButton() {
    const bool swapped = GetSystemMetrics(SM_SWAPBUTTON) != 0;
    const SHORT main = GetAsyncKeyState(swapped ? VK_RBUTTON : VK_LBUTTON), other = GetAsyncKeyState(swapped ? VK_LBUTTON : VK_RBUTTON),
                middle = GetAsyncKeyState(VK_MBUTTON);
    return main < 0 || ((main & 1) && !other && !middle);
}

void Pressed(HWND window) {
    g_press = {};
    g_pressedAt = GetTickCount64();
    g_before = GetForegroundWindow();
    if (Folder(g_before) || g_before == g_panel) g_before = nullptr;
    // The Dock drops one or another click. What it has not come with by the next one, it will hardly come with any more; and
    // that is not to be taken for one of those.
    for (Known& folder : g_folders)
        while (!folder.seen.empty() && g_pressedAt - folder.seen.front() > kSlowStart) {
            folder.seen.erase(folder.seen.begin());
            ++g_unheard;
        }
#ifdef TBF_TEST
    Log(L"helper: pressed, panel %d, held %d, button %d, wrong %d, unheard %d", g_panel != nullptr, Held(), ByMainButton(), g_wrong, g_unheard);
#endif
    if (!g_panel || !ByMainButton() || GetAsyncKeyState(VK_SHIFT) < 0 || GetAsyncKeyState(VK_CONTROL) < 0) return;
    Press press;
    GetCursorPos(&press.at);
    dock::Row row;
    if (!dock::RowOn(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), dock::Islands(), row) || row.island.window != window) return;
    ReadFolders();
    bool own = false;
    const std::vector<std::wstring> pins = dock::PinsOf(row, own);
    for (Known& folder : g_folders) {
        const int place = dock::PlaceIn(pins, folder.appId);
#ifdef TBF_TEST
        Log(L"helper: %s is pin %d, surely %d, plain %d, own %d, icons %d", folder.name.c_str(), place, dock::Surely(row, place, press.at), row.plain, own, row.icons);
#endif
        if (place < 0 || !dock::Surely(row, place, press.at) ||
            !dock::PinOn(row.island.whole, row.island.at, row.beside, place, row.unit, row.side, press.request.icon))
            continue;
        press.when = GetTickCount64();
        press.number = folder.number;
        press.slack = std::lround(4 * row.unit);
        folder.until = press.when + kLeaving;
        press.wasOpen = folder.open || press.when - folder.closed < kJustNow;
        dock::Ask(row, folder.appId, press.request);
        g_last = press;
        if ((own || g_agreed) && g_wrong < kMostWrong && g_unheard <= kMostWrong) g_press = press;
        return;
    }
}

void Released() {
    const Press press = g_press;
    g_press = {};
    POINT at = {};
    GetCursorPos(&at);
    Known* const folder = press.number ? Folder(press.number) : nullptr;
#ifdef TBF_TEST
    Log(L"helper: released, folder %d, held %d, moved %ld,%ld", folder != nullptr, Held(), at.x - press.at.x, at.y - press.at.y);
#endif
    if (!folder || Held() || (std::max)(std::abs(at.x - press.at.x), std::abs(at.y - press.at.y)) > press.slack) return;
    const ULONGLONG now = GetTickCount64();
    const bool coming = folder->asked && now - folder->asked < kSlowStart;  // on its way: asked once more, the panel closes it again
    folder->opening = !press.wasOpen && !coming;
    folder->seen.push_back(now);
    if (press.wasOpen) return PutAway(*folder);  // unless the press has closed it by itself
    folder->asked = coming ? 0 : now;
    AskFor(press.request);
}

void CALLBACK Captured(HWINEVENTHOOK, DWORD event, HWND window, LONG, LONG, DWORD, DWORD) {
    if (event == EVENT_SYSTEM_CAPTURESTART) Pressed(window);
    else Released();
}

LRESULT CALLBACK Procedure(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    static std::set<LPARAM> told;
    switch (message) {
        case WM_TIMER: wParam == kPointerTimer ? Watch() : Look(); return 0;
        case kFolderRuns:
            if (wParam == 0) told.clear();
            if (wParam == 1) told.insert(lParam);
            if (wParam == 2) {
                g_running = told;
                Arrange();
            }
            return 0;
        case kFolderOpened: Opened(lParam, static_cast<DWORD>(wParam)); return 0;
        case kOwnerTaken: Taken(wParam != 0, static_cast<DWORD>(lParam)); return 0;
        case kClickTaken: {
            Known* const folder = Folder(lParam);
            return folder && SeenTo(*folder);
        }
        case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

HWND MakeWindow(const wchar_t* type, WNDPROC procedure, HWND parent) {
    WNDCLASSEXW windowClass = {sizeof(windowClass)};
    windowClass.lpfnWndProc = procedure;
    windowClass.hInstance = GetModuleHandleW(nullptr);
    windowClass.lpszClassName = type;
    RegisterClassExW(&windowClass);
    return parent ? CreateWindowExW(0, type, L"", 0, 0, 0, 0, 0, parent, nullptr, windowClass.hInstance, nullptr) : nullptr;
}

}  // namespace

bool Wanted() {
    PWSTR path = nullptr;
    const std::wstring roaming = SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &path)) ? path : L"";
    CoTaskMemFree(path);
    return GetFileAttributesW((roaming + L"\\rustyfiles\\settings.toml").c_str()) != INVALID_FILE_ATTRIBUTES || !dock::Islands().empty();
}

int Run(const std::wstring& data, DWORD host) {
    const Handle only(CreateMutexW(nullptr, TRUE, L"Local\\TaskbarFolders.Dock"));
    if (!only || GetLastError() == ERROR_ALREADY_EXISTS) return 0;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE))) return 1;
    g_data = data;
    g_host = host;
    LogOpen(data);
    g_lastDock = GetTickCount64();
    ImmDisableIME(0);  // nobody writes in our windows, and to make one ready for it as the Dock brings it forward takes 100 ms
    MakeWindow(kStandInClass, StandIn, nullptr);
    g_window = MakeWindow(kHelperClass, Procedure, HWND_MESSAGE);
    const HHOOK hook = SetWindowsHookExW(WH_CBT, Refuse, nullptr, GetCurrentThreadId());
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);  // it does little, and that in time
    if (g_window) {
        SetCoalescableTimer(g_window, kLookTimer, kLookMs, nullptr, 500);
        Look();
        MSG message;
        while (GetMessageW(&message, nullptr, 0, 0) > 0) {
            DispatchMessageW(&message);
            for (Known& folder : g_folders)
                if (Due(folder)) TakeTurns(folder);
        }
    }
    if (g_hook) UnhookWinEvent(g_hook);
    for (Known& folder : g_folders) Drop(folder);
    if (hook) UnhookWindowsHookEx(hook);
    g_taskbar = nullptr;
    CoUninitialize();
    return 0;
}

}  // namespace tbf::helper
