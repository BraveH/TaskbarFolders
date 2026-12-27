// In which order the places of a panel's grid are filled: along its lines, which are rows or columns, and from each line to
// the next one.
#pragma once
#include <string_view>

namespace tbf {

struct Filling {
    bool columns = false;  // the lines are columns
    bool leftward = false, upward = false;
    bool turning = false;  // every other line runs back
    // The user has said so, and means the screen's left and right. Otherwise it is as one reads.
    bool chosen = false;

    // As the panel has it, which works everything out left to right and turns it round for a language written the other way.
    Filling Within(bool mirrored) const {
        Filling fill = *this;
        if (mirrored && chosen) fill.leftward = !leftward;
        return fill;
    }
    bool operator==(const Filling& other) const {
        return columns == other.columns && leftward == other.leftward && upward == other.upward && turning == other.turning &&
               chosen == other.chosen;
    }
};

// As the configuration has it: which way a line runs, then which way the lines follow each other.
constexpr const wchar_t* kFills[] = {L"right-down", L"left-down", L"right-up", L"left-up", L"down-right", L"down-left", L"up-right", L"up-left"};
constexpr std::wstring_view kTurning = L"-turning";  // after one of those

// False, with nothing changed, for what is none of them.
inline bool ReadFill(std::wstring_view text, Filling& fill) {
    const bool turning = text.size() > kTurning.size() && text.substr(text.size() - kTurning.size()) == kTurning;
    if (turning) text.remove_suffix(kTurning.size());
    for (int i = 0; i < 8; ++i) {
        if (text != kFills[i]) continue;
        fill = {i >= 4, (i & 1) != 0, (i & 2) != 0, turning, true};
        return true;
    }
    return false;
}

}  // namespace tbf
