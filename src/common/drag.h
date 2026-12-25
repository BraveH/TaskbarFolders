// Whether something is being dragged with the mouse, for the panel and for TbfOpen.exe --drop. While it is, a window of OLE's
// has the mouse, or for what comes from an app or the Start menu one of Windows' own. Windows says so to whoever listens
// (EVENT_SYSTEM_CAPTURESTART), and can be asked later without a word to either.
#pragma once
#include <windows.h>

#include <algorithm>
#include <climits>
#include <cwchar>
#include <vector>

#include "product.h"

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

// The button that is meant at a point of a taskbar `wide` pixels wide, or null. For what it could pin the taskbar opens a gap
// wherever the pointer is, so that it is never on a button: then the one is meant that was there before. The buttons on both
// sides have made room by half of it each, so that is the nearest; but where they begin at the edge only those further on
// have, and it is the next.
inline const Spot* MeantAt(const std::vector<Spot>& spots, HWND bar, LONG wide, POINT point, bool atTheEdge) {
    LONG first = LONG_MAX, last = LONG_MIN;
    for (const Spot& spot : spots)
        if (spot.bar == bar) first = (std::min)(first, spot.at.left), last = (std::max)(last, spot.at.right);
    if (first > last) return nullptr;
    const bool mirrored = first > wide - last;  // they begin at the right edge
    const Spot* nearest = nullptr;
    LONG least = LONG_MAX;
    for (const Spot& spot : spots) {
        if (spot.bar != bar || point.y < spot.at.top || point.y >= spot.at.bottom) continue;
        const LONG after = spot.at.left - point.x, before = point.x - spot.at.right + 1;  // the pointer
        if (atTheEdge && (mirrored ? after : before) > 0) continue;
        const LONG by = (std::max)((std::max)(after, before), 0L);
        if (by >= least) continue;
        least = by;
        nearest = &spot;
    }
    return nearest && least <= (nearest->at.right - nearest->at.left) * (atTheEdge ? 4 : 3) / 4 ? nearest : nullptr;
}

}  // namespace tbf::drag
