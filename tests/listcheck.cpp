// Checks the right-click list's places on this computer without showing anything: both objects must
// be made and must use the tables the places were read for, and what is put into a value must come
// back from the function before its put_, its get_.
//   listcheck.exe [data directory]
#include <windows.h>

#include <inspectable.h>
#include <roapi.h>
#include <winstring.h>

#include <cstdio>
#include <cstring>

#include "../src/common/jumplayout.h"

namespace {

namespace jumplist = tbf::jumplist;

int g_failed;

void Check(bool ok, const wchar_t* what) {
    if (ok) return;
    ++g_failed;
    wprintf(L"FAILED: %s\n", what);
}

template <typename... Args>
HRESULT Call(void* object, DWORD slot, Args... args) {
    using Function = HRESULT(STDMETHODCALLTYPE*)(void*, Args...);
    return reinterpret_cast<Function>((*static_cast<void***>(object))[slot])(object, args...);
}

IUnknown* Make(const wchar_t* name, const IID& iid) {  // ended with the process
    HSTRING className = nullptr;
    IInspectable* object = nullptr;
    IUnknown* wanted = nullptr;
    if (SUCCEEDED(WindowsCreateString(name, static_cast<UINT32>(wcslen(name)), &className)) &&
        SUCCEEDED(RoActivateInstance(className, &object)))
        object->QueryInterface(iid, reinterpret_cast<void**>(&wanted));
    return wanted;
}

struct Point {
    float x, y;
};

}  // namespace

int wmain(int argc, wchar_t** argv) {
    const std::wstring data = argc > 1 ? argv[1] : tbf::DefaultDataDirectory();
    if (FAILED(RoInitialize(RO_INIT_SINGLETHREADED))) return 2;
    IUnknown* wrapper = Make(jumplist::kWrapperClass, jumplist::kWrapperId);
    IUnknown* params = Make(jumplist::kParamsClass, jumplist::kParamsId);
    Check(wrapper && params, L"Windows makes both objects, with the interfaces asked for");
    jumplist::Layout places;
    if (!wrapper || !params || !jumplist::Places(data, wrapper, params, places)) {
        wprintf(L"FAILED: no places for this computer's DLL\n");
        return 1;
    }

    const auto text = [&](jumplist::Param which, const wchar_t* value, const wchar_t* what) {
        HSTRING in = nullptr, out = nullptr;
        WindowsCreateString(value, static_cast<UINT32>(wcslen(value)), &in);
        Check(SUCCEEDED(Call(params, places.params[which], in)) &&
                  SUCCEEDED(Call(params, places.params[which] - 1, &out)) &&
                  wcscmp(WindowsGetStringRawBuffer(out, nullptr), value) == 0,
              what);
        WindowsDeleteString(out);
        WindowsDeleteString(in);
    };
    const auto value = [&](jumplist::Param which, auto put, const wchar_t* what) {
        auto got = decltype(put){};
        Check(SUCCEEDED(Call(params, places.params[which], put)) &&
                  SUCCEEDED(Call(params, places.params[which] - 1, &got)) && memcmp(&got, &put, sizeof(put)) == 0,
              what);
    };
    // Distinct, so that two places swapped would show.
    text(jumplist::AppId, L"an app id", L"AppId");
    text(jumplist::TargetPath, L"C:\\a\\path.lnk", L"TargetPath");
    text(jumplist::DisplayName, L"a name", L"DisplayName");
    value(jumplist::AppIdIsExplicit, static_cast<unsigned char>(1), L"AppIdIsExplicit");
    value(jumplist::Position, Point{12.0f, 34.0f}, L"Position");
    value(jumplist::HorizontalAlign, 1, L"HorizontalAlign");
    value(jumplist::VerticalAlign, 2, L"VerticalAlign");
    value(jumplist::ShowActivate, static_cast<unsigned char>(1), L"ShowActivate");
    value(jumplist::CloseMode, 3, L"CloseMode");
    value(jumplist::TargetWindow, static_cast<unsigned __int64>(0x1234), L"TargetWindow");
    value(jumplist::TargetMonitor, static_cast<unsigned __int64>(0x5678), L"TargetMonitor");
    value(jumplist::PinMode, 2, L"PinMode");
    value(jumplist::Surface, 3, L"Surface");
    value(jumplist::Method, 1, L"Method");

    if (!g_failed) wprintf(L"all checks passed\n");
    return g_failed ? 1 : 0;
}
