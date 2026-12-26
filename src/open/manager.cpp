#include "manager.h"

#include <windows.h>

#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include "../shell/log.h"

using Microsoft::WRL::ComPtr;

namespace tbf::manager {
namespace {

bool Start(const FileManager& chosen, const std::wstring& arguments) {
    wchar_t program[1024] = {};
    const DWORD length = ExpandEnvironmentStringsW(chosen.program.c_str(), program, ARRAYSIZE(program));
    // A path only: a bare name would be looked for in the current directory first.
    if (!length || length > ARRAYSIZE(program) || PathIsRelativeW(program)) return false;
    std::wstring directory = program;
    directory.resize(directory.find_last_of(L'\\') + 1);
    SHELLEXECUTEINFOW info = {sizeof(info)};
    info.fMask = SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
    info.lpFile = program;
    info.lpParameters = arguments.c_str();
    info.lpDirectory = directory.c_str();
    info.nShow = SW_SHOWNORMAL;
    if (ShellExecuteExW(&info)) return true;
    Log(L"launch: the file manager %s did not start (%lu), so it is left to Windows", program, GetLastError());
    return false;
}

}  // namespace

bool Open(const FileManager& chosen, const std::wstring& directory) {
    return !chosen.program.empty() && Start(chosen, Arguments(chosen.open, directory));
}

bool Show(const FileManager& chosen, const std::wstring& file) {
    if (chosen.program.empty() || PathIsRelativeW(file.c_str()) || GetFileAttributesW(file.c_str()) == INVALID_FILE_ATTRIBUTES) return false;
    if (!chosen.show.empty()) return Start(chosen, Arguments(chosen.show, file));
    const size_t slash = file.find_last_of(L'\\');
    if (slash == std::wstring::npos || slash + 1 == file.size()) return Open(chosen, file);  // a root is in nothing
    return Open(chosen, file.substr(0, file[slash - 1] == L':' ? slash + 1 : slash));
}

std::wstring OfWindows(const std::wstring& directory) {
    ComPtr<IShellItem> item;
    ComPtr<IQueryAssociations> kinds;
    wchar_t program[MAX_PATH] = {}, name[128] = {};
    DWORD length = ARRAYSIZE(program);
    if (FAILED(SHCreateItemFromParsingName(directory.c_str(), nullptr, IID_PPV_ARGS(&item))) ||
        FAILED(item->BindToHandler(nullptr, BHID_AssociationArray, IID_PPV_ARGS(&kinds))) ||
        kinds->GetString(ASSOCF_NONE, ASSOCSTR_EXECUTABLE, nullptr, program, &length) != S_OK ||
        _wcsicmp(PathFindFileNameW(program), L"explorer.exe") == 0)
        return std::wstring();
    length = ARRAYSIZE(name);
    if (kinds->GetString(ASSOCF_NONE, ASSOCSTR_FRIENDLYAPPNAME, nullptr, name, &length) == S_OK && name[0]) return name;
    PathRemoveExtensionW(program);
    return PathFindFileNameW(program);
}

}  // namespace tbf::manager
