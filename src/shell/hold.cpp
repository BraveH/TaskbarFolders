#include "hold.h"

#include "log.h"

namespace tbf {
namespace {

// An auto-hiding taskbar only ever hides from a timer of its own, number 2 on the primary and the
// secondary taskbar alike (TrayUI::OnTimer and CSecondaryTray::_OnTimer, Windows 11 build 22631).
constexpr UINT_PTR kTaskbarHideTimer = 2;

HWND volatile g_held;  // read on the taskbar's thread
volatile LONG g_inside;  // calls of the hook that are running
HWND g_hooked;           // a window of the last thread hooked
HHOOK g_hook;          // these two belong to the panel's thread
DWORD g_thread;

// The timer's message goes no further. The timer keeps running, so the first tick after the release
// hides the taskbar as it always would.
LRESULT CALLBACK DropHideTimer(int code, WPARAM wParam, LPARAM lParam) {
    InterlockedIncrement(&g_inside);
    if (code == HC_ACTION) {
        MSG* const message = reinterpret_cast<MSG*>(lParam);
        if (message->message == WM_TIMER && message->wParam == kTaskbarHideTimer && message->hwnd == g_held)
            message->message = WM_NULL;
    }
    const LRESULT result = CallNextHookEx(nullptr, code, wParam, lParam);
    InterlockedDecrement(&g_inside);
    return result;
}

}  // namespace

void HoldTaskbar(HWND tray) {
    DWORD process = 0;
    const DWORD thread = tray ? GetWindowThreadProcessId(tray, &process) : 0;
    if (!thread || process != GetCurrentProcessId()) tray = nullptr;
    g_held = tray;
    if (g_hook && (!tray || thread != g_thread)) {
        UnhookWindowsHookEx(g_hook);
        g_hook = nullptr;
    }
    if (tray && !g_hook) {
        g_hook = SetWindowsHookExW(WH_GETMESSAGE, DropHideTimer, nullptr, thread);
        g_thread = thread;
        g_hooked = tray;
        if (!g_hook) Log(L"panel: could not hold the taskbar up (%lu)", GetLastError());
    }
}

void EndTaskbarHold() {
    HoldTaskbar(nullptr);
    if (!g_hooked) return;
    // The thread answers from its message loop, so by then a call that had only just begun or had
    // all but ended is over too; one that is still pumping messages is waited for.
    DWORD_PTR ignored = 0;
    SendMessageTimeoutW(g_hooked, WM_NULL, 0, 0, SMTO_ABORTIFHUNG, 2000, &ignored);
    for (int wait = 0; wait < 2000 && InterlockedCompareExchange(&g_inside, 0, 0); ++wait) Sleep(1);
    g_hooked = nullptr;
}

}  // namespace tbf
