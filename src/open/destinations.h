// Windows' two files with what a program's list on the taskbar holds, as far as they are read here. Nothing in them is
// published; the layouts are those that libyal and RustyFiles (rf-win/src/jumplists there) have written down. What cannot be
// made sense of is left out.
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <cwctype>
#include <string>
#include <utility>
#include <vector>

namespace tbf::destinations {

using Bytes = std::vector<unsigned char>;

// The name of both, for the identity the taskbar files the program under: a CRC-64 of it in capitals.
inline std::wstring FileName(const std::wstring& appId) {
    uint64_t code = ~0ull;
    for (const wchar_t c : appId) {
        const uint16_t capital = static_cast<uint16_t>(std::towupper(c));
        for (const unsigned char byte : {static_cast<unsigned char>(capital), static_cast<unsigned char>(capital >> 8)}) {
            code ^= byte;
            for (int i = 0; i < 8; ++i) code = code & 1 ? code >> 1 ^ 0x92C64265D32139A4ull : code >> 1;
        }
    }
    wchar_t name[20] = {};
    swprintf_s(name, L"%llx", static_cast<unsigned long long>(code));
    return name;
}

template <typename Number>
bool Read(const Bytes& bytes, size_t at, Number& value) {
    if (at > bytes.size() || bytes.size() - at < sizeof(value)) return false;
    std::memcpy(&value, bytes.data() + at, sizeof(value));
    return true;
}

inline std::wstring Text(const Bytes& bytes, size_t at, size_t letters) {
    std::wstring text;
    if (at > bytes.size() || (bytes.size() - at) / 2 < letters) return text;
    text.resize(letters);
    std::memcpy(text.data(), bytes.data() + at, letters * 2);
    return text.substr(0, text.find(L'\0'));
}

// The files that are pinned to the list, in their order: from the stream "DestList" of <name>.automaticDestinations-ms.
inline std::vector<std::wstring> Pinned(const Bytes& list) {
    uint32_t version = 0, count = 0;
    std::vector<std::pair<int32_t, std::wstring>> pins;
    if (!Read(list, 0, version) || !Read(list, 4, count) || version < 1 || version > 16) return {};
    const size_t fixed = version == 1 ? 114 : 130;
    for (size_t at = 32, i = 0; i < count; ++i) {
        int32_t pin = -1;
        uint16_t letters = 0;
        if (!Read(list, at + 108, pin) || !Read(list, at + fixed - 2, letters) || list.size() - at < fixed + letters * size_t{2}) break;
        if (pin >= 0) pins.push_back({pin, Text(list, at + fixed, letters)});
        at += fixed + letters * size_t{2};
        uint32_t extra = 0;
        if (version > 1 && Read(list, at, extra)) at += 4 + size_t{extra};
    }
    std::stable_sort(pins.begin(), pins.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::vector<std::wstring> paths;
    for (auto& pin : pins)
        if (!pin.second.empty()) paths.push_back(std::move(pin.second));
    return paths;
}

// What the program has put there itself: <name>.customDestinations-ms.
struct Part {
    enum class Kind { Own, Frequent, Recent, Tasks } kind = Kind::Own;
    std::wstring name;
    std::vector<std::pair<size_t, size_t>> links;  // where each shortcut is, from its first byte to the one after its last
};
inline std::vector<Part> Parts(const Bytes& file) {
    static constexpr unsigned char kLink[] = {1, 0x14, 2, 0, 0, 0, 0, 0, 0xC0, 0, 0, 0, 0, 0, 0, 0x46};
    constexpr uint32_t kEnd = 0xBABFFBAB;
    // Its class, then the shortcut, which begins with its size of 0x4C and that class again.
    const auto begins = [&file](size_t at) {
        uint32_t size = 0;
        return Read(file, at + 16, size) && size == 0x4C && file.size() - at >= 36 && !std::memcmp(file.data() + at, kLink, 16) &&
               !std::memcmp(file.data() + at + 20, kLink, 16);
    };
    uint32_t version = 0, count = 0;
    std::vector<Part> parts;
    if (!Read(file, 0, version) || !Read(file, 4, count) || version != 2) return parts;
    size_t at = 12;
    for (uint32_t i = 0; i < count && i < 64; ++i) {
        uint32_t kind = 0, links = 0, known = 0;
        if (!Read(file, at, kind)) break;
        at += 4;
        Part part;
        if (kind == 1) {
            if (!Read(file, at, known)) break;
            at += 4;
            part.kind = known == 1 ? Part::Kind::Frequent : Part::Kind::Recent;
        } else if (kind == 0 || kind == 2) {
            part.kind = kind ? Part::Kind::Tasks : Part::Kind::Own;
            if (!kind) {
                uint16_t letters = 0;
                if (!Read(file, at, letters)) break;
                part.name = Text(file, at + 2, letters);
                at += 2 + letters * size_t{2};
            }
            if (!Read(file, at, links)) break;
            at += 4;
        } else {
            break;
        }
        bool whole = true;
        for (uint32_t link = 0; whole && link < links; ++link) {
            if (!begins(at)) {
                whole = false;
                break;
            }
            // Its own sizes do not say where it ends: the next one begins there, or after the last the part does.
            size_t end = at + 36;
            for (uint32_t mark = 0, next = 0;; ++end) {
                if (!Read(file, end, mark)) {
                    whole = false;
                    break;
                }
                if (link + 1 < links ? begins(end) : mark == kEnd && (end + 4 == file.size() || (Read(file, end + 4, next) && next <= 2))) break;
            }
            if (whole) part.links.push_back({at, end});
            at = end;
        }
        uint32_t mark = 0;
        whole = whole && Read(file, at, mark) && mark == kEnd;
        at += 4;
        parts.push_back(std::move(part));
        if (!whole) break;
    }
    return parts;
}

}  // namespace tbf::destinations
