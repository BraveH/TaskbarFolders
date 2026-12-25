// What the taskbar looks like once another program has styled it. The Windhawk mod "Windows 11 Taskbar Styler" gives the
// taskbar's elements other colours and shapes, by one of its themes or by rules of its user's own. The result is read off
// the elements themselves, so there is nothing here about any one theme. Unless that mod is in explorer none of this runs.
#pragma once
#include <windows.h>

#include <string>
#include <vector>

#include "theme.h"

namespace tbf {

// Colours here are 0xAARRGGBB, and sizes are in units: pixels at 100 %.
struct Paint {
    enum Kind : BYTE {
        None,   // nothing to be seen
        Plain,  // one colour, or a run of them with nothing behind it to be seen: what that comes to
        Mixed,  // a blur, a picture, a see-through run of colours: `colour` is as near as can be told, or 0
    };
    Kind kind = None;
    UINT32 colour = 0;
    bool own = false;  // Windows' own blur, which nobody has changed
    UINT32 tint = 0;   // of a blur, with how strong it is
};

// Something with a background: the bar, the part with the clock, the plate behind a button.
struct Surface {
    Paint fill, line;
    float corner = 0;
    RECT at = {};  // on the screen, in pixels
};

// How the button of a running program is told from others: by a bar under it, and by a plate behind its icon or a frame
// around that, where a theme has those besides the bar or in its place.
struct Mark {
    UINT32 colour = 0;  // none: Windows' own
    float wide = 6.0f, tall = 3.0f, round = 1.5f;
    float down = 16.0f + 1.5f;  // of its middle, from the button's middle
    UINT32 plate = 0, frame = 0;  // 0: there is none
    float corner = 0;             // of both
    bool bar = true;
};
bool operator==(const Mark& a, const Mark& b);

struct Button {
    Surface plate;
    bool runs = false;  // it has a mark that is to be seen
    Mark mark;
    Paint frame;        // the mark's outline
    bool folder = false;   // of ours: it is never in front, so it looks as any program does that runs and is not
    bool touched = false;  // the pointer is on it, which has a look of its own
};

// What was read off the elements.
struct Reading {
    std::vector<Surface> bar;  // what the bar is made of, the uppermost first
    Paint edge;                // the thin line along its edge
    Surface tray;              // the part with the clock
    std::vector<Button> buttons;
};

struct Look {
    bool styled = false;
    UINT32 body = 0;           // what the icons are on, 0xAARRGGBB; 0: that cannot be told, or is as Windows has it
    RECT bare = {};            // a part of the screen that shows it, where the colour alone does not say
    RECT bar = {};             // the bar as it is seen, if it is
    RECT tray = {};            // the taskbar's window all this is about
    UINT32 line = 0;           // around it, 0xAARRGGBB; 0: none
    float corner = -1.0f, plate = -1.0f;  // how round it and a button's plate are; negative: as Windows has them
    Mark mark;
    bool sure = false;     // of the mark's plate, or that it has none
    bool touched = false;  // the mark is of a button with the pointer on it, for want of another
    float took = 0;  // milliseconds of the taskbar's own thread
};

// What to make of a reading.
Look LookOf(const Reading& reading);

// `now`, read after `before`. Some themes mark only the program in front, so there may be no mark to be seen this time:
// while the taskbar is the same otherwise, it is the one that was.
Look LookAfter(const Look& before, Look now);

// A look for a taskbar on another screen, which is styled alike: its window is at `tray`.
Look LookOn(const Look& look, const RECT& tray);

// The bar's colour as told, 0xRRGGBB, or kNoColour: what is see-through is over Windows' own.
UINT32 Told(const Look& look, const Theme& system);

// The panel beside such a taskbar, which looks like `body` (0xRRGGBB, or kNoColour if that is not known): `system` in
// those colours and shapes, unless it is a contrast theme.
Theme StyledTheme(const Theme& system, const Look& look, UINT32 body);

namespace look {

// Where the DLL finds what it needs. Before anything else here.
void Start(const std::wstring& dataDirectory);

// Whether a program that styles the taskbar is in this explorer.
bool Styled();

// Reads what the taskbar looks like, on its own thread. Nothing is kept of its elements.
void Read();

// `at`, where Windows says that the clicked button of that identity begins, put right: from left to right the elements
// themselves say where it is. In themes with a taskbar in the middle of the screen Windows can leave that out and be half a
// screen off, and it takes every button to be as wide as its own are. On the taskbar's own thread.
POINT Corner(const wchar_t* appId, POINT at);

// The same as Read from the panel's thread, which waits for it, unless it was read this very moment.
void Ask();

// What was read last; not styled if that mod is gone.
Look Latest();

// What that part of the screen looks like, 0xRRGGBB: of its uppermost and lowermost rows, where no icons are. kNoColour if
// it is not on a screen.
UINT32 Seen(const RECT& bare);
#ifdef TBF_TEST
long Looked();  // how often its picture was taken
RECT Found();   // where the button of the test's folder was, at the last reading
#endif

}  // namespace look
}  // namespace tbf
