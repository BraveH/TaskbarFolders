// The panel's colours, as the taskbar's: light or dark with Windows' mode, with Windows' accent.
#pragma once
#include <windows.h>

#include "../common/product.h"
#include "../common/util.h"

namespace tbf {

// Colours are 0xRRGGBB. As it stands, before Windows has been asked: dark.
struct Theme {
    bool light = false;
    UINT32 body = 0x2B2B2F;      // the bubble
    UINT32 edge = 0x4F4F52;      // the line around it, as it looks over the fill
    UINT32 ink = 0xFFFFFF;       // text, and the faint washes over the bubble
    UINT32 accent = 0x0A66DA;    // behind the selected item's name
    UINT32 onAccent = 0xFFFFFF;  // that name
    UINT32 mark = 0xA6A6AE;      // the bar under an open program
    // And what a styled taskbar has behind or around the icon of one, with its corner; and whether it has the bar at all.
    UINT32 markPlate = kNoColour, markFrame = kNoColour;
    float markCorner = 4.0f;
    bool markBar = true;
    float markWide = 7.0f, markTall = 3.0f, markRound = 1.5f;  // that bar, and whether it is over the icon instead
    bool markAbove = false;
    UINT32 bar = 0x8BFFFFFF;     // the same bar on the taskbar itself, as Windows has it: 0xAARRGGBB, over what is there
    UINT32 rim = 0x8C8C96;       // the edge of the disc a folder's page comes out in
    float line = 0.17f;          // how strong the line around the bubble is
    // And the ink: in a menu or a preview's text and in what is said beside it, in the wash under the pointer and under one
    // that is pressed, and in the line between two parts of a menu.
    float text = 0.94f, quiet = 0.70f, hover = 0.09f, press = 0.06f, rule = 0.12f;
    UINT32 lined = kNoColour;    // the line's own colour, if it is not the ink
    float corner = 12.0f;        // how round the bubble is, in units
    float wash = 9.0f;           // and what is under the pointer in it
};

bool operator==(const Theme& a, const Theme& b);

// `light` is the taskbar's mode. `palette` is Windows' eight shades of the accent, four bytes each
// (red, green, blue, unused), or null. The accent is on the taskbar itself only in dark mode.
Theme MakeTheme(bool light, bool accentOnTaskbar, const BYTE* palette);

// One of Windows' contrast themes, whose four colours are the user's own choice (0x00BBGGRR, as
// GetSysColor gives them): a plain fill, a full-strength line round it, and nothing in between.
Theme ContrastTheme(DWORD window, DWORD text, DWORD highlight, DWORD onHighlight);

// Beside a dock with colours of its own: `system` in those, unless it is a contrast theme. `accent` may be kNoColour.
Theme DockTheme(const Theme& system, bool light, UINT32 body, UINT32 ink, UINT32 accent);

// `theme` as Windows 10 draws: nothing is round there.
Theme SquareTheme(Theme theme);

// MakeTheme for Windows 10, in its own colours. `clear`: Windows lets things show through its taskbar and lists.
Theme OlderTheme(bool light, bool accentOnTaskbar, bool clear, const BYTE* palette);

// As Windows is set now.
Theme SystemTheme();

// Whether the user has chosen Windows 10's small taskbar buttons.
bool SmallButtons();

// The font of Windows' own surfaces. (Windows 10 does not have the newer one, and DirectWrite would not say so but take
// another in its place.)
inline const wchar_t* SystemFont() { return Windows10() ? L"Segoe UI" : L"Segoe UI Variable Text"; }

// What is drawn with. The panel's thread does all the drawing, and is the only one to set it.
const Theme& Colours();
void SetColours(const Theme& theme);

// How round something is that is `usual` in the panel's own style: a bubble beside it, and a row in that.
inline float Rounded(float usual) { return usual * Colours().corner / Theme().corner; }
inline float RoundedRow(float usual) { return usual * Colours().wash / Theme().wash; }

}  // namespace tbf
