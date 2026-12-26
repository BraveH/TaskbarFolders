#include "theme.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

#include "../common/product.h"
#include "look.h"

#pragma comment(lib, "advapi32.lib")

namespace tbf {
namespace {

Theme g_colours;

// Which of Windows' shades is used where.
constexpr int kLighter = 1, kDarker = 4, kDarkest = 5;

UINT32 Shade(const BYTE* palette, int index) {
    const BYTE* at = palette + 4 * index;
    return static_cast<UINT32>(at[0]) << 16 | static_cast<UINT32>(at[1]) << 8 | at[2];
}

// `over` laid on `under` with this much strength.
UINT32 Mix(UINT32 under, UINT32 over, float strength) {
    UINT32 mixed = 0;
    for (int shift = 0; shift <= 16; shift += 8) {
        const float a = static_cast<float>(under >> shift & 0xFF), b = static_cast<float>(over >> shift & 0xFF);
        mixed |= static_cast<UINT32>(a + (b - a) * strength + 0.5f) << shift;
    }
    return mixed;
}

unsigned Brightness(UINT32 color) {
    return ((color >> 16 & 0xFF) * 299 + (color >> 8 & 0xFF) * 587 + (color & 0xFF) * 114) / 1000;
}

DWORD Setting(const wchar_t* name, DWORD otherwise) {
    DWORD value = 0, size = sizeof(value);
    const LSTATUS read =
        RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", name,
                     RRF_RT_REG_DWORD, nullptr, &value, &size);
    return read == ERROR_SUCCESS ? value : otherwise;
}

}  // namespace

bool operator==(const Theme& a, const Theme& b) {
    return a.light == b.light && a.body == b.body && a.edge == b.edge && a.ink == b.ink && a.accent == b.accent &&
           a.onAccent == b.onAccent && a.mark == b.mark && a.markPlate == b.markPlate && a.markFrame == b.markFrame &&
           a.markCorner == b.markCorner && a.markBar == b.markBar && a.markWide == b.markWide &&
           a.markTall == b.markTall && a.markRound == b.markRound && a.markAbove == b.markAbove && a.bar == b.bar &&
           a.rim == b.rim && a.line == b.line &&
           a.text == b.text && a.quiet == b.quiet && a.hover == b.hover && a.press == b.press && a.rule == b.rule &&
           a.lined == b.lined && a.corner == b.corner && a.wash == b.wash;
}

Theme MakeTheme(bool light, bool accentOnTaskbar, const BYTE* palette) {
    Theme theme;
    theme.light = light;
    if (light) {
        theme.body = 0xF3F3F5;
        theme.ink = 0x121214;
        theme.mark = 0x7A7A82;
        theme.bar = 0x72000000;
        theme.rim = 0xB0B0B8;
        theme.line = 0.10f;
        theme.quiet = 0.62f;
        theme.hover = 0.07f;
        theme.press = 0.05f;
    }
    if (palette) {
        // As Windows does: a lighter shade on dark, a darker one on light.
        theme.accent = Shade(palette, light ? kDarker : kLighter);
        if (accentOnTaskbar && !light) theme.body = Shade(palette, kDarkest);
    }
    // The line around the bubble as it looks: the compositor draws it as a colour of its own, and the
    // tip below is drawn with ink over the fill; they have to match.
    theme.edge = Mix(theme.body, theme.ink, theme.line);
    theme.onAccent = Brightness(theme.accent) > 150 ? 0x000000 : 0xFFFFFF;
    return theme;
}

Theme ContrastTheme(DWORD window, DWORD text, DWORD highlight, DWORD onHighlight) {
    const auto rgb = [](DWORD c) { return (c & 0xFF) << 16 | (c & 0xFF00) | (c >> 16 & 0xFF); };
    Theme theme;
    theme.body = rgb(window);
    theme.ink = theme.edge = theme.rim = theme.mark = rgb(text);
    theme.bar = 0xFF000000 | theme.mark;
    theme.accent = rgb(highlight);
    theme.onAccent = rgb(onHighlight);
    theme.line = 1.0f;
    theme.light = Brightness(theme.body) > 127;
    return theme;
}

