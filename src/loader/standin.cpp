#include "standin.h"

#include <windows.h>

#include <propkey.h>
#include <propvarutil.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include <cstdlib>

#include "../common/product.h"

namespace tbf::standin {
namespace {

HWND g_panel;
LPARAM g_token;

void PutAway() {
    PostMessageW(g_panel, kStandInMessage, 0, g_token);  // which tells us when it has
}

LRESULT CALLBACK Procedure(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
        case kStandInOver: DestroyWindow(window); return 0;
        case WM_DESTROY: PostQuitMessage(0); return 0;
        case WM_CLOSE: PutAway(); return 0;  // "Close" on the icon's menu
        case WM_ACTIVATE:                    // brought forward, as the Dock does when the folder is not in front
            if (LOWORD(wParam) != WA_INACTIVE) PutAway();
            return 0;
        case WM_TIMER: {
            // The panel lets go of us before it says so; and Explorer may have ended.
            if (GetWindow(g_panel, GW_OWNER) != window) DestroyWindow(window);
            return 0;
        }
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

// A click on the icon of a program in front puts it away. Were our window made small, Windows would hide the panel with
// it at once: so that is not let happen, and the folder closes as it always does.
LRESULT CALLBACK Refuse(int code, WPARAM wParam, LPARAM lParam) {
    if (code == HCBT_MINMAX) {
        const WORD how = LOWORD(lParam);
        if (how == SW_MINIMIZE || how == SW_SHOWMINIMIZED || how == SW_SHOWMINNOACTIVE || how == SW_FORCEMINIMIZE) {
            PutAway();
            return 1;
        }
    }
    return CallNextHookEx(nullptr, code, wParam, lParam);
}

bool Identify(HWND window, const wchar_t* appId) {
    Microsoft::WRL::ComPtr<IPropertyStore> store;
    PROPVARIANT id;
    if (FAILED(SHGetPropertyStoreForWindow(window, IID_PPV_ARGS(&store))) || FAILED(InitPropVariantFromString(appId, &id))) return false;
    const HRESULT set = store->SetValue(PKEY_AppUserModel_ID, id);
    PropVariantClear(&id);
    return SUCCEEDED(set);
}

// Explorer's own taskbar, should it be there too, is not to show a program that opens and ends with every look.
void KeepOffTaskbar(HWND window) {
    Microsoft::WRL::ComPtr<ITaskbarList> taskbar;
    if (SUCCEEDED(CoCreateInstance(CLSID_TaskbarList, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&taskbar))) &&
        SUCCEEDED(taskbar->HrInit()))
        taskbar->DeleteTab(window);
}

void Pump() {
    MSG message;
    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&message);
}

}  // namespace

int Run(const wchar_t* panel, const wchar_t* token, const wchar_t* appId, const wchar_t* name) {
    g_panel = reinterpret_cast<HWND>(static_cast<INT_PTR>(_wtoi64(panel)));
    g_token = static_cast<LPARAM>(wcstoul(token, nullptr, 10));
    wchar_t type[64] = {};
    if (!IsFolderAppId(appId) || !GetClassNameW(g_panel, type, ARRAYSIZE(type)) || wcscmp(type, kPanelClass) != 0) return 2;
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE))) return 1;
    WNDCLASSEXW windowClass = {sizeof(windowClass)};
    windowClass.lpfnWndProc = Procedure;
    windowClass.hInstance = GetModuleHandleW(nullptr);
    windowClass.lpszClassName = kStandInClass;
    RegisterClassExW(&windowClass);
    // On top as the panel is, which would otherwise go down among the other windows with its owner.
    // Of no size: there is nothing to see. It has a name, for the lists of windows it is in while it is there.
    RECT at = {};
    GetWindowRect(g_panel, &at);
    const HWND window = CreateWindowExW(WS_EX_APPWINDOW | WS_EX_TOPMOST, kStandInClass, name, WS_POPUP, at.left, at.top, 0, 0, nullptr, nullptr,
                                        windowClass.hInstance, nullptr);
    if (window && Identify(window, appId)) {
        const HHOOK hook = SetWindowsHookExW(WH_CBT, Refuse, nullptr, GetCurrentThreadId());
        KeepOffTaskbar(window);
        // The folder opens once the click is over, and is then given to us; or not, if it was closed again by then.
        DWORD_PTR taken = 0;
        for (const ULONGLONG began = GetTickCount64(); !taken && IsWindow(g_panel) && GetTickCount64() - began < 3000;) {
            SendMessageTimeoutW(g_panel, kStandInMessage, reinterpret_cast<WPARAM>(window), g_token, SMTO_ABORTIFHUNG, 1000, &taken);
            Pump();
            if (!taken) Sleep(20);
        }
        if (taken == 1 && IsWindow(window)) {
            ShowWindow(window, SW_SHOWNA);
            SetTimer(window, 1, 500, nullptr);
            MSG message;
            while (GetMessageW(&message, nullptr, 0, 0) > 0) DispatchMessageW(&message);
        }
        if (hook) UnhookWindowsHookEx(hook);
    }
    if (window && IsWindow(window)) DestroyWindow(window);
    CoUninitialize();
    return 0;
}

}  // namespace tbf::standin
