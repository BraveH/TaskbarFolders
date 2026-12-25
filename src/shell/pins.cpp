#include "pins.h"

#include <windows.h>

#include <propsys.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include "../common/pinned.h"
#include "../common/product.h"
#include "../common/util.h"
#include "config.h"
#include "log.h"

namespace tbf::pins {
namespace {

using Microsoft::WRL::ComPtr;

// What a shortcut says it is, what it starts and with what. An error if it cannot be read.
HRESULT Read(const std::wstring& shortcut, std::wstring& appId, std::wstring& target, std::wstring& arguments) {
    constexpr PROPERTYKEY kAppIdKey = {{0x9F4C2855, 0x9F79, 0x4B39, {0xA8, 0xD0, 0xE1, 0xD4, 0x2D, 0xE1, 0xD5, 0xF3}},
                                       5};
    ComPtr<IShellLinkW> link;
    ComPtr<IPersistFile> file;
    ComPtr<IPropertyStore> properties;
    wchar_t path[MAX_PATH] = L"", line[512] = L"";
    HRESULT hr = CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link));
    if (SUCCEEDED(hr)) hr = link.As(&file);
    if (SUCCEEDED(hr)) hr = file->Load(shortcut.c_str(), STGM_READ);
    if (SUCCEEDED(hr)) hr = link.As(&properties);
    if (SUCCEEDED(hr)) hr = link->GetPath(path, ARRAYSIZE(path), nullptr, 0);
    if (SUCCEEDED(hr)) hr = link->GetArguments(line, ARRAYSIZE(line));
    if (FAILED(hr)) return hr;
    PROPVARIANT value;
    PropVariantInit(&value);
    hr = properties->GetValue(kAppIdKey, &value);
    if (FAILED(hr)) return hr;
    appId = value.vt == VT_LPWSTR && value.pwszVal ? value.pwszVal : L"";
    PropVariantClear(&value);
    target = path;
    arguments = line;
    return S_OK;
}

