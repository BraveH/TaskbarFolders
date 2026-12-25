// Whether something is being dragged with the mouse, for the panel and for TbfOpen.exe --drop. While it is, a window of OLE's
// has the mouse, or for what comes from an app or the Start menu one of Windows' own. Windows says so to whoever listens
// (EVENT_SYSTEM_CAPTURESTART), and can be asked later without a word to either.
#pragma once
#include <windows.h>

#include <cwchar>

namespace tbf::drag {

inline bool Drags(HWND window) {  // one of those
    wchar_t name[32] = {};
    return window && GetClassNameW(window, name, ARRAYSIZE(name)) &&
           (wcscmp(name, L"CLIPBRDWNDCLASS") == 0 || wcscmp(name, L"DragWindow") == 0);
}

// Its own thread is asked: the program that something is dragged out of need not be in front.
inline bool UnderWay(HWND dragger) {
    GUITHREADINFO about = {sizeof(about)};
    const DWORD thread = dragger ? GetWindowThreadProcessId(dragger, nullptr) : 0;
    return thread && GetGUIThreadInfo(thread, &about) && about.hwndCapture == dragger;
}

// The taskbar at a point of the screen, or null.
inline HWND TaskbarAt(POINT at) {
    const HWND under = WindowFromPoint(at), root = under ? GetAncestor(under, GA_ROOT) : nullptr;
    wchar_t name[32] = {};
    const bool is = root && GetClassNameW(root, name, ARRAYSIZE(name)) &&
                    (wcscmp(name, L"Shell_TrayWnd") == 0 || wcscmp(name, L"Shell_SecondaryTrayWnd") == 0);
    return is ? root : nullptr;
}

}  // namespace tbf::drag
