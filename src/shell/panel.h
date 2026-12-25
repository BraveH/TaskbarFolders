// The folder panel: a window on a thread of its own inside explorer.
#pragma once
#include <windows.h>

#include <string>
#include <vector>

#include "theme.h"
#include "../common/product.h"

namespace tbf::panel {

struct Options {
    std::wstring dataDirectory;    // config.json and icons\ are here
    std::wstring moduleDirectory;  // the editor sits beside the DLL
    bool takeFocus = true;         // the tests pass false: no focus taken, no owner set
    bool dryLaunch = false;        // log instead of starting anything; build menus without showing them
    bool markPins = false;         // bars under the folders' buttons on the taskbar
    bool ownTaskbar = true;        // it is Windows' own, whose elements can be looked at
};

bool Start(HINSTANCE instance, const Options& options);
bool Ready();
void Toggle(const OpenRequest& request);  // from any thread; only posts a message
bool Healthy();  // false once the panel has faulted too often to be handed clicks
void Stop();     // returns once the panel has released everything

#ifdef TBF_TEST
unsigned long DeviceReferencesLeft();  // on the graphics device, after Stop: 0
long ThumbnailsLeft();                 // window pictures not given back: 0 after Stop
long Recolours();                      // times the graphics were made again for Windows' colours
void Trouble(long lose, long unable);  // the next so many openings lose the device; it then cannot be made so many times

struct Picture {
    float scale = 1;
    SIZE monitor = {1920, 1080};
    std::vector<int> into;  // items to open, one folder after another
    float scrolledRows = 0;
    int selected = -1;
    int hover = -1;
    std::wstring side;      // of the taskbar: "top", "left", "right"; else at the bottom
    std::wstring language;  // instead of the configuration's
    std::wstring search;    // what is typed
    std::wstring rename;    // the selected item's new name, as it is typed
    bool ask = false;       // before opening everything
    bool notice = false;    // that something was removed
    int moving = -1, before = -1, inside = -1;  // an item being dragged, and where it would go
    std::vector<int> running;
    Theme colours;  // dark unless the test says otherwise
};
// Draws a folder as it would look on such a monitor into a PNG file. No window is shown.
bool RenderPng(const std::wstring& path, const std::wstring& dataDirectory, const std::wstring& appId,
               const Picture& picture);
#endif

}  // namespace tbf::panel
