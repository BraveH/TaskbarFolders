// Where a folder opens from the Dock of RustyFiles, and in what colours: worked out from what its windows and files
// say. No Windows calls, so that the tests can ask.
#pragma once
#include <windows.h>

#include <algorithm>
#include <cwctype>
#include <string>
#include <vector>

#include "../common/product.h"
#include "../shell/json.h"
#include "../shell/layout.h"

namespace tbf::dock {

// The icon under the pointer on one of the Dock's islands. `island` is the part of that window that is there: the glass
// and any icon that stands out of it, one box each in `parts` (its region). An icon that does not stand out is not told
// apart from the glass: then a button's width around the pointer.
inline RECT IconOn(const RECT& island, const std::vector<RECT>& parts, POINT at, Side side, float scale) {
    const bool upright = Upright(side);
    const LONG from = upright ? island.top : island.left, to = upright ? island.bottom : island.right;
    const LONG where = std::clamp(upright ? at.y : at.x, from, to > from ? to - 1 : from);
    LONG low = where - std::lround(metrics::kButtonWidth * scale / 2), high = low + std::lround(metrics::kButtonWidth * scale);
    LONG least = to - from;
    for (const RECT& part : parts) {
        const LONG begin = upright ? part.top : part.left, end = upright ? part.bottom : part.right;
        const LONG wide = end - begin;
        if (where < begin || where >= end || wide >= least || wide < std::lround(20 * scale) || wide > std::lround(140 * scale)) continue;
        // Only what sticks out towards the middle of the screen.
        const bool out = side == Side::Bottom ? part.top == island.top : side == Side::Top ? part.bottom == island.bottom
                         : side == Side::Left ? part.right == island.right : part.left == island.left;
        if (!out) continue;
        least = wide;
        low = begin;
        high = end;
    }
    return upright ? RECT{island.left, low, island.right, high} : RECT{low, island.top, high, island.bottom};
}

// A line `name = value` at the top of a TOML file, without quotes. Empty if it is not there.
inline std::wstring Setting(const std::wstring& toml, const std::wstring& name) {
    for (size_t at = 0; at < toml.size();) {
        const size_t end = (std::min)(toml.find(L'\n', at), toml.size());
        std::wstring line = toml.substr(at, end - at);
        at = end + 1;
        line.erase(std::remove_if(line.begin(), line.end(), [](wchar_t c) { return c == L' ' || c == L'\t' || c == L'\r' || c == L'"' || c == L'\''; }), line.end());
        if (!line.empty() && line[0] == L'[') break;  // a table: what follows is not at the top
        if (line.compare(0, name.size() + 1, name + L"=") != 0) continue;
        const std::wstring value = line.substr(name.size() + 1);
        return value.substr(0, value.find(L'#'));
    }
    return L"";
}

// "#RRGGBB" or "#RRGGBBAA"; one that lets something through is taken over `under`.
inline UINT32 ColourOf(const std::wstring& text, UINT32 under, UINT32 otherwise) {
    if ((text.size() != 7 && text.size() != 9) || text[0] != L'#' ||
        !std::all_of(text.begin() + 1, text.end(), [](wchar_t c) { return c < 128 && std::iswxdigit(c); }))
        return otherwise;
    const UINT32 value = static_cast<UINT32>(std::wcstoul(text.substr(1, 6).c_str(), nullptr, 16));
    const UINT32 strength = text.size() == 9 ? static_cast<UINT32>(std::wcstoul(text.substr(7).c_str(), nullptr, 16)) : 255;
    UINT32 mixed = 0;
    for (int shift = 0; shift <= 16; shift += 8)
        mixed |= ((value >> shift & 0xFF) * strength + (under >> shift & 0xFF) * (255 - strength) + 127) / 255 << shift;
    return mixed;
}

// The Dock's look: Windows' light or dark, in the Dock's own shades; or, with its one bar told to follow the program's
// theme, that theme (look.json, which RustyFiles writes for other programs to read). `theme` may be null.
inline void Dress(DockRequest& request, bool light, const std::wstring& settings, const json::Value* theme) {
    const auto shades = [&request](bool bright) {
        request.light = bright;
        request.body = bright ? 0xF5F5F7 : 0x1C1C1E;
        request.ink = bright ? 0x1A1A1A : 0xFFFFFF;
    };
    shades(light);
    request.accent = kNoColour;
    const std::wstring bar = Setting(settings, L"dock_maximized_backdrop");
    const bool follows = Setting(settings, L"dock_bar_app_theme") == L"true" &&
                         Setting(settings, L"dock_backdrop_always") == L"true" && !bar.empty() && bar != L"off";
    if (!follows || !theme || theme->type != json::Type::Object) return;
    const std::wstring& name = theme->Text(L"theme");
    if (name.empty()) return;
    shades(name == L"light");
    if (name == L"black") request.body = 0;
    request.accent = ColourOf(theme->Text(L"accent"), 0, kNoColour);
    const json::Value* const colours = theme->Get(L"colors");
    if (!colours || colours->type != json::Type::Object) return;
    request.body = ColourOf(colours->Text(L"card"), request.body, request.body);
    request.ink = ColourOf(colours->Text(L"text"), request.body, request.ink);
}

}  // namespace tbf::dock
