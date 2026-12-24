// The way to the elements Windows draws the taskbar with, for reading what another program has made of them
// (shell\look.h): a function table of the taskbar's band and the function in it that gives the taskbar's host, both in
// Taskbar.dll, and where in that host its element is. Built in for one Taskbar.dll. For others TbfLoader works it out
// with the offsets and leaves it in look.txt; without it the taskbar's look is not read, and nothing else is missing.
#pragma once
#include <windows.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "util.h"

namespace tbf {

struct Route {
    DWORD timeDateStamp = 0, sizeOfImage = 0;  // which Taskbar.dll it is for
    DWORD table = 0, slot = 0, host = 0;       // CTaskBand's as an ITaskListWndSite, and GetTaskbarHost in it
    DWORD element = 0;                         // in the host, in bytes
};

inline Route BuiltInRoute() {
    return {0xCB8CDBEF, 0x3B5000, 0x235280, 29, 0x12AC50, 0x40};  // Windows 11 22H2 and 23H2, build 22631.6199
}

inline bool Plausible(const Route& route) {
    return route.slot < 512 && route.table < route.sizeOfImage && route.sizeOfImage - route.table >= 8 * (route.slot + 1) &&
           route.host && route.host < route.sizeOfImage && route.element && route.element <= 0x200 && route.element % 8 == 0;
}

// look.txt: "TBFL1", then the six numbers above in hexadecimal.
inline std::string Format(const Route& route) {
    char text[96];
    sprintf_s(text, "TBFL1 %lX %lX %lX %lX %lX %lX\r\n", route.timeDateStamp, route.sizeOfImage, route.table, route.slot,
              route.host, route.element);
    return text;
}

inline bool Parse(const char* text, Route& out) {
    if (strncmp(text, "TBFL1", 5) != 0) return false;
    const char* at = text + 5;
    Route route;
    for (DWORD* const value : {&route.timeDateStamp, &route.sizeOfImage, &route.table, &route.slot, &route.host, &route.element}) {
        if (*at != ' ') return false;
        char* end = nullptr;
        *value = strtoul(at + 1, &end, 16);
        if (end == at + 1) return false;
        at = end;
    }
    if ((*at != '\r' && *at != '\n') || !Plausible(route)) return false;
    out = route;
    return true;
}

// For the Taskbar.dll with these headers: the built-in one, or that in the data directory. False if neither is.
inline bool RouteFor(const std::wstring& dataDirectory, const IMAGE_NT_HEADERS64& headers, Route& out) {
    const auto fits = [&headers](const Route& route) {
        return route.timeDateStamp == headers.FileHeader.TimeDateStamp && route.sizeOfImage == headers.OptionalHeader.SizeOfImage;
    };
    Route route = BuiltInRoute();
    if (!fits(route)) {
        const Handle file(CreateFileW((dataDirectory + L"\\look.txt").c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE,
                                      nullptr, OPEN_EXISTING, 0, nullptr));
        char text[128] = {};
        DWORD read = 0;
        if (!file || !ReadFile(file.Get(), text, sizeof(text) - 1, &read, nullptr) || !Parse(text, route) || !fits(route))
            return false;
    }
    out = route;
    return true;
}

}  // namespace tbf
