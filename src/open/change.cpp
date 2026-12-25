#include "change.h"

#include <windows.h>

#include <vector>

#include "../common/product.h"
#include "../common/util.h"
#include "../shell/edit.h"
#include "../shell/log.h"

namespace tbf::change {
namespace {

using json::Type;
using json::Value;

std::vector<std::wstring> Parts(const std::wstring& address) {
    std::vector<std::wstring> parts;
    for (size_t from = 0;;) {
        const size_t end = address.find(edit::kBetween, from);
        parts.push_back(address.substr(from, end == std::wstring::npos ? end : end - from));
        if (end == std::wstring::npos) return parts;
        from = end + 1;
    }
}

// The folder with this identity, as Config::Find.
Value* Root(Value& config, const std::wstring& appId) {
    Value* const folders = config.Get(L"folders");
    if (!folders || folders->type != Type::Array) return nullptr;
    for (Value& folder : folders->items)
        if (!folder.Text(L"appId").empty() && _wcsicmp(folder.Text(L"appId").c_str(), appId.c_str()) == 0) return &folder;
    constexpr size_t kPrefix = ARRAYSIZE(kAppIdPrefix) - 1;
    if (_wcsnicmp(appId.c_str(), kAppIdPrefix, kPrefix) != 0) return nullptr;
    const size_t dot = appId.find(L'.', kPrefix);
    const std::wstring id = appId.substr(kPrefix, dot == std::wstring::npos ? dot : dot - kPrefix);
    for (Value& folder : folders->items)
        if (!id.empty() && _wcsicmp(folder.Text(L"id").c_str(), id.c_str()) == 0) return &folder;
    return nullptr;
}

Value* Items(Value& folder) {
    if (!folder.Get(L"items")) {
        folder.members.emplace_back(L"items", Value());
        folder.members.back().second.type = Type::Array;
    }
    Value* const items = folder.Get(L"items");
    return items->type == Type::Array ? items : nullptr;
}

// "4|3D": the fifth, if that is still called 3D, or else the first that is; -1 if none is.
int Place(const Value& items, const std::wstring& step) {
    const size_t bar = step.find(L'|');
    if (bar == std::wstring::npos) return -1;
    const std::wstring name = step.substr(bar + 1);
    const int at = _wtoi(step.c_str()), count = static_cast<int>(items.items.size());
    const auto called = [&](int i) { return items.items[i].Text(L"name").substr(0, 260) == name; };
    if (at >= 0 && at < count && called(at)) return at;
    for (int i = 0; i < count; ++i)
        if (called(i)) return i;
    return -1;
}

// What an address leads to. Asked for as a folder, it is the last on the way; else its place in that one.
struct Found {
    std::vector<Value*> way;  // from the folder on the taskbar
    int at = -1;
};

bool Follow(Value& config, const std::wstring& address, bool asFolder, Found& found) {
    const std::vector<std::wstring> parts = Parts(address);
    Value* folder = Root(config, parts[0]);
    if (!folder) return false;
    found.way.push_back(folder);
    for (size_t i = 1; i < parts.size(); ++i) {
        Value* const items = Items(*folder);
        const int at = items ? Place(*items, parts[i]) : -1;
        if (at < 0) return false;
        if (i + 1 == parts.size() && !asFolder) {
            found.at = at;
            return true;
        }
        folder = &items->items[at];
        found.way.push_back(folder);
    }
    return asFolder;
}

// Pictures made of what is inside are out of date now; Settings draws new ones.
void ForgetPictures(const Found& found) {
    for (Value* const folder : found.way) {
        const std::wstring& style = folder->Text(L"iconStyle");
        if ((style.empty() || style == L"contents") && folder->Text(L"live").empty()) folder->Set(L"icon", std::wstring());
    }
}

int Bounded(int index, const Value& items) {
    const int count = static_cast<int>(items.items.size());
    return index < 0 || index > count ? count : index;
}

std::string ReadAll(const std::wstring& path) {
    const Handle file(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                  nullptr, OPEN_EXISTING, 0, nullptr));
    LARGE_INTEGER size = {};
    if (!file || !GetFileSizeEx(file.Get(), &size) || size.QuadPart > (4 << 20)) return "";
    std::string bytes(static_cast<size_t>(size.QuadPart), '\0');
    DWORD read = 0;
    if (!ReadFile(file.Get(), bytes.data(), static_cast<DWORD>(bytes.size()), &read, nullptr) || read != bytes.size())
        return "";
    return bytes;
}

// Onto the disk itself, so that a power cut cannot leave half of it.
bool WriteAll(const std::wstring& path, const std::string& bytes) {
    const Handle file(CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_FLAG_WRITE_THROUGH, nullptr));
    DWORD written = 0;
    return file && WriteFile(file.Get(), bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr) &&
           written == bytes.size() && FlushFileBuffers(file.Get());
}

struct Turn {  // one change at a time; Settings takes it too (editor\Model.cs)
    const Handle mutex{CreateMutexW(nullptr, FALSE, L"Local\\TaskbarFolders.Config")};
    bool mine = false;
    Turn() {
        const DWORD waited = mutex ? WaitForSingleObject(mutex.Get(), 5000) : WAIT_FAILED;
        mine = waited == WAIT_OBJECT_0 || waited == WAIT_ABANDONED;
    }
    ~Turn() {
        if (mine) ReleaseMutex(mutex.Get());
    }
};

}  // namespace

