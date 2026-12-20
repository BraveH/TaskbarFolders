#include "pins.h"

#include <windows.h>

#include <propsys.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include "../common/pinned.h"
#include "../common/product.h"
#include "config.h"
#include "log.h"

namespace tbf::pins {
namespace {

using Microsoft::WRL::ComPtr;

// What a shortcut says it is, what it starts and with what. False if it cannot be read.
bool Read(const std::wstring& shortcut, std::wstring& appId, std::wstring& target, std::wstring& arguments) {
    constexpr PROPERTYKEY kAppIdKey = {{0x9F4C2855, 0x9F79, 0x4B39, {0xA8, 0xD0, 0xE1, 0xD4, 0x2D, 0xE1, 0xD5, 0xF3}},
                                       5};
    ComPtr<IShellLinkW> link;
    ComPtr<IPersistFile> file;
    ComPtr<IPropertyStore> properties;
    wchar_t path[MAX_PATH] = L"", line[512] = L"";
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))) ||
        FAILED(link.As(&file)) || FAILED(file->Load(shortcut.c_str(), STGM_READ)) || FAILED(link.As(&properties)) ||
        FAILED(link->GetPath(path, ARRAYSIZE(path), nullptr, 0)) || FAILED(link->GetArguments(line, ARRAYSIZE(line))))
        return false;
    PROPVARIANT value;
    PropVariantInit(&value);
    if (FAILED(properties->GetValue(kAppIdKey, &value))) return false;
    appId = value.vt == VT_LPWSTR && value.pwszVal ? value.pwszVal : L"";
    PropVariantClear(&value);
    target = path;
    arguments = line;
    return true;
}

struct Item {
    PIDLIST_ABSOLUTE id = nullptr;
    Item() = default;
    Item(const Item&) = delete;
    Item& operator=(const Item&) = delete;
    ~Item() { ILFree(id); }
};

}  // namespace

Result Put(const std::wstring& appId, const std::wstring& shortcut, const std::wstring& replaces,
           const std::wstring& moduleDirectory, const std::wstring& dataDirectory) {
    ConfigStore store;
    const std::shared_ptr<const Config> config = store.Load(dataDirectory);
    std::wstring identity, target, arguments;
    // Only our own kind of identity: a folder claiming another program's could take that pin's place.
    // What is put there starts our stub and only opens that folder (any program may ask, and the stub
    // does other things too); what it replaces is a pin of the same folder, under the same identity or
    // an earlier one, and may be of an earlier copy, elsewhere.
    const Folder* folder = config && IsFolderAppId(appId.c_str()) ? config->Find(appId.c_str()) : nullptr;
    if (!folder || !Read(shortcut, identity, target, arguments) || _wcsicmp(identity.c_str(), appId.c_str()) != 0 ||
        _wcsicmp(target.c_str(), (moduleDirectory + L"\\TbfOpen.exe").c_str()) != 0 ||
        arguments != L"--appid " + identity ||  // as editor\Pins.cs writes it
        (!replaces.empty() && (!Read(replaces, identity, target, arguments) || !IsFolderAppId(identity.c_str()) ||
                               config->Find(identity.c_str()) != folder))) {
        Log(L"pins: refused, not one of the folders");
        return Result::Refused;
    }
    Item from, to;
    pinned::List list;
    if (!list.Open() || FAILED(SHParseDisplayName(shortcut.c_str(), nullptr, &to.id, 0, nullptr)) ||
        (!replaces.empty() && FAILED(SHParseDisplayName(replaces.c_str(), nullptr, &from.id, 0, nullptr)))) {
        Log(L"pins: the list of pins could not be had");
        return Result::Failed;
    }
#ifdef TBF_TEST
    const HRESULT hr = S_OK;  // a test must not change the taskbar, and would be asked about it
#else
    const HRESULT hr = list.Modify(from.id, to.id);
#endif
    Log(L"pins: %s, 0x%08lX", from.id ? L"replaced a pin" : L"pinned", hr);
    return hr == S_OK ? Result::Done : Result::Failed;
}

}  // namespace tbf::pins
