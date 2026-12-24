// Where a folder opens from the Dock of RustyFiles, and in what colours: worked out from what its windows and files
// say. No Windows calls, so that the tests can ask.
#pragma once
#include <windows.h>

#include <algorithm>
#include <cmath>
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

// The Dock's own measures, in its units: at 100 % and its full size a unit is a pixel (rf-win, dock\layout.rs).
constexpr float kIcon = 44, kGap = 10, kPadding = 12, kGrowth = 40, kApart = 8;
constexpr float kWidens = 31;  // at most, at each end, as its icons grow

// Where the folder's icon stands when nothing on the Dock is magnified, worked out as the Dock does it: pins come first
// on the middle island, each as wide as the next. `window` is the island's whole window, which stays the same while the
// glass in it grows: as much wider at each end as the glass may grow, and `beside`, what a side island's window has
// around its glass. False if that cannot be so.
inline bool PinOn(const RECT& window, const RECT& island, LONG beside, int index, float unit, Side side, RECT& icon) {
    const bool upright = Upright(side);
    const LONG margin = beside + std::lround(kGrowth * unit);
    const LONG from = (upright ? window.top : window.left) + margin, to = (upright ? window.bottom : window.right) - margin;
    const LONG begin = from + std::lround((kPadding + index * (kIcon + kGap)) * unit), end = begin + std::lround(kIcon * unit);
    if (index < 0 || end > to) return false;
    icon = upright ? RECT{island.left, begin, island.right, end} : RECT{begin, island.top, end, island.bottom};
    return true;
}

// Whether a row of icons, each as wide as the next, and perhaps up to three lines between them makes glass this long. One
// that has been squeezed onto a small screen does not, and then PinOn is not to be gone by. `icons` is how many there are,
// and `lines` how many of those.
inline bool Adds(LONG length, float unit, int& icons, int& lines) {
    constexpr float kLine = 11, kEnds = 2 * kPadding - kGap;
    const float along = (length - 2) / unit - kEnds, slack = 1.5f / unit;  // the glass is cut a pixel wider at each end
    icons = static_cast<int>((along + slack) / (kIcon + kGap));
    const float rest = along - icons * (kIcon + kGap);
    lines = static_cast<int>(std::lround(rest / kLine));
    return icons > 0 && lines <= 3 && std::fabs(rest - lines * kLine) <= slack;
}

// Whether a click there is on the icon of that place, and would be however far the icons have grown under the pointer
// (rf-win, dock\magnify.rs): each by the distance of its middle from the pointer, `peak` times at most. The glass widens by as
// much, the same at both ends, but by no more than `room` at each: past that the gaps between the icons give way, and all of
// them move along. `pointer` and `room` are in units, from the row's end at rest. Near an icon's edge it is not sure.
inline bool Surely(int index, int icons, int lines, float pointer, float peak, float room) {
    constexpr float kReach = 2.5f * (kIcon + kGap), kPi = 3.14159265f, kEdge = 3, kLeastGap = 2;
    for (const float most : {1.0f, (1 + peak) / 2, peak}) {
        const auto wide = [&](int i) {
            const float away = std::fabs(pointer - (kPadding + i * (kIcon + kGap) + kIcon / 2));
            return kIcon * (1 + (most - 1) * 0.5f * (1 + std::cos(kPi * (std::min)(away / kReach, 1.0f))));
        };
        float before = 0, grown = 0;
        for (int i = 0; i < icons; ++i) {
            grown += wide(i) - kIcon;
            if (i < index) before += wide(i);
        }
        const float wider = (std::min)(grown, 2 * room), gap = kGap - (grown - wider) / (std::max)(icons + lines - 1, 1);
        if (gap < kLeastGap) return false;  // the icons give way too
        const float begin = kPadding + before + index * gap - wider / 2;
        if (pointer < begin + kEdge || pointer > begin + wide(index) - kEdge) return false;
    }
    return index >= 0 && index < icons;
}

struct Moment {
    POINT at;
    LONG when;  // in milliseconds from when this program was started; before that, less than nothing
};

// Whether the pointer could have been on that icon there: the icons beside the one under it make way, by up to half of
// one, and it grows itself. In a row without `room` they move by up to a whole one.
inline bool Near(const RECT& icon, const RECT& window, POINT at, Side side, bool room = true) {
    if (!PtInRect(&window, at)) return false;
    const LONG where = Upright(side) ? at.y : at.x;
    const LONG begin = Upright(side) ? icon.top : icon.left, end = Upright(side) ? icon.bottom : icon.right;
    const LONG aside = room ? (end - begin) / 2 : end - begin;
    return where >= begin - aside && where < end + aside;
}