Theme DockTheme(const Theme& system, bool light, UINT32 body, UINT32 ink, UINT32 accent) {
    if (system.line >= 1.0f) return system;
    Theme theme = MakeTheme(light, false, nullptr);
    theme.body = body & 0xFFFFFF;
    theme.ink = ink & 0xFFFFFF;
    theme.accent = accent == kNoColour ? system.accent : accent & 0xFFFFFF;
    theme.bar = system.bar;  // Explorer's taskbar is still Windows'
    theme.text = light ? 0.92f : 0.94f;  // the Dock's own strengths, all five
    theme.quiet = light ? 0.62f : 0.70f;
    theme.hover = light ? 0.08f : 0.10f;
    theme.press = light ? 0.13f : 0.16f;
    theme.rule = light ? 0.20f : 0.22f;
    theme.edge = Mix(theme.body, theme.ink, theme.line);
    theme.onAccent = Brightness(theme.accent) > 150 ? 0x000000 : 0xFFFFFF;
    return theme;
}

UINT32 Told(const Look& look, const Theme& system) {
    return look.body ? Mix(system.body, look.body & 0xFFFFFF, (look.body >> 24) / 255.0f) : kNoColour;
}

Theme StyledTheme(const Theme& system, const Look& look, UINT32 body) {
    if (!look.styled || system.line >= 1.0f) return system;
    Theme theme = system;
    if (body != kNoColour) {
        // How bright it is to the eye, for ink that can be read on it.
        const auto part = [body](int shift) { return std::pow((body >> shift & 0xFF) / 255.0f, 2.2f); };
        const float bright = 0.2126f * part(16) + 0.7152f * part(8) + 0.0722f * part(0);
        theme = MakeTheme(bright > 0.22f, false, nullptr);
        theme.body = body & 0xFFFFFF;
        if (bright > 0.05f && bright < 0.5f) theme.quiet = 0.88f;  // on a shade between the two faint text is lost
        theme.accent = system.accent;
        theme.onAccent = system.onAccent;
        const auto apart = [&](int shift) {
            return std::abs(static_cast<int>(theme.accent >> shift & 0xFF) - static_cast<int>(body >> shift & 0xFF));
        };
        if (apart(16) + apart(8) + apart(0) < 90) {  // the accent is lost on it as well
            theme.accent = Mix(theme.body, theme.ink, 0.28f);
            theme.onAccent = theme.ink;
        }
    }
    if (look.line >> 24) {
        theme.lined = look.line & 0xFFFFFF;
        theme.line = (std::min)((look.line >> 24) / 255.0f, 0.9f);
        theme.edge = Mix(theme.body, theme.lined, theme.line);
    } else {
        theme.edge = Mix(theme.body, theme.ink, theme.line);
    }
    if (look.mark.colour && look.mark.colour != system.bar) theme.mark = Mix(theme.body, look.mark.colour, (look.mark.colour >> 24) / 255.0f);
    if (look.mark.colour >> 24 >= 0x10) {
        // The icons here are as big as the taskbar's. A bar of the size Windows has there keeps the one it has here, and any
        // other is as it is there, if it fits between an icon and its name: a dot that is too big for that stays a dot.
        const float most = 5.0f, tall = look.mark.tall, less = tall > most ? most / tall : 1.0f;
        if (look.mark.wide != Mark().wide || tall != Mark().tall) {
            theme.markWide = (std::max)(2.0f, (std::min)(look.mark.wide < 2 * tall ? look.mark.wide * less : look.mark.wide, 44.0f));
            theme.markTall = (std::max)(1.0f, tall * less);
        }
        theme.markRound = (std::max)(0.0f, (std::min)({look.mark.round, theme.markWide / 2, theme.markTall / 2}));
        theme.markAbove = look.mark.down < 0;
    }
    // Only where it is to be seen on this body: a bar there is in any case.
    const auto shown = [&theme](UINT32 colour) {
        if (!(colour >> 24)) return kNoColour;
        const UINT32 over = Mix(theme.body, colour, (colour >> 24) / 255.0f);
        const auto apart = [&](int shift) { return std::abs(static_cast<int>(over >> shift & 0xFF) - static_cast<int>(theme.body >> shift & 0xFF)); };
        return apart(16) + apart(8) + apart(0) < 18 ? kNoColour : over;
    };
    theme.markPlate = shown(look.mark.plate);
    theme.markFrame = shown(look.mark.frame);
    if (theme.markPlate != kNoColour || theme.markFrame != kNoColour) {
        theme.markCorner = (std::max)(0.0f, (std::min)(look.mark.corner, 18.0f));
        theme.markBar = look.mark.bar;
    }
    if (look.corner >= 0) theme.corner = (std::max)(1.0f, (std::min)(look.corner, 20.0f));
    // As a button's plate, on something twice its size: 4 is Windows' own there and 9 here, and a round button's is 20.
    if (look.plate >= 0) theme.wash = (std::min)(look.plate <= 4.0f ? look.plate * 2.25f : 9.0f + (look.plate - 4.0f) * 0.69f, 20.0f);
    return theme;
}

