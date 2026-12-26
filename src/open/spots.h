// Where the buttons of the folders are on the taskbars: TbfOpen.exe --spots (common\run.h). The asking is done
// here: explorer only answers, as it does any screen reader.
#pragma once
#include <windows.h>

#include <uiautomation.h>
#include <wrl/client.h>

#include <vector>

#include "../common/product.h"

namespace tbf::spots {

// In place of an identity, on Windows 10: an app that is not running, or one that is only held there to be pinned.
constexpr wchar_t kIdle[] = L"?";

// Asks for them, as often as is wanted.
class Reader {
public:
    bool Start(HWND panel);  // on the taskbars of the process that has the panel; false if there is none to ask
    // The folders'. On Windows 10 they are in the list that has the buttons, which slides from row to row where there are
    // more than fit: from its corner they stay where they are.
    std::vector<Spot> Read() const;
    std::vector<Spot> ReadAll() const;  // every button on the taskbar, the others without an identity

private:
    struct Bar {
        HWND tray, list;
        Microsoft::WRL::ComPtr<IUIAutomationElement> element;
    };
    std::vector<Bar> bars_;
    Microsoft::WRL::ComPtr<IUIAutomationCondition> buttons_;
    Microsoft::WRL::ComPtr<IUIAutomationCacheRequest> cache_;
};

// Tells the panel once the buttons have come to rest, and again if they move within the next moment.
// COM must be initialised on this thread, for many threads.
void Tell(HWND panel, DWORD token);

}  // namespace tbf::spots
