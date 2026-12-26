// The Dock of RustyFiles (github.com/gelenmedya/rustyfiles): a taskbar of its own, floating at an edge of the screen.
// A folder's icon there starts TbfOpen.exe, as any program's does its program. TbfLoader.exe --dock (loader\helper.h)
// asks for what is here too.
#pragma once
#include <windows.h>

#include <string>
#include <vector>

#include "../common/product.h"
#include "dockplace.h"

namespace tbf::dock {

// The Dock is up to three of these on each screen.
struct Island {
    HWND window = nullptr;
    RECT whole = {};  // the window, which stays as it is while what is in it grows
    RECT at = {};     // the part of it that is there, on the screen
    DWORD process = 0;
};
std::vector<Island> Islands();

// The program that has the Dock, which is the file manager too. Empty if there is none.
std::wstring Program();

// The one with the pins on a screen, and how its icons stand.
struct Row {
    Island island;
    Side side = Side::Bottom;
    float scale = 1, unit = 1, peak = 1;
    LONG beside = 0;
    int icons = 0, lines = 0;
    float room = 0;                   // for the icons to grow into, at each end of the row, in units
    bool plain = false;               // they stand as dockplace.h works it out
    std::wstring settings;            // what is in the Dock's settings
    std::wstring pinsFile, lookFile;  // where the rest is
};
bool RowOn(HMONITOR monitor, const std::vector<Island>& islands, Row& row);

// The identities of the pins on it, in their order. Until its user changes something on it, the Dock shows those of
// Windows' taskbar: then `own` is false, and one or another may be missing on the Dock.
std::vector<std::wstring> PinsOf(const Row& row, bool& own);

// Whether a click at `at` is surely on the icon of that place.
bool Surely(const Row& row, int place, POINT at);

// Fills in all of a request but the icon.
void Ask(const Row& row, const std::wstring& appId, DockRequest& request);

// What is known of the click that started this program.
struct Click {
    std::vector<Moment> trail;   // where the pointer has been
    HMONITOR monitor = nullptr;  // the one that whoever started us named, if it did
    DWORD starter = 0;           // its process
};

// To be asked at once: Windows remembers the pointer's last 64 places, and no more.
Click Remember();

// Whether it was the Dock that started this program.
bool Started(const Click& click);

// Whether a folder that is being opened was clicked on the Dock, or the Dock is the only bar on that screen. If so, the
// request for it.
bool Find(const std::wstring& appId, const Click& click, DockRequest& request);

// Whether TbfLoader.exe --dock has already seen to the click that started this program.
bool Taken(const std::wstring& appId);

// Has it run from now on, if it does not.
void Attend();

}  // namespace tbf::dock
