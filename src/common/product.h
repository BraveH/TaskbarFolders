// Names and messages shared by the shell DLL, the loader, the pin stub and the tests.
#pragma once
#include <windows.h>

namespace tbf {

// A folder's pin carries this AppUserModelID prefix; the hook acts on nothing else.
constexpr wchar_t kAppIdPrefix[] = L"TaskbarFolders.Folder.";
// The first test pin, made before folders had identifiers. A folder may claim it.
constexpr wchar_t kTestAppId[] = L"TaskbarFolders.SpikeTest";

inline bool IsFolderAppId(const wchar_t* appId) {
    return appId && (wcsncmp(appId, kAppIdPrefix, ARRAYSIZE(kAppIdPrefix) - 1) == 0 ||
                     wcscmp(appId, kTestAppId) == 0);
}

// Kernel object names carry explorer's process id, so a restarted explorer starts clean.
constexpr wchar_t kLoadedMutex[] = L"Local\\TaskbarFolders.Loaded.";  // held while the DLL is in
constexpr wchar_t kUnloadEvent[] = L"Local\\TaskbarFolders.Unload.";  // set it to take the DLL out

constexpr wchar_t kPanelClass[] = L"TaskbarFolders.Panel";
constexpr wchar_t kPanelTitle[] = L"TaskbarFolders panel";

// Open (or close) a folder: WM_COPYDATA to the panel window with this id and an OpenRequest.
constexpr ULONG_PTR kOpenRequest = 0x54424601;
struct OpenRequest {
    LONG anchorX;  // the pin button's top-left on screen, in pixels
    LONG anchorY;
    wchar_t appId[96];
};

// Put a folder's shortcut on the taskbar, in the place of its old pin if it names one (shell\pins.h):
// WM_COPYDATA to the panel window with this id and a PinRequest. Answered at once, done just after.
constexpr ULONG_PTR kPinRequest = 0x54424602;
struct PinRequest {
    wchar_t appId[96];
    wchar_t shortcut[MAX_PATH];
    wchar_t replaces[MAX_PATH];  // the pinned shortcut this takes the place of; empty for a new pin
};

// The panel's timer that hides it once the closing animation is over. The leak test sends its
// WM_TIMER at once rather than waiting.
constexpr UINT_PTR kHideTimer = 2;
// The timer that moves a paged folder from one page to another. The tests send it too.
constexpr UINT_PTR kSlideTimer = 10;
// A sideways swipe of the wheel or touchpad has gone quiet: the pages settle. The tests send it too.
constexpr UINT_PTR kSnapTimer = 11;
// A step into or out of a folder has finished. The tests send it too.
constexpr UINT_PTR kSettleTimer = 3;
// The panel has been open long enough to have its pin's button watched. The tests send it too.
constexpr UINT_PTR kFollowTimer = 12;

// Read-only questions about the panel, for the tests: SendMessage(window, kQueryMessage, question).
constexpr UINT kQueryMessage = WM_APP + 3;
// Preview shows the windows of item `lParam`, as hovering over it does, and answers how many.
enum class Query : WPARAM {
    Open,       // 1 while a folder is shown
    Depth,      // 0 in the root folder
    Scroll,     // pixels
    MaxScroll,  // pixels
    Paints,     // pictures drawn since the panel started
    Thumb,      // MAKELONG(x, y) of the scrollbar thumb's middle, client pixels; -1 if none
    Items,      // in the folder shown
    Selected,   // keyboard or pointer selection, -1 if none
    Cell,       // MAKELONG(x, y) of the middle of item lParam's cell, client pixels; -1 if out of view
    Back,       // MAKELONG(x, y) of the back button, client pixels; -1 if none
    Preview,    // shows item lParam's windows, as hovering over it does; how many there are
    List,       // while a right-click list is up or asked for, the token its answers carry; else 0
    Pages,      // of the folder shown, when it is paged; else 1
    Page,       // the page in view, or the one being slid to
    Sliding,    // 1 while a slide from one page to another is under way
    Dot,        // MAKELONG(x, y) of page lParam's dot, client pixels; -1 if none
    Moving,     // 1 while a step between folders, a page's slide or a picture's fade is under way
    Pins,       // MAKELONG(pins made, requests turned down or failed) since the panel started
    Follow,     // the token the answers of this opening's --follow carry
    Follows,    // times --follow has been started since the panel started
    Callout,    // MAKELONG(where the callout points, from the bubble's left edge; the bubble's width), pixels
};

}  // namespace tbf
