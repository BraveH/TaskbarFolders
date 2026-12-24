#include "live.h"

#include <windows.h>

#include <cwctype>
#include <string_view>

#include "../common/util.h"
#include "../common/words.h"

namespace tbf::live {
namespace {

constexpr LONGLONG kLargest = 1 << 20;

// The parts of a line, apart by tabs; true if there are as many as asked for.
bool Split(std::wstring_view line, std::wstring_view* parts, int count) {
    for (int i = 0; i < count; ++i) {
        const size_t tab = line.find(L'\t');
        parts[i] = line.substr(0, tab);
        if (tab == std::wstring_view::npos) return i == count - 1;
        line.remove_prefix(tab + 1);
    }
    return false;
}

}  // namespace

std::wstring DirectoryFor(const std::wstring& dataDirectory, const std::wstring& live) {
    unsigned long long hash = 1469598103934665603ull;  // FNV-1a
    for (const wchar_t c : live) hash = (hash ^ static_cast<unsigned long long>(towlower(c))) * 1099511628211ull;
    wchar_t key[17] = {};
    swprintf_s(key, L"%016llx", hash);
    return dataDirectory + L"\\live\\" + key;
}

Known Read(const std::wstring& dataDirectory, Item& folder) {
    folder.items.clear();
    const std::wstring directory = DirectoryFor(dataDirectory, folder.live);
    const std::wstring path = directory + L"\\" + kListFile;
    const auto open = [&path] {
        return CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, 0, nullptr);
    };
    HANDLE opened = open();
    // It has only just been written, and a virus scanner can still have it to itself for a moment.
    for (int i = 0; i < 5 && opened == INVALID_HANDLE_VALUE && GetLastError() == ERROR_SHARING_VIOLATION; ++i) {
        Sleep(10);
        opened = open();
    }
    const Handle file(opened);
    LARGE_INTEGER size = {};
    if (!file || !GetFileSizeEx(file.Get(), &size) || size.QuadPart > kLargest) return Known::Nothing;
    std::wstring text(static_cast<size_t>(size.QuadPart) / sizeof(wchar_t), L'\0');
    DWORD read = 0;
    if (!ReadFile(file.Get(), text.data(), static_cast<DWORD>(text.size() * sizeof(wchar_t)), &read, nullptr))
        return Known::Nothing;
    text.resize(read / sizeof(wchar_t));

    bool first = true, readable = false;
    int total = 0;
    std::wstring self;
    for (size_t start = 0; start < text.size();) {
        size_t end = text.find(L'\n', start);
        if (end == std::wstring::npos) end = text.size();
        const std::wstring_view line(text.data() + start, end - start);
        start = end + 1;
        std::wstring_view parts[5];
        if (first) {
            first = false;
            if (!Split(line, parts, 3)) return Known::Nothing;
            readable = parts[0] == L"ok";
            total = _wtoi(std::wstring(parts[1]).c_str());
            self = parts[2];
            continue;
        }
        if (!Split(line, parts, 5) || parts[2].empty() || folder.items.size() >= 200) continue;
        Item item;
        item.isFolder = parts[0] == L"d";
        item.name = parts[1].substr(0, 260);
        (item.isFolder ? item.live : item.target) = parts[2];
        item.note = parts[3];
        if (!parts[4].empty()) item.icon = directory + L"\\" + std::wstring(parts[4]);
        item.most = folder.most;
        item.byName = folder.byName;
        folder.items.push_back(std::move(item));
    }
    if (first) return Known::Nothing;
    if (!readable) return Known::Unreadable;
    Item whole;
    whole.name = words::Say(L"Open in File Explorer");
    whole.target = self;
    whole.icon = directory + L"\\" + kOwnPicture;
    if (const int more = total - static_cast<int>(folder.items.size()); more > 0)
        whole.note = words::Count(L"{0} more|{0} more", more);
    folder.items.push_back(std::move(whole));
    return Known::Listed;
}

}  // namespace tbf::live
