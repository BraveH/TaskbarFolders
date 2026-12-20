#include "shortcut.h"

#include <windows.h>

#include <msi.h>
#include <propsys.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include <map>

#include "../shell/apps.h"

namespace tbf::shortcut {
namespace {

std::wstring Lower(std::wstring text) {
    if (!text.empty()) CharLowerBuffW(text.data(), static_cast<DWORD>(text.size()));
    return text;
}

// Arguments that do not make it another program: Chromium browsers mark where they were started from.
bool Plain(PCWSTR arguments) {
    return !arguments || !arguments[0] || (_wcsnicmp(arguments, L"--source-shortcut", 17) == 0 && !wcschr(arguments, L' '));
}

// Programs the Start menu lists under an identity of their own: program file (in small letters) to
// identity. Read once; this process is short-lived.
const std::map<std::wstring, std::wstring>& StartMenu() {
    static const std::map<std::wstring, std::wstring> listed = [] {
        constexpr PROPERTYKEY kTarget = {
            {0xB9B4B3FC, 0x2B51, 0x4A42, {0xB5, 0xD8, 0x32, 0x41, 0x46, 0xAF, 0xCF, 0x25}}, 2};
        constexpr PROPERTYKEY kArguments = {
            {0x436F2667, 0x14E2, 0x4FEB, {0xB3, 0x0A, 0x14, 0x6C, 0x53, 0xB5, 0xB6, 0x74}}, 100};
        std::map<std::wstring, std::wstring> found;
        Microsoft::WRL::ComPtr<IShellItem> folder;
        Microsoft::WRL::ComPtr<IEnumShellItems> entries;
        if (FAILED(SHCreateItemFromParsingName(L"shell:AppsFolder", nullptr, IID_PPV_ARGS(&folder))) ||
            FAILED(folder->BindToHandler(nullptr, BHID_EnumItems, IID_PPV_ARGS(&entries))))
            return found;
        for (int i = 0; i < 10000; ++i) {
            Microsoft::WRL::ComPtr<IShellItem> entry;
            Microsoft::WRL::ComPtr<IShellItem2> properties;
            if (entries->Next(1, &entry, nullptr) != S_OK) break;
            PWSTR target = nullptr, arguments = nullptr, id = nullptr;
            if (SUCCEEDED(entry.As(&properties)) && SUCCEEDED(properties->GetString(kTarget, &target))) {
                if (FAILED(properties->GetString(kArguments, &arguments))) arguments = nullptr;
                if (Plain(arguments) &&
                    SUCCEEDED(entry->GetDisplayName(SIGDN_PARENTRELATIVEPARSING, &id)) && !apps::Derived(id))
                    found.emplace(Lower(target), id);
            }
            CoTaskMemFree(target);
            CoTaskMemFree(arguments);
            CoTaskMemFree(id);
        }
        return found;
    }();
    return listed;
}

}  // namespace

std::wstring Preferred(const std::wstring& exe, const std::wstring& said, bool hasArguments) {
    if (hasArguments || exe.empty() || (!said.empty() && !apps::Derived(said))) return said;
    wchar_t windows[MAX_PATH] = {};  // File Explorer is listed by no file name
    GetWindowsDirectoryW(windows, ARRAYSIZE(windows));
    if (Lower(exe) == Lower(std::wstring(windows) + L"\\explorer.exe")) return L"Microsoft.Windows.Explorer";
    const auto listed = StartMenu().find(Lower(exe));
    return listed == StartMenu().end() ? said : listed->second;
}

std::wstring Shortcut::Program() const {
    return target.size() > 4 && _wcsicmp(target.c_str() + target.size() - 4, L".exe") == 0 ? target : std::wstring();
}

Shortcut Read(const std::wstring& path) {
    constexpr PROPERTYKEY kAppIdKey = {{0x9F4C2855, 0x9F79, 0x4B39, {0xA8, 0xD0, 0xE1, 0xD4, 0x2D, 0xE1, 0xD5, 0xF3}},
                                       5};
    Shortcut found;
    Microsoft::WRL::ComPtr<IShellLinkW> link;
    Microsoft::WRL::ComPtr<IPersistFile> file;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))) ||
        FAILED(link.As(&file)) || FAILED(file->Load(path.c_str(), STGM_READ)))
        return found;
    Microsoft::WRL::ComPtr<IPropertyStore> store;
    if (SUCCEEDED(link.As(&store))) {
        PROPVARIANT value;
        PropVariantInit(&value);
        if (SUCCEEDED(store->GetValue(kAppIdKey, &value)) && value.vt == VT_LPWSTR && value.pwszVal)
            found.appId = value.pwszVal;
        PropVariantClear(&value);
    }
    wchar_t arguments[2] = {};  // only whether there are any
    link->GetArguments(arguments, ARRAYSIZE(arguments));
    found.hasArguments = arguments[0] != L'\0';

    // An installer's "advertised" shortcut names a component, not a file.
    wchar_t product[39] = {}, feature[39] = {}, component[39] = {}, target[MAX_PATH] = {};
    if (MsiGetShortcutTargetW(path.c_str(), product, feature, component) == ERROR_SUCCESS) {
        DWORD length = ARRAYSIZE(target);
        const INSTALLSTATE state = MsiGetComponentPathW(product, component, target, &length);
        if (state != INSTALLSTATE_LOCAL && state != INSTALLSTATE_SOURCE) target[0] = L'\0';
    } else if (link->GetPath(target, ARRAYSIZE(target), nullptr, 0) != S_OK || !target[0]) {
        target[0] = L'\0';
        // Not a file: an installed app's shortcut names it by its identity alone.
        PIDLIST_ABSOLUTE item = nullptr;
        PWSTR name = nullptr;
        if (found.appId.empty() && link->GetIDList(&item) == S_OK && item &&
            SUCCEEDED(SHGetNameFromIDList(item, SIGDN_PARENTRELATIVEPARSING, &name)) && wcschr(name, L'!'))
            found.appId = name;
        CoTaskMemFree(name);
        ILFree(item);
    }
    found.target = target;
    return found;
}

}  // namespace tbf::shortcut
