#include "theme.h"

#include <cstdlib>

#include "../common/product.h"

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
           a.onAccent == b.onAccent && a.mark == b.mark && a.bar == b.bar && a.rim == b.rim && a.line == b.line &&
           a.text == b.text && a.quiet == b.quiet && a.hover == b.hover && a.press == b.press && a.rule == b.rule;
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

Theme SystemTheme() {
    // From the registry: SystemParametersInfo(SPI_GETHIGHCONTRAST) hands out a string at every call
    // that nothing can give back.
    wchar_t flags[16] = {};
    DWORD bytes = sizeof(flags);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Control Panel\\Accessibility\\HighContrast", L"Flags", RRF_RT_REG_SZ, nullptr,
                     flags, &bytes) == ERROR_SUCCESS &&
        (_wtoi(flags) & HCF_HIGHCONTRASTON))
        return ContrastTheme(GetSysColor(COLOR_WINDOW), GetSysColor(COLOR_WINDOWTEXT), GetSysColor(COLOR_HIGHLIGHT),
                             GetSysColor(COLOR_HIGHLIGHTTEXT));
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
    return MakeTheme(light, Setting(L"ColorPrevalence", 0) != 0, has ? palette : nullptr);
}

const Theme& Colours() {
    return g_colours;
}

void SetColours(const Theme& theme) {
    g_colours = theme;
}

}  // namespace tbf