bool Apply(Value& config, const Request& request, Value& undo) {
    if (request.kind == L"unask") {
        Found folder;
        if (!Follow(config, request.item, true, folder)) return false;
        folder.way.back()->Set(L"openAllUnasked", true);
        return true;
    }
    if (request.kind == L"putback") {
        const Value* const item = undo.Get(L"item");
        Found folder;
        if (!item || !Follow(config, undo.Text(L"folder"), true, folder)) return false;
        Value* const items = Items(*folder.way.back());
        if (!items) return false;
        items->items.insert(items->items.begin() + Bounded(_wtoi(undo.Text(L"index").c_str()), *items), *item);
        ForgetPictures(folder);
        return true;
    }
    if (request.kind == L"add") {
        Found folder;
        if (request.add.empty() || !Follow(config, request.folder, true, folder) || !folder.way.back()->Text(L"live").empty())
            return false;
        Value* const items = Items(*folder.way.back());
        if (!items) return false;
        std::vector<Value> made;
        for (const New& thing : request.add) {  // as Settings writes one (editor\Model.cs)
            Value item;
            item.type = Type::Object;
            item.Set(L"kind", std::wstring(L"app"));
            item.Set(L"name", thing.name.substr(0, 260));
            item.Set(L"target", thing.target);
            for (const wchar_t* const nothing : {L"args", L"workingDir"}) item.Set(nothing, std::wstring());
            item.Set(L"icon", thing.icon);
            item.Set(L"runAsAdmin", false);
            made.push_back(std::move(item));
        }
        items->items.insert(items->items.begin() + Bounded(request.index, *items), made.begin(), made.end());
        ForgetPictures(folder);
        return true;
    }
    Found from;
    if (!Follow(config, request.item, false, from) || from.at < 0) return false;
    Value* items = Items(*from.way.back());
    if (request.kind == L"rename") {
        items->items[from.at].Set(L"name", request.name);
        return true;
    }
    if (request.kind == L"remove") {
        undo = Value();
        undo.type = Type::Object;
        undo.Set(L"folder", request.item.substr(0, request.item.rfind(edit::kBetween)));
        undo.Set(L"index", std::to_wstring(from.at));
        undo.members.emplace_back(L"item", items->items[from.at]);
        items->items.erase(items->items.begin() + from.at);
        ForgetPictures(from);
        return true;
    }
    if (request.kind == L"takeout") {
        if (request.index < 1 || request.index > static_cast<int>(items->items.size()) - from.at) return false;
        items->items.erase(items->items.begin() + from.at, items->items.begin() + from.at + request.index);
        ForgetPictures(from);
        return true;
    }
    if (request.kind != L"move") return false;
    Found to;
    if (!Follow(config, request.folder, true, to) || !to.way.back()->Text(L"live").empty()) return false;
    for (const Value* const folder : to.way)
        if (folder == &items->items[from.at]) return false;  // into itself
    if (!Items(*to.way.back())) return false;
    ForgetPictures(from);
    ForgetPictures(to);
    items = Items(*from.way.back());  // which can have moved in memory
    // By place and not by pointer from here on: taking something out of a list moves what comes after it,
    // and a folder on the way may be one of those.
    Value item = items->items[from.at];
    const bool same = to.way.back() == from.way.back();
    int at = Bounded(request.index, *Items(*to.way.back()));
    if (same) {
        if (at > from.at) --at;
        items->items.erase(items->items.begin() + from.at);
        items->items.insert(items->items.begin() + at, std::move(item));
        return true;
    }
    // A mark that no name has, to find the old place by once the new one has been made.
    items->items[from.at].Set(L"\x1ftaken", true);
    Value* const target = Items(*to.way.back());
    target->items.insert(target->items.begin() + at, std::move(item));
    const auto drop = [](const auto& self, Value& folder) -> bool {
        Value* const inside = folder.Get(L"items");
        if (!inside) return false;
        for (size_t i = 0; i < inside->items.size(); ++i) {
            if (inside->items[i].Get(L"\x1ftaken")) return inside->items.erase(inside->items.begin() + i), true;
            if (self(self, inside->items[i])) return true;
        }
        return false;
    };
    for (Value& folder : config.Get(L"folders")->items)
        if (drop(drop, folder)) return true;
    return false;
}

bool Make(const std::wstring& data, const Request& request) {
    const Turn turn;
    const std::wstring path = data + L"\\config.json", fresh = path + L".new", undoPath = data + L"\\undo.json";
    const std::string before = ReadAll(path);
    Value config, undo;
    std::wstring error;
    if (!turn.mine || !json::Parse(before.data(), before.size(), config, &error)) {
        Log(L"edit: the folders could not be read (%s)", error.c_str());
        return false;
    }
    if (request.kind == L"putback") {
        const std::string kept = ReadAll(undoPath);
        if (!json::Parse(kept.data(), kept.size(), undo, &error)) return false;
    }
    if (!Apply(config, request, undo)) {
        Log(L"edit: %s: it is not there any more", request.kind.c_str());
        return false;
    }
    if (request.kind == L"remove" && !WriteAll(undoPath, json::Write(undo))) return false;
    // The first change of a day keeps what was there, as in Settings.
    SYSTEMTIME now;
    GetLocalTime(&now);
    wchar_t copy[64];
    swprintf_s(copy, L"\\backups\\config-%04d%02d%02d.json", now.wYear, now.wMonth, now.wDay);
    CreateDirectoryW((data + L"\\backups").c_str(), nullptr);
    CopyFileW(path.c_str(), (data + copy).c_str(), TRUE);
    if (!WriteAll(fresh, json::Write(config))) return false;
    if (!ReplaceFileW(path.c_str(), fresh.c_str(), (data + L"\\config.bak.json").c_str(), REPLACEFILE_IGNORE_MERGE_ERRORS,
                      nullptr, nullptr) &&
        !MoveFileExW(fresh.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        Log(L"edit: the folders could not be written (%lu)", GetLastError());
        return false;
    }
    if (request.kind == L"putback") DeleteFileW(undoPath.c_str());
    return true;
}

}  // namespace tbf::change
