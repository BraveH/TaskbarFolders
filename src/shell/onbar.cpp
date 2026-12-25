#include "onbar.h"

#include <initializer_list>

namespace tbf {
namespace {

// The hook is there for one message, which only it understands.
struct {
    HWND tray = nullptr;
    UINT message = 0;
    void (*work)(HWND) = nullptr;
    volatile LONG done = 0;
} g_task;
volatile LONG g_inside;

LRESULT CALLBACK Hook(int code, WPARAM wParam, LPARAM lParam) {
    InterlockedIncrement(&g_inside);
    if (code == HC_ACTION) {
        const auto* const sent = reinterpret_cast<const CWPSTRUCT*>(lParam);
        if (sent->message == g_task.message && sent->hwnd == g_task.tray && InterlockedCompareExchange(&g_task.done, 1, 0) == 0)
            g_task.work(g_task.tray);
    }
    const LRESULT result = CallNextHookEx(nullptr, code, wParam, lParam);
    InterlockedDecrement(&g_inside);
    return result;
}

}  // namespace

HWND TaskbarOn(HMONITOR monitor) {
    for (const wchar_t* name : {L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd"}) {
        for (HWND bar = FindWindowExW(nullptr, nullptr, name, nullptr); bar;
             bar = FindWindowExW(nullptr, bar, name, nullptr)) {
            DWORD process = 0;
            GetWindowThreadProcessId(bar, &process);
            if (process == GetCurrentProcessId() && MonitorFromWindow(bar, MONITOR_DEFAULTTONEAREST) == monitor)
                return bar;
        }
    }
    return nullptr;
}

bool OnBar(HWND tray, void (*work)(HWND)) {
    const DWORD thread = GetWindowThreadProcessId(tray, nullptr);
    g_task.tray = tray;
    g_task.message = RegisterWindowMessageW(L"TaskbarFolders.OnBar");
    g_task.work = work;
    InterlockedExchange(&g_task.done, 0);
    const HHOOK hook = SetWindowsHookExW(WH_CALLWNDPROC, Hook, nullptr, thread);
    if (!hook) return false;
    DWORD_PTR ignored = 0;
    const LRESULT answered = SendMessageTimeoutW(tray, g_task.message, 0, 0, SMTO_ABORTIFHUNG | SMTO_BLOCK, 500, &ignored);
    const DWORD error = GetLastError();
    UnhookWindowsHookEx(hook);
    SetLastError(error);
    // Too late for it now, if it has not begun.
    return InterlockedExchange(&g_task.done, 1) != 0 && answered;
}

void OnBarOver() {
    while (InterlockedCompareExchange(&g_inside, 0, 0) != 0) Sleep(10);
}

}  // namespace tbf