// Where the pointer was as the icon was clicked: this program runs only a moment later, half a second the first time,
// and by then the pointer may be anywhere. `trail` is where it has been, the latest first. False if it has moved so much
// since that the click is forgotten: then `at` is the furthest back that is known.
inline bool Clicked(const std::vector<Moment>& trail, POINT& at) {
    for (const Moment& moment : trail) {
        at = moment.at;
        if (moment.when <= 0) return true;
    }
    return false;
}

// How big the Dock is made, as a share of its full size: a number or one of the names it had before.
inline float SizeOf(const std::wstring& setting) {
    if (setting == L"medium") return 1.0f;
    if (setting == L"large") return 1.2f;
    if (setting == L"xlarge") return 1.4f;
    wchar_t* rest = nullptr;
    const float size = std::wcstof(setting.c_str(), &rest);
    return setting.empty() || rest == setting.c_str() || !(size == size) ? 0.85f : std::clamp(size, 0.5f, 1.5f);
}

// A line `name = value` at the top of a TOML file, without quotes. Empty if it is not there.
inline std::wstring Setting(const std::wstring& toml, const std::wstring& name) {
    for (size_t at = 0; at < toml.size();) {
        const size_t end = (std::min)(toml.find(L'\n', at), toml.size());
        std::wstring line = toml.substr(at, end - at);
        at = end + 1;
        if (!line.empty() && line[0] == L'[') break;  // a table: what follows is not at the top (a list's parts are indented)
        line.erase(std::remove_if(line.begin(), line.end(), [](wchar_t c) { return c == L' ' || c == L'\t' || c == L'\r' || c == L'"' || c == L'\''; }), line.end());
        if (line.compare(0, name.size() + 1, name + L"=") != 0) continue;
        const std::wstring value = line.substr(name.size() + 1);
        return value.substr(0, value.find(L'#'));
    }
    return L"";
}

// Whether the Dock is set to stand its icons in the plain row that PinOn knows.
inline bool PlainRow(const std::wstring& settings) {
    for (const wchar_t* name : {L"dock_window_titles", L"dock_pins_left", L"dock_apps_left", L"dock_compact_when_thin", L"dock_middle_low"})
        if (Setting(settings, name) == L"true") return false;
    return Setting(settings, L"dock_ignored_apps").empty();
}

// How much the icon under the pointer grows.
inline float PeakOf(const std::wstring& setting) {
    return setting == L"off" || setting == L"highlight" ? 1.0f : setting == L"subtle" ? 1.25f : 1.55f;
}

// Whether a pin's identity is that of this folder: its own, and whatever stands for its name and picture after that.
inline bool IsFolders(const std::wstring& identity, const std::wstring& appId) {
    const size_t prefix = std::size(kAppIdPrefix) - 1, dot = appId.find(L'.', prefix);
    const std::wstring own = appId.substr(0, dot);
    return own.size() > prefix && identity.size() >= own.size() && _wcsnicmp(identity.c_str(), own.c_str(), own.size()) == 0 &&
           (identity.size() == own.size() || identity[own.size()] == L'.');
}

// The identities of the pins the Dock shows by its own list (dock-pins.json), in their order; empty for one without. It
// leaves out those whose file is gone, which `there` tells. False if it has no list of its own yet.
template <typename There>
bool ListedIn(const json::Value& list, There there, std::vector<std::wstring>& identities) {
    const json::Value* const seeded = list.type == json::Type::Object ? list.Get(L"seeded") : nullptr;
    const json::Value* const pins = list.type == json::Type::Object ? list.Get(L"pins") : nullptr;
    if (!seeded || seeded->type != json::Type::Bool || !seeded->boolean || !pins || pins->type != json::Type::Array) return false;
    for (const json::Value& pin : pins->items) {
        if (pin.type != json::Type::Object || pin.Text(L"name").empty()) continue;
        const json::Value* const launch = pin.Get(L"launch");
        const std::wstring file = launch && launch->type == json::Type::Object ? launch->Text(L"path") : L"";
        if (file.empty() || there(file)) identities.push_back(pin.Text(L"aumid"));
    }
    return true;
}

// The folder's place among them, or -1.
inline int PlaceIn(const std::vector<std::wstring>& identities, const std::wstring& appId) {
    for (size_t i = 0; i < identities.size(); ++i)
        if (IsFolders(identities[i], appId)) return static_cast<int>(i);
    return -1;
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
    const std::wstring size = Setting(settings, L"dock_preview_size");
    request.cards = Setting(settings, L"dock_hover_previews") == L"false" ? 0 : (std::clamp)(size.empty() ? 100 : _wtoi(size.c_str()), 60, 200);
    request.middleCloses = Setting(settings, L"dock_preview_middle_close") == L"true";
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
