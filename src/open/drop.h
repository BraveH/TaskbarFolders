// Taking what is dragged onto a folder: TbfOpen.exe --drop (common\run.h). It is there from when the pointer of a drag comes
// to the taskbar until it is let go, opens the folder whose pin the pointer rests on, and is what the panel is dropped on.
#pragma once
#include <windows.h>

#include <string>
#include <vector>

struct IDataObject;

namespace tbf::drop {

struct Request {
    std::wstring data;  // the data directory
    HWND panel = nullptr;
    DWORD token = 0;
    HWND dragger = nullptr;  // common\drag.h
};

// OLE must be initialised on this thread. Returns once all is done, a copy of files included.
void Take(const Request& request);

struct Thing {
    std::wstring name, target;
};

// What an item can be made of: files and folders, apps, web addresses. In what the shell offers for them, or a browser.
std::vector<Thing> Read(IDataObject* data);
// Its picture as a new file in icons\, whose name is returned; empty if there is none to be had.
std::wstring Picture(const std::wstring& data, const std::wstring& target);

}  // namespace tbf::drop
