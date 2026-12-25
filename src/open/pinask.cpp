#include "pinask.h"

#include <shlobj.h>
#include <shobjidl.h>
#include <roapi.h>
#include <windows.applicationmodel.h>
#include <windows.foundation.h>
#include <windows.ui.shell.h>
#include <wrl/client.h>
#include <wrl/wrappers/corewrappers.h>

#include "../common/util.h"
#include "../shell/log.h"

namespace tbf::pinask {
namespace {

using ABI::Windows::Foundation::IAsyncInfo;
using ABI::Windows::Foundation::IAsyncOperation;
using ABI::Windows::Foundation::AsyncStatus;
using Microsoft::WRL::ComPtr;
using Microsoft::WRL::Wrappers::HStringReference;
namespace shell = ABI::Windows::UI::Shell;

constexpr ULONGLONG kInStart = 10000;    // Windows takes a moment to notice a new shortcut in the Start menu
constexpr ULONGLONG kAnswer = 300000;    // for the user, who may be reading something else
constexpr ULONGLONG kTooSoon = 1000;     // a no that comes sooner is not the user's: the question was never shown

void Pump(DWORD milliseconds) {
    MsgWaitForMultipleObjects(0, nullptr, FALSE, milliseconds, QS_ALLINPUT);
    MSG message;
    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
}

// Windows only listens to the program in front. A window it has to have, but nothing of it is to be seen, not even a button
// on the taskbar.
HWND InFront() {
    WNDCLASSW type = {};
    type.lpfnWndProc = DefWindowProcW;
    type.hInstance = GetModuleHandleW(nullptr);
    type.lpszClassName = L"TaskbarFolders.PinAsk";
    RegisterClassW(&type);
    const HWND window = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_LAYERED, type.lpszClassName, L"Taskbar Folders", WS_POPUP, 0, 0, 1, 1,
                                        nullptr, nullptr, type.hInstance, nullptr);
    if (!window) return nullptr;
    SetLayeredWindowAttributes(window, 0, 0, LWA_ALPHA);
    ShowWindow(window, SW_SHOW);
    for (int i = 0; i < 20 && GetForegroundWindow() != window; ++i) {
        SetForegroundWindow(window);
        Pump(50);
    }
    return window;
}

bool InStart(const std::wstring& appId) {
    for (const ULONGLONG began = GetTickCount64();; Pump(200)) {
        ComPtr<IShellItem> item;
        if (SUCCEEDED(SHCreateItemInKnownFolder(FOLDERID_AppsFolder, 0, appId.c_str(), IID_PPV_ARGS(&item)))) return true;
        if (GetTickCount64() - began > kInStart) return false;
    }
}

// What came of it: S_OK with an answer in `yes`, S_FALSE if there was none in time.
HRESULT Wait(IAsyncOperation<bool>* asked, bool& yes) {
    ComPtr<IAsyncInfo> how;
    HRESULT hr = asked->QueryInterface(IID_PPV_ARGS(&how));
    AsyncStatus status = AsyncStatus::Started;
    for (const ULONGLONG began = GetTickCount64(); SUCCEEDED(hr) && SUCCEEDED(hr = how->get_Status(&status)) && status == AsyncStatus::Started; Pump(100))
        if (GetTickCount64() - began > kAnswer) return S_FALSE;  // the question stays up, and a yes still makes the pin
    if (FAILED(hr)) return hr;
    if (status != AsyncStatus::Completed) {
        HRESULT error = E_FAIL;
        how->get_ErrorCode(&error);
        return FAILED(error) ? error : E_FAIL;
    }
    boolean answer = false;
    hr = asked->GetResults(&answer);
    yes = answer != false;
    return hr;
}

run::PinAnswer AskNow(const std::wstring& appId, HWND settings) {
    ComPtr<shell::ITaskbarManagerStatics> manage;
    ComPtr<shell::ITaskbarManagerDesktopAppSupportStatics> desktop;  // nothing in it: it is there if a program like this may ask
    ComPtr<shell::ITaskbarManager> taskbar;
    boolean can = false, may = false;
    HRESULT hr = RoGetActivationFactory(HStringReference(RuntimeClass_Windows_UI_Shell_TaskbarManager).Get(), IID_PPV_ARGS(&manage));
    if (SUCCEEDED(hr)) hr = manage.As(&desktop);
    if (SUCCEEDED(hr)) hr = manage->GetDefault(&taskbar);
    if (SUCCEEDED(hr) && !taskbar) hr = E_NOINTERFACE;
    if (SUCCEEDED(hr)) hr = taskbar->get_IsSupported(&can);
    if (FAILED(hr) || !can) {
        Log(L"pins: this Windows cannot be asked for one, 0x%08lX", hr);
        return run::PinAnswer::Unsupported;
    }
    if (!InStart(appId)) {
        Log(L"pins: %s is not in the Start menu", appId.c_str());
        return run::PinAnswer::NotInStart;
    }
    const HWND window = InFront();
    hr = taskbar->get_IsPinningAllowed(&may);
    if (FAILED(hr) || !may) {
        Log(L"pins: Windows does not let itself be asked, 0x%08lX, in front %d", hr, window && GetForegroundWindow() == window);
        return run::PinAnswer::NotAllowed;
    }
    ComPtr<IAsyncOperation<bool>> asked;
    bool yes = false;
    // It may have come after all since the settings looked: then there is nothing to ask.
    if (SUCCEEDED(taskbar->IsCurrentAppPinnedAsync(&asked)) && Wait(asked.Get(), yes) == S_OK && yes) return run::PinAnswer::Yes;
    asked.Reset();
    yes = false;
    const ULONGLONG began = GetTickCount64();
    hr = taskbar->RequestPinCurrentAppAsync(&asked);
    // The window stays in front until then. Windows says no at once if it is not there any more as the question is made;
    // once that is up, the user can go elsewhere.
    if (SUCCEEDED(hr)) hr = Wait(asked.Get(), yes);
    const ULONGLONG took = GetTickCount64() - began;
    if (settings && GetForegroundWindow() == window) SetForegroundWindow(settings);
    Log(L"pins: Windows was asked for %s: %s, 0x%08lX, after %llu ms", appId.c_str(),
        hr == S_FALSE ? L"no answer" : FAILED(hr) ? L"failed" : yes ? L"yes" : L"no", hr, took);
    if (hr == S_FALSE) return run::PinAnswer::None;
    if (FAILED(hr)) return run::PinAnswer::Failed;
    return yes ? run::PinAnswer::Yes : took < kTooSoon ? run::PinAnswer::NotAllowed : run::PinAnswer::No;
}

}  // namespace

run::PinAnswer Ask(const std::wstring& appId, HWND settings) {
    if (FAILED(SetCurrentProcessExplicitAppUserModelID(appId.c_str()))) return run::PinAnswer::Failed;
    if (FAILED(RoInitialize(RO_INIT_SINGLETHREADED))) return run::PinAnswer::Failed;
    const run::PinAnswer answer = AskNow(appId, settings);
    RoUninitialize();
    return answer;
}

}  // namespace tbf::pinask