Theme SquareTheme(Theme theme) {
    theme.corner = 1.0f;  // the least a bubble has, as on a styled taskbar
    theme.wash = theme.markCorner = theme.markRound = 0.0f;
    return theme;
}

Theme OlderTheme(bool light, bool accentOnTaskbar, bool clear, const BYTE* palette) {
    Theme theme = MakeTheme(light, accentOnTaskbar, palette);
    if (light) {
        theme.body = 0xE4E4E4;
    } else if (!accentOnTaskbar || !palette) {
        theme.body = clear ? 0x1F1F1F : 0x101010;  // as its volume control, or as its taskbar and lists when those are solid
    }
    theme.edge = Mix(theme.body, theme.ink, theme.line);
    // The line under what runs, on the taskbar and in the panel: the accent itself, or a shade that is seen on dark.
    if (palette) theme.mark = light ? Shade(palette, 3) : accentOnTaskbar ? Mix(0, Shade(palette, 0), 0.93f) : Shade(palette, 1);
    theme.bar = 0xFF000000 | theme.mark;
    return SquareTheme(theme);
}

bool SmallButtons() {
    DWORD little = 0, size = sizeof(little);
    return RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Advanced",
                        L"TaskbarSmallIcons", RRF_RT_REG_DWORD, nullptr, &little, &size) == ERROR_SUCCESS && little;
}

Theme SystemTheme() {
    // From the registry: SystemParametersInfo(SPI_GETHIGHCONTRAST) hands out a string at every call
    // that nothing can give back.
    wchar_t flags[16] = {};
    DWORD bytes = sizeof(flags);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Control Panel\\Accessibility\\HighContrast", L"Flags", RRF_RT_REG_SZ, nullptr,
                     flags, &bytes) == ERROR_SUCCESS &&
        (_wtoi(flags) & HCF_HIGHCONTRASTON))
    {
        const Theme theme = ContrastTheme(GetSysColor(COLOR_WINDOW), GetSysColor(COLOR_WINDOWTEXT), GetSysColor(COLOR_HIGHLIGHT),
                                          GetSysColor(COLOR_HIGHLIGHTTEXT));
        return Windows10() ? SquareTheme(theme) : theme;
    }
    BYTE palette[32] = {};
    DWORD size = sizeof(palette);
    const bool has = RegGetValueW(HKEY_CURRENT_USER,
                                  L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Accent", L"AccentPalette",
                                  RRF_RT_REG_BINARY, nullptr, palette, &size) == ERROR_SUCCESS &&
                     size == sizeof(palette);
    bool light = Setting(L"SystemUsesLightTheme", 0) != 0;
#ifdef TBF_TEST
    // For the leak test: light and dark by turns, so that every opening changes the colours.
    static bool other = false;
    if (GetEnvironmentVariableW(L"TBF_TEST_THEMES", nullptr, 0)) light = other = !other;
#endif
    const bool accent = Setting(L"ColorPrevalence", 0) != 0;
    return Windows10() ? OlderTheme(light, accent, Setting(L"EnableTransparency", 1) != 0, has ? palette : nullptr)
                       : MakeTheme(light, accent, has ? palette : nullptr);
}

const Theme& Colours() {
    return g_colours;
}

void SetColours(const Theme& theme) {
    g_colours = theme;
}

}  // namespace tbf
