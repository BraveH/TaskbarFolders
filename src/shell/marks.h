// The bars under the folders' own buttons on the taskbar, for those with an open program somewhere inside.
// Windows puts such a bar under a button that has windows; a folder's has none, so this one is ours. It is on the
// button's icon itself, and goes where that goes (dots.h). While there are some, the buttons are looked through every few
// seconds, and when something has happened that can change them: a pin made anew needs a new one. On a taskbar that
// another program has styled its look is read as often (look.h), for these to be as its own are.
//
// For a taskbar whose icons there is no known way to, a bar is a small window inside the taskbar's, over the button. Then
// TbfOpen.exe asks where the buttons are (open\spots.h), when they may have moved: a window came or went, the bar came up,
// the pointer has been on it, or the display changed. Nothing of ours runs on the taskbar's thread but all this.
#pragma once
#include <windows.h>

#include <string>
#include <vector>

#include "../common/product.h"
#include "look.h"

namespace tbf {

class Marks {
public:
    static constexpr UINT_PTR kTimer = 14;  // the panel hands its ticks to Tick

    void Start(HINSTANCE instance, HWND panel, const std::wstring& dataDirectory);
    void Stop();  // returns once the taskbar has none of the windows left

    // The folders, by identifier, that have something open.
    void Set(std::vector<std::wstring> folders, const Mark& mark);
    void Clear() { Set({}, mark_); }
    Mark Now() const;  // what they are to look like
    LRESULT Take(const COPYDATASTRUCT& data);  // where the buttons are

    bool Heard(UINT message, WPARAM wParam);  // the shell's notices of windows; true if it was one
    void Moved() { ask_ = true; }             // the buttons may be elsewhere
    void Told(WPARAM what, const wchar_t* area);  // of a changed setting of Windows (WM_SETTINGCHANGE)
    bool Tick(bool open);                     // true when it is time to look at the open windows again

    const std::vector<std::wstring>& Folders() const { return folders_; }  // those with something open
    int Shown() const { return static_cast<int>(bars_.size()) + dots_; }
    DWORD Token() const { return token_; }

private:
    struct Bar {
        HWND window = nullptr, tray = nullptr;
        std::wstring folder;
        POINT from = {}, to = {}, at = {};  // in the taskbar's window
        int frame = 0;                      // of its way there; 0: it is there
        SIZE size = {};
        Mark mark;
    };
    void Dots();
    bool OnIcons(HWND bar) const;
    void Arrange();
    void Move();
    bool Paint(Bar& bar, float scale);
    static void Drop(Bar& bar);

    HINSTANCE instance_ = nullptr;
    HWND panel_ = nullptr;
    std::wstring config_, targets_;  // the folders, and what is in them stands for
    UINT heard_ = 0;  // the shell's message
    std::vector<std::wstring> folders_;
    std::vector<Spot> spots_;
    std::vector<Bar> bars_;
    std::vector<HWND> onIcons_;  // the taskbars where they are on the icons themselves
    int dots_ = 0;               // and how many there are
    Mark mark_;
    DWORD token_ = 0;
    bool look_ = true, ask_ = true;
    ULONGLONG lookAt_ = 0, askAgain_ = 0, dotsAt_ = 0;
    size_t windows_ = 0;            // what the taskbar has buttons for, as a number that changes with it
    bool compare_ = false;          // that may have changed without a notice
    bool onBar_ = false;
    std::vector<HWND> up_;            // the taskbars that are not tucked away
    unsigned long long written_ = 0;  // the times of those two files
    bool changed_ = true;             // they are others than when the windows were last looked at
    int ticks_ = 0;
};

}  // namespace tbf