// Whether both name one file, however its path is written: in other letters, by a short name, through a junction. Only
// files on a drive are opened for it.
bool SameFile(const std::wstring& one, const std::wstring& other) {
    if (CompareStringOrdinal(one.c_str(), -1, other.c_str(), -1, TRUE) == CSTR_EQUAL) return true;
    const auto identify = [](const std::wstring& path, BY_HANDLE_FILE_INFORMATION& file) {
        if (path.size() < 3 || path[1] != L':' || path[2] != L'\\') return false;
        const Handle handle(CreateFileW(path.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                        OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
        return handle && GetFileInformationByHandle(handle.Get(), &file);
    };
    BY_HANDLE_FILE_INFORMATION a, b;
    return identify(one, a) && identify(other, b) && a.dwVolumeSerialNumber == b.dwVolumeSerialNumber &&
           a.nFileIndexHigh == b.nFileIndexHigh && a.nFileIndexLow == b.nFileIndexLow;
}

// Since version 24H2 the list says yes to a new pin and does not make it. What the user would choose in Explorer still
// does, and is only there in Explorer: "Pin to taskbar" in the menu of the shortcut. (Not before: 22631 and also 26100.1742
// leave a word of 22 bytes behind for every pin there is each time they are asked for that menu, in Windows' own list of
// pins; 26300 leaves none. The leak test for pins fails on 26100.1742 by just these. It is once for a folder that gets a pin,
// and up to three times whenever the settings window starts for one that gets none. What was tried against it there: the
// command does nothing unless asked for the menu first, every flag with which it pins leaves the same, given a second
// shortcut it forgets what it was asked, and the list makes no new pin with any of its numbers from 0 to 45.)
bool ListMakesNew() {
    static const bool makes = [] {
        using Version = LONG(WINAPI*)(OSVERSIONINFOW*);
        const auto version = reinterpret_cast<Version>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion"));
        OSVERSIONINFOW windows = {sizeof(windows)};
        return !version || version(&windows) != 0 || windows.dwBuildNumber < 26100;
    }();
    return makes;
}

// S_FALSE if Windows does not offer it, as where a rule of the computer is against it.
HRESULT PinAsInMenu(PCIDLIST_ABSOLUTE id) {
    constexpr UINT kFirst = 1, kLast = 0x7FFF;
    ComPtr<IShellItem> item;
    ComPtr<IDataObject> data;
    ComPtr<IShellExtInit> command;
    ComPtr<IContextMenu> menu;
    HRESULT hr = SHCreateItemFromIDList(id, IID_PPV_ARGS(&item));
    if (SUCCEEDED(hr)) hr = item->BindToHandler(nullptr, BHID_DataObject, IID_PPV_ARGS(&data));
    if (SUCCEEDED(hr)) hr = pinned::List::Command(&command);
    if (SUCCEEDED(hr)) hr = command->Initialize(nullptr, data.Get(), nullptr);
    if (SUCCEEDED(hr)) hr = command.As(&menu);
    if (FAILED(hr)) return hr;
    const HMENU entries = CreatePopupMenu();
    if (!entries) return HRESULT_FROM_WIN32(GetLastError());
    hr = menu->QueryContextMenu(entries, 0, kFirst, kLast, CMF_NORMAL);
    UINT chosen = 0;
    bool there = false;
    for (int i = 0, count = SUCCEEDED(hr) ? GetMenuItemCount(entries) : 0; i < count && !chosen; ++i) {
        const UINT entry = GetMenuItemID(entries, i);
        wchar_t verb[64] = L"";  // by its name, since the same place takes a pin off once there is one
        if (entry < kFirst || entry > kLast ||
            FAILED(menu->GetCommandString(entry - kFirst, GCS_VERBW, nullptr, reinterpret_cast<char*>(verb), ARRAYSIZE(verb))))
            continue;
        if (_wcsicmp(verb, L"taskbarpin") == 0) chosen = entry;
        if (_wcsicmp(verb, L"taskbarunpin") == 0) there = true;
    }
    if (SUCCEEDED(hr)) hr = chosen || there ? S_OK : S_FALSE;
#ifndef TBF_TEST  // a test must not change the taskbar
    if (hr == S_OK && chosen) {
        CMINVOKECOMMANDINFO invoke = {sizeof(invoke)};
        invoke.fMask = CMIC_MASK_FLAG_NO_UI;
        invoke.lpVerb = MAKEINTRESOURCEA(chosen - kFirst);
        invoke.nShow = SW_SHOWNORMAL;
        hr = menu->InvokeCommand(&invoke);
    }
#endif
    DestroyMenu(entries);
    return hr;
}

struct Item {
    PIDLIST_ABSOLUTE id = nullptr;
    Item() = default;
    Item(const Item&) = delete;
    Item& operator=(const Item&) = delete;
    ~Item() { ILFree(id); }
};

}  // namespace

bool Result::Passing() const {
    if (outcome == PinOutcome::NoConfiguration || outcome == PinOutcome::NoShortcut) return true;
    switch (error) {
        case HRESULT_FROM_WIN32(ERROR_SHARING_VIOLATION):
        case HRESULT_FROM_WIN32(ERROR_LOCK_VIOLATION):
        case STG_E_SHAREVIOLATION:
        case STG_E_LOCKVIOLATION: return true;
        default: return false;
    }
}

Result Put(const std::wstring& appId, const std::wstring& shortcut, const std::wstring& replaces,
           const std::wstring& moduleDirectory, const std::wstring& dataDirectory) {
    const auto refuse = [](PinOutcome outcome, const wchar_t* why, HRESULT hr = S_OK) {
        Log(L"pins: not made, %s, 0x%08lX", why, hr);
        return Result{outcome, hr};
    };
    ConfigStore store;
    const std::shared_ptr<const Config> config = store.Load(dataDirectory);
    if (!config) return refuse(PinOutcome::NoConfiguration, L"the folders could not be read");
    // Only our own kind of identity: a folder claiming another program's could take that pin's place.
    // What is put there starts our stub and only opens that folder (any program may ask, and the stub
    // does other things too); what it replaces is a pin of the same folder, under the same identity or
    // an earlier one, and may be of an earlier copy, elsewhere.
    const Folder* const folder = IsFolderAppId(appId.c_str()) ? config->Find(appId.c_str()) : nullptr;
    if (!folder) return refuse(PinOutcome::NoFolder, L"it is not one of the folders");
    std::wstring identity, target, arguments;
    if (const HRESULT hr = Read(shortcut, identity, target, arguments); FAILED(hr))
        return refuse(PinOutcome::NoShortcut, L"its shortcut could not be read", hr);
    if (_wcsicmp(identity.c_str(), appId.c_str()) != 0)
        return refuse(PinOutcome::OtherIdentity, L"its shortcut has another identity");
    const std::wstring stub = moduleDirectory + L"\\TbfOpen.exe";
    if (!SameFile(target, stub)) {
        Detail(L"pins: the shortcut starts %s, and this is %s", target.c_str(), stub.c_str());
        return refuse(PinOutcome::OtherProgram, L"its shortcut starts another program than this copy's");
    }
    if (arguments != L"--appid " + identity)  // as editor\Pins.cs writes it
        return refuse(PinOutcome::OtherArguments, L"its shortcut asks for something else");
    if (!replaces.empty()) {
        if (const HRESULT hr = Read(replaces, identity, target, arguments); FAILED(hr))
            return refuse(PinOutcome::NotItsPin, L"the pin to replace could not be read", hr);
        if (!IsFolderAppId(identity.c_str()) || config->Find(identity.c_str()) != folder)
            return refuse(PinOutcome::NotItsPin, L"the pin to replace is not this folder's");
    }
    Item from, to;
    pinned::List list;
    if (const HRESULT hr = list.Open(); FAILED(hr)) return refuse(PinOutcome::NoList, L"the list of pins could not be had", hr);
    HRESULT hr = SHParseDisplayName(shortcut.c_str(), nullptr, &to.id, 0, nullptr);
    if (SUCCEEDED(hr) && !replaces.empty()) hr = SHParseDisplayName(replaces.c_str(), nullptr, &from.id, 0, nullptr);
    if (FAILED(hr)) return refuse(PinOutcome::NoItem, L"Windows does not find the shortcut", hr);
    const bool asInMenu = !from.id && !ListMakesNew();
#ifdef TBF_TEST
    if (asInMenu) PinAsInMenu(to.id);
    hr = S_OK;  // a test must not change the taskbar, and would be asked about it
#else
    hr = asInMenu ? PinAsInMenu(to.id) : list.Modify(from.id, to.id);
    if (asInMenu && hr == S_FALSE) return refuse(PinOutcome::Refused, L"Windows does not offer to pin it", E_NOTIMPL);
#endif
    Log(L"pins: %s, 0x%08lX", from.id ? L"replaced a pin" : L"pinned", hr);
    return {hr == S_OK ? PinOutcome::Done : PinOutcome::Refused, hr};
}

}  // namespace tbf::pins
