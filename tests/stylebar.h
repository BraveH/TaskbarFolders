#pragma once
#include <windows.h>

// Puts two taskbars' elements into the window `bar`, on its own thread, which has to go on taking messages. `frames` get
// what the taskbar's frame is there.
bool MakeStyledBars(HWND bar, void* (&frames)[2]);

// On that thread too. Names the buttons of one of them after these pins, from the left, and says which have a layer of the
// DLL's on their icon (shell\dots.h): a bit for each, the first one's the lowest, and what the layer says of itself.
struct Buttons {
    int frame = 0;
    const wchar_t* pins[2] = {};
    int marked = 0;
    wchar_t layer[128] = {};
};
void NameButtons(const Buttons& buttons);
void LookAtButtons(Buttons& buttons);
