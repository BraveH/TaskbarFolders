// Where the buttons of the folders are on the taskbars: TbfOpen.exe --spots (common\run.h). The asking is done
// here: explorer only answers, as it does any screen reader.
#pragma once
#include <windows.h>

#include <uiautomation.h>
#include <wrl/client.h>

#include <vector>

#include "../common/product.h"

namespace tbf::spots {

// Asks for them, as often as is wanted.
class Reader {
public:
    bool Start(HWND panel);  // on the taskbars of the process that has the panel; false if there is none to ask
    std::vector<Spot> Read(bool all = false) const;  // the folders', or all of them: the others without an identity

private:
    struct Bar {
        HWND tray;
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
