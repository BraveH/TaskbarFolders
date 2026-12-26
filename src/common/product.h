// Names and messages shared by the shell DLL, the loader, the pin stub and the tests.
#pragma once
#include <windows.h>

#include <cwchar>

namespace tbf {

// A folder's pin carries this AppUserModelID prefix; the hook acts on nothing else.
constexpr wchar_t kAppIdPrefix[] = L"TaskbarFolders.Folder.";
// The first test pin, made before folders had identifiers. A folder may claim it.
constexpr wchar_t kTestAppId[] = L"TaskbarFolders.SpikeTest";

inline bool IsFolderAppId(const wchar_t* appId) {
    return appId && (wcsncmp(appId, kAppIdPrefix, ARRAYSIZE(kAppIdPrefix) - 1) == 0 ||
                     wcscmp(appId, kTestAppId) == 0);
}

// The list of buttons in a taskbar, whoever draws it. The taskbar's window is explorer's own and there a moment before
// anything is in it, but the list of Windows' taskbar is made by code in Taskbar.dll. So with a list there and not that DLL,
// looked for in this order, the taskbar is another program's; with neither, it is only just being made.
inline HWND ButtonsOf(HWND taskbar) {
    const HWND bar = taskbar ? FindWindowExW(taskbar, nullptr, L"ReBarWindow32", nullptr) : nullptr;
    const HWND tasks = bar ? FindWindowExW(bar, nullptr, L"MSTaskSwWClass", nullptr) : nullptr;
    return tasks ? FindWindowExW(tasks, nullptr, L"MSTaskListWClass", nullptr) : nullptr;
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

// The same, asked for by a click on the Dock of RustyFiles (open\dock.h), which is no taskbar of Explorer's: so
// the request says where the icon is and what the Dock looks like.
constexpr ULONG_PTR kDockRequest = 0x54424605;
struct DockRequest {
    RECT icon;     // from the Dock's outer edge to its inner one, in screen pixels
    DWORD side;    // of the screen: shell\layout.h, Side
    DWORD token;   // which opening this is, never 0
    DWORD light;   // the Dock's look; colours are 0xRRGGBB
    UINT32 body, ink;
    UINT32 accent;  // kNoColour: Windows' own
    DWORD cards;         // how large it shows a program's windows, in percent; 0: not at all
    DWORD middleCloses;  // the middle mouse button closes one there
    wchar_t appId[96];
};
constexpr UINT32 kNoColour = 0xFFFFFFFF;

// The Dock marks an icon as running, and treats a click on it so, by the windows of its identity. The panel is one
// window for all folders, so while a folder is open from the Dock a window of TbfLoader.exe stands in for it
// (loader\standin.h) and owns the panel. It sends the panel kStandInMessage with itself and the request's token:
// answered 1 once that folder is open. With no window it says that the icon was pressed again. The panel posts it
// kStandInOver when the folder closes.
constexpr wchar_t kStandInClass[] = L"TaskbarFolders.StandIn";
constexpr UINT kStandInMessage = WM_APP + 16;
constexpr UINT kStandInOver = WM_APP + 1;

// TbfLoader.exe --dock is there for as long as that Dock is (loader\helper.h). It hears a click on a folder's icon as it is
// made, and asks for the folder before the Dock has started anything. Its window makes itself known to the panel with
// kHelperMessage, answered 1, and from then on the panel posts it which folders have something open (kFolderRuns: lParam is
// a folder's number, and wParam 0 before the first, 1 for each, 2 after the last) and that one has been opened from the Dock
// (kFolderOpened: the request's token, the folder's number). TbfOpen.exe, which the Dock starts for the same click, asks it
// with kClickTaken, for the folder with that number, whether that has been seen to: answered 1 once for each such click.
constexpr wchar_t kHelperClass[] = L"TaskbarFolders.Dock";
constexpr UINT kHelperMessage = WM_APP + 17;
constexpr UINT kFolderRuns = WM_APP + 2;
constexpr UINT kFolderOpened = WM_APP + 3;
constexpr UINT kClickTaken = WM_APP + 4;
// To the panel, from one that has the right to give it: the folder that is open may have the keyboard.
constexpr UINT kTakeFocus = WM_APP + 18;

// To the panel, just before the request that opens a folder: lParam is that folder's number, and it is to open with the
// question whether to open everything in it. Answered 1.
constexpr UINT kAskAll = WM_APP + 25;

// A folder's number: made from its identifier, or from an identity with that in it. One from before folders had an
// identifier has a number of its own. Never 0.
inline LPARAM NumberOf(const wchar_t* folder) {
    constexpr size_t kPrefix = ARRAYSIZE(kAppIdPrefix) - 1;
    const bool more = _wcsnicmp(folder, kAppIdPrefix, kPrefix) == 0;  // after a dot there, what stands for its name and picture
    if (more) folder += kPrefix;
    ULONGLONG number = 14695981039346656037ull;
    for (; *folder && !(more && *folder == L'.'); ++folder) {
        const wchar_t c = *folder >= L'A' && *folder <= L'Z' ? static_cast<wchar_t>(*folder + 32) : *folder;
        number = (number ^ c) * 1099511628211ull;
    }
    return static_cast<LPARAM>(number ? number : 1);
}

// Put a folder's shortcut on the taskbar, in the place of its old pin if it names one (shell\pins.h):
// WM_COPYDATA to the panel window with this id and a PinRequest. Answered at once, done just after: how it went is
// asked for with kPinOutcome.
constexpr ULONG_PTR kPinRequest = 0x54424602;
struct PinRequest {
    wchar_t appId[96];
    wchar_t shortcut[MAX_PATH];
    wchar_t replaces[MAX_PATH];  // the pinned shortcut this takes the place of; empty for a new pin
};

// SendMessage(window, kPinOutcome, 0, NumberOf(identity)): what came of the last pin asked for that folder, with a
// PinOutcome in the upper half of the answer and Windows' own error, if it gave one, in the lower. The editor
// (TaskbarSync.cs) has the same list and says it in words.
constexpr UINT kPinOutcome = WM_APP + 20;
// SendMessage(window, kGiveFront, process, 0): Windows' question whether to pin a folder (open\pinask.h) leaves a window of
// Explorer's in front that nobody sees, and only Explorer can give its place away. True if that process may take it now.
constexpr UINT kGiveFront = WM_APP + 21;
enum class PinOutcome : DWORD {
    Unknown,          // nothing was asked for that folder; also what a panel from before this question answers
    Waiting,          // not done yet, or being tried again
    Done,             // Windows has said that it is on the taskbar
    NoConfiguration,  // config.json could not be read
    NoFolder,         // it is not in there
    NoShortcut,       // the shortcut to pin could not be read
    OtherIdentity,    // it is not that folder's
    OtherProgram,     // it does not start the TbfOpen.exe beside the DLL
    OtherArguments,
    NotItsPin,        // what it was to replace could not be read, or is not a pin of that folder
    NoList,           // Windows' list of pins could not be had
    NoItem,           // Windows does not find the shortcut
    Refused,          // Windows did not make the pin
};

// Where the folders' buttons are on the taskbars (open\spots.h): WM_COPYDATA to the panel window with this
// id and as much of a Spots as there are.
constexpr ULONG_PTR kSpots = 0x54424603;
constexpr size_t kMostSpots = 64;
struct Spot {
    HWND bar;  // the taskbar it is on; or on Windows 10, for the marks, the list of buttons in it
    RECT at;   // from that window's corner, in pixels
    wchar_t appId[96];
};
struct Spots {
    DWORD token, count;
    Spot spots[1];
};

// What the taskbar's list of a program has in it (common\run.h, kEntries): WM_COPYDATA to the panel window with this id, the
// menu's token as a DWORD, then text: a line with a title for each part, and under it a line for each entry with its words,
// the file with its picture, its target, arguments and working directory, a tab between them.
constexpr ULONG_PTR kEntriesFound = 0x54424606;
constexpr DWORD kMostEntriesBytes = 256 * 1024;

// What is typed next in a search for files: WM_COPYDATA to the window TbfOpen.exe --find has told of
// (common\run.h), with this id and the text.
constexpr ULONG_PTR kFindRequest = 0x54424604;

// Something is being dragged with the mouse, and the pointer is on a taskbar or a folder is open: TbfOpen.exe --drop
// (open\drop.h) is there until it is let go. Windows' taskbar turns away what is dropped on a pin, so after a moment on one
// it asks for that folder, and lies unseen on the panel to be dropped on in its place: what is dropped is read there, and
// not in explorer.
constexpr wchar_t kDropClass[] = L"TaskbarFolders.Drop";
// WM_COPYDATA to the panel window with this id and a DragRequest: that it is there, or with an identity that this folder is
// wanted. Answered 0 once the panel has no more use for it.
constexpr ULONG_PTR kDragRequest = 0x54424607;
struct DragRequest {
    HWND window;   // its own
    DWORD token;   // the one it was started with
    LONG anchorX;  // as in OpenRequest
    LONG anchorY;
    RECT avoid;    // the Start menu, which nothing can be put in front of; empty: it is not there
    wchar_t appId[96];
};
// Posted to its window: where the panel is, two pixels to a parameter, left and top, right and bottom. All 0: nowhere.
constexpr UINT kDropPlace = WM_APP + 1;
// SendMessage(panel, kDragMessage, token, MAKELPARAM(x, y)): what is dragged is there, on the screen. Answered with a DropOn,
// and above its byte a number that is another one wherever the folder or directory is another.
constexpr UINT kDragMessage = WM_APP + 22;
constexpr LPARAM kDragAway = 0x7FFF7FFF, kDragOver = 0x7FFF7FFE, kDragDropped = 0x7FFF7FFD;  // not on the panel; let go elsewhere; here
constexpr LPARAM kDragAsking = 0x7FFF7FFC;  // let go here with the right button: Windows asks what to do with it
enum class DropOn : BYTE {
    Nothing,
    Folder,     // an item of it is made
    Directory,  // it goes there
};
// SendMessage(panel, kDropAsk, token, 0): the panel sends the window a DropInto, WM_COPYDATA with this id, before it answers 1.
constexpr UINT kDropAsk = WM_APP + 23;
constexpr ULONG_PTR kDropInto = 0x54424608;
struct DropInto {
    DropOn on;
    int index;           // the first item's place in the folder
    wchar_t text[2048];  // edit::Text of the folder, or the directory
};
// What came of it: WM_COPYDATA to the panel window with this id and a Dropped.
constexpr ULONG_PTR kDropped = 0x54424609;
struct Dropped {
    DWORD token;
    DropOn on;
    int count;          // of things that are there now
    wchar_t name[260];  // the first one's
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
    Callout,    // MAKELONG(where the callout points, from the bubble's corner; the bubble's size that way), pixels
    Kind,       // 0 a folder, 1 what a search found, 2 the question before everything is opened
    Part,       // MAKELONG(x, y) of button lParam (shell\draw.h, Part), client pixels; -1 if there is none
    Renaming,   // the item being renamed, or -1
    Lifted,     // the item being moved, or -1
    Running,    // 1 if item lParam has the bar of an open program
    Look,       // the token TbfOpen.exe answers with for a live folder
    Menu,       // how many rows our menu has while it is up; for lParam -1 which menu it is, for others the command of that row
    Marks,      // MAKELONG(bars on the taskbar, the token TbfOpen.exe answers with for where the buttons are)
    Readers,    // objects handed to screen readers and not given back yet
    Dragging,   // MAKELONG(1 while something is dragged in from outside, 1 if the panel is kept open)
};

}  // namespace tbf
