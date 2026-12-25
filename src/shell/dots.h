// The marks of the folders on the taskbar (marks.h), by way of Windows' own elements. Windows' buttons have a property for
// "running", and a folder's button that has it set is drawn by Windows, or by whatever theme it has, exactly as a program's.
//
// Where there is no such property, a mark is put on the icon: a layer on the element Windows draws the button with. It goes
// where the icon goes, by itself, and is gone when the icon is. Windows keeps one place on each element for a layer from
// outside, and only a free one is taken. What is put there is made of Windows' own objects, with none of our code in them,
// and says whose it is. Either way nothing has to be remembered: any later look can change it or take it away.
#pragma once
#include <windows.h>

#include <string>
#include <vector>

#include "look.h"

namespace tbf::dots {

// Whether a pin's identity is one of the folder with that identifier (or, of an old one, that identity).
bool Belongs(const wchar_t* appId, const std::wstring& folder);

constexpr int kNoWay = -1;  // to the icons of that taskbar
constexpr int kBusy = -2;   // its thread did not get to it: nothing is known, and what there was may still be there

// Has every folder of these, and nothing else, marked on that taskbar. How many of them are on it, or one of the above. For
// the panel's thread, which waits for the taskbar's.
int Put(HWND tray, const std::vector<std::wstring>& folders, const Mark& mark);

}  // namespace tbf::dots
