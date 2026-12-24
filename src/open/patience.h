// Limits for what TbfOpen.exe asks of others: the taskbar through UI Automation, the shell and its add-ons for
// pictures. On a computer that is busy enough any of them can fail to answer, and this program must not be
// left waiting, one more of it each time something is asked.
#pragma once
#include <windows.h>

#include <uiautomation.h>
#include <wrl/client.h>

namespace tbf::patience {

inline volatile LONG g_beats;

inline void Beat() {
    InterlockedIncrement(&g_beats);
}

// From here on this process ends if there has been no Beat for so long, whatever it is in the middle of.
inline void Watch(DWORD milliseconds) {
    const auto watch = [](void* limit) -> DWORD {
        const DWORD longest = static_cast<DWORD>(reinterpret_cast<ULONG_PTR>(limit));
        for (LONG seen = g_beats;;) {
            Sleep(longest);
            if (g_beats == seen) TerminateProcess(GetCurrentProcess(), 9);
            seen = g_beats;
        }
    };
    if (const HANDLE thread = CreateThread(nullptr, 0, watch, reinterpret_cast<void*>(static_cast<ULONG_PTR>(milliseconds)), 0, nullptr))
        CloseHandle(thread);
}

// Automation that gives up on a program after two seconds, instead of Windows' twenty.
inline HRESULT Automation(Microsoft::WRL::ComPtr<IUIAutomation>& automation) {
    const HRESULT hr = CoCreateInstance(__uuidof(CUIAutomation8), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&automation));
    Microsoft::WRL::ComPtr<IUIAutomation2> timed;
    if (SUCCEEDED(hr) && SUCCEEDED(automation.As(&timed))) {
        timed->put_ConnectionTimeout(2000);
        timed->put_TransactionTimeout(2000);
    }
    return hr;
}

}  // namespace tbf::patience
