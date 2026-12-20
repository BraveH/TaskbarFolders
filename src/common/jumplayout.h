// Where the right-click list's functions are. Windows draws that list with interfaces it does not
// publish. Their IDs say that an object is the interface it was, but the places of its functions
// are looked up by name, in Microsoft's public symbols, for the exact DLL on this computer.
// TbfLoader does that after an update has changed the DLL and leaves jump.txt in the data directory;
// TbfOpen reads it. Without places that fit, none of the functions is called. Nothing here is part
// of what runs in explorer.
#pragma once
#include <windows.h>

#include <unknwn.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "util.h"

namespace tbf::jumplist {

// The two objects: their classes, and the IDs of the interfaces the places are of.
constexpr wchar_t kWrapperClass[] = L"Windows.Internal.Shell.JumpView.JumpViewExperienceWrapper";
constexpr wchar_t kParamsClass[] = L"Windows.Internal.Shell.JumpView.JumpViewParams";
constexpr IID kWrapperId = {0x068594ee, 0xb0e1, 0x4fe0, {0x94, 0xc8, 0xc8, 0x73, 0x58, 0x61, 0x41, 0x11}};
constexpr IID kParamsId = {0x1e7da368, 0x00c5, 0x499d, {0xad, 0x14, 0xf2, 0x05, 0x1c, 0x73, 0xcb, 0x3d}};

// The values of a JumpViewParams that get set, in the order of Layout::params.
enum Param {
    AppId,
    AppIdIsExplicit,
    TargetPath,
    DisplayName,
    Position,
    HorizontalAlign,
    VerticalAlign,
    ShowActivate,
    CloseMode,
    TargetWindow,
    TargetMonitor,
    PinMode,
    Surface,
    Method,
    kParams
};
// What the wrapper does, in the order of Layout::members. Each add_ is followed by its remove_.
enum Member {
    Ensure,
    Show,
    Dismiss,
    AddShown,
    RemoveShown,
    AddDismissed,
    RemoveDismissed,
    AddCancelled,
    RemoveCancelled,
    kMembers
};

struct Layout {
    DWORD timeDateStamp = 0, sizeOfImage = 0;  // of windows.internal.shell.broker.dll
    DWORD paramsTable = 0, wrapperTable = 0;   // where the two objects' function tables are in it
    DWORD params[kParams] = {};                // places in those tables
    DWORD members[kMembers] = {};
};

// The DLL of Windows 11 22H2 and 23H2 as of build 22631.6199, so that nothing is downloaded there.
inline Layout BuiltIn() {
    return {0x2960E402,
            0x103000,
            0xC64D0,
            0xC6770,
            {9, 11, 13, 15, 17, 19, 21, 23, 25, 27, 29, 31, 35, 37},
            {6, 7, 8, 9, 10, 11, 12, 13, 14}};
}

inline std::wstring DllPath() {
    wchar_t directory[MAX_PATH] = {};
    const UINT length = GetSystemDirectoryW(directory, ARRAYSIZE(directory));
    return length && length < ARRAYSIZE(directory) ? std::wstring(directory) + L"\\windows.internal.shell.broker.dll"
                                                   : std::wstring();
}

// No place among the six every such object starts with, and no table outside the DLL.
inline bool Plausible(const Layout& layout) {
    const auto place = [](DWORD slot) { return slot >= 6 && slot < 200; };
    for (const DWORD slot : layout.params)
        if (!place(slot)) return false;
    for (const DWORD slot : layout.members)
        if (!place(slot)) return false;
    return layout.paramsTable && layout.paramsTable < layout.sizeOfImage && layout.wrapperTable &&
           layout.wrapperTable < layout.sizeOfImage;
}

// jump.txt: "TBFJ1", then the numbers above in their order, in hexadecimal.
inline std::string Format(const Layout& layout) {
    std::string text = "TBFJ1";
    const auto add = [&text](DWORD value) {
        char number[16];
        sprintf_s(number, " %lX", value);
        text += number;
    };
    add(layout.timeDateStamp);
    add(layout.sizeOfImage);
    add(layout.paramsTable);
    add(layout.wrapperTable);
    for (const DWORD slot : layout.params) add(slot);
    for (const DWORD slot : layout.members) add(slot);
    return text + "\r\n";
}

inline bool Parse(const char* text, Layout& out) {
    if (strncmp(text, "TBFJ1", 5) != 0) return false;
    const char* at = text + 5;
    Layout layout;
    const auto next = [&at](DWORD& value) {
        if (*at != ' ') return false;
        char* end = nullptr;
        value = strtoul(at + 1, &end, 16);
        if (end == at + 1) return false;
        at = end;
        return true;
    };
    bool whole = next(layout.timeDateStamp) && next(layout.sizeOfImage) && next(layout.paramsTable) &&
                 next(layout.wrapperTable);
    for (DWORD& slot : layout.params) whole = whole && next(slot);
    for (DWORD& slot : layout.members) whole = whole && next(slot);
    if (!whole || (*at != '\r' && *at != '\n') || !Plausible(layout)) return false;
    out = layout;
    return true;
}

// The places for the DLL with these headers: the built-in ones, or those in the data directory.
inline bool For(const std::wstring& dataDirectory, DWORD timeDateStamp, DWORD sizeOfImage, Layout& out) {
    const Layout builtIn = BuiltIn();
    if (builtIn.timeDateStamp == timeDateStamp && builtIn.sizeOfImage == sizeOfImage) return out = builtIn, true;
    const Handle file(CreateFileW((dataDirectory + L"\\jump.txt").c_str(), GENERIC_READ,
                                  FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr));
    char text[512] = {};
    DWORD read = 0;
    Layout layout;
    if (!file || !ReadFile(file.Get(), text, sizeof(text) - 1, &read, nullptr) || !Parse(text, layout) ||
        layout.timeDateStamp != timeDateStamp || layout.sizeOfImage != sizeOfImage)
        return false;
    out = layout;
    return true;
}

// The places for the DLL these two objects come from, and only if they are the very objects the
// places were read for: each must use the table of that name.
inline bool Places(const std::wstring& dataDirectory, IUnknown* wrapper, IUnknown* params, Layout& out) {
    const HMODULE module = GetModuleHandleW(L"windows.internal.shell.broker.dll");
    if (!module) return false;
    const auto base = reinterpret_cast<const BYTE*>(module);
    const auto headers = reinterpret_cast<const IMAGE_NT_HEADERS64*>(
        base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
    const auto table = [](IUnknown* object) { return *reinterpret_cast<const BYTE* const*>(object); };
    return For(dataDirectory, headers->FileHeader.TimeDateStamp, headers->OptionalHeader.SizeOfImage, out) &&
           table(params) == base + out.paramsTable && table(wrapper) == base + out.wrapperTable;
}

}  // namespace tbf::jumplist
