#include "config.h"

#include <cwchar>

#include "../common/product.h"
#include "../common/util.h"
#include "json.h"
#include "log.h"

namespace tbf {
namespace {

constexpr unsigned long long kLargestFile = 4 << 20;
constexpr size_t kMostItems = 4000;  // in the whole configuration

std::wstring Text(const json::Value& object, const wchar_t* key) {
    const json::Value* value = object.Get(key);
    return value && value->type == json::Type::String ? value->text : std::wstring();
}

double Number(const json::Value& object, const wchar_t* key, double otherwise) {
    const json::Value* value = object.Get(key);
    return value && value->type == json::Type::Number ? value->number : otherwise;
}

bool Flag(const json::Value& object, const wchar_t* key, bool otherwise) {
    const json::Value* value = object.Get(key);
    return value && value->type == json::Type::Bool ? value->boolean : otherwise;
}

// An icon is a file name inside icons\, never a path that could point elsewhere.
std::wstring IconName(const json::Value& object) {
    std::wstring name = Text(object, L"icon");
    if (name.find_first_of(L"\\/:") != std::wstring::npos) name.clear();
    return name;
}

void ReadItems(const json::Value& object, Item& folder, size_t& count);

void ReadItem(const json::Value& object, Item& item, size_t& count) {
    item.isFolder = Text(object, L"kind") == L"folder" || object.Get(L"items") != nullptr;
    item.name = Text(object, L"name").substr(0, 260);  // drawn on the taskbar's thread, so not endless
    item.target = Text(object, L"target");
    item.args = Text(object, L"args");
    item.workingDir = Text(object, L"workingDir");
    item.icon = IconName(object);
    item.runAsAdmin = Flag(object, L"runAsAdmin", false);
    const double columns = Number(object, L"columns", 0);
    item.columns = columns >= 1 && columns <= 64 ? static_cast<int>(columns) : 0;
    if (!item.isFolder) return;
    item.live = Text(object, L"live").substr(0, 1000);
    const double most = Number(object, L"liveCount", 23);
    item.most = most >= 1 && most <= 200 ? static_cast<int>(most) : 23;
    item.byName = Text(object, L"liveOrder") == L"name";
    item.unasked = Flag(object, L"openAllUnasked", false);
    item.markDirect = Flag(object, L"markDirect", false);
    const std::wstring sizing = Text(object, L"sizing");
    item.ownSize = sizing == L"grid" || sizing == L"screen";
    if (sizing == L"grid") {
        const double wide = Number(object, L"maxColumns", 4), tall = Number(object, L"maxRows", 3);
        item.size = {wide >= 1 && wide <= 100 ? static_cast<int>(wide) : 4, tall >= 1 && tall <= 100 ? static_cast<int>(tall) : 3,
                     Flag(object, L"exactSize", false)};
    }
    item.ownFill = ReadFill(Text(object, L"fill"), item.fill);
    const std::wstring style = Text(object, L"iconStyle");
    item.ownPicture = !style.empty() && style != L"contents";
    if (item.live.empty()) ReadItems(object, item, count);
}

void ReadItems(const json::Value& object, Item& folder, size_t& count) {
    const json::Value* items = object.Get(L"items");
    if (!items || items->type != json::Type::Array) return;
    for (const json::Value& value : items->items) {
        if (value.type != json::Type::Object || count >= kMostItems) continue;
        ++count;
        folder.items.emplace_back();
        ReadItem(value, folder.items.back(), count);
    }
}

}  // namespace

void HandDown(Item& folder) {
    for (Item& inside : folder.items) {
        if (!inside.isFolder) continue;
        if (!inside.ownSize) inside.size = folder.size;
        if (!inside.ownFill) inside.fill = folder.fill;
        HandDown(inside);
    }
}

// The identity of a folder, or one of the identities its pin takes: the prefix, the folder's id, and
// then perhaps a dot and what tells one name or picture from another (editor\Pins.cs).
const Folder* Config::Find(const wchar_t* appId) const {
    for (const Folder& folder : folders)
        if (_wcsicmp(folder.appId.c_str(), appId) == 0) return &folder;
    constexpr size_t kPrefix = ARRAYSIZE(kAppIdPrefix) - 1;
    if (_wcsnicmp(appId, kAppIdPrefix, kPrefix) != 0) return nullptr;
    const wchar_t* id = appId + kPrefix;
    const size_t length = wcscspn(id, L".");
    for (const Folder& folder : folders)
        if (length && folder.id.size() == length && _wcsnicmp(folder.id.c_str(), id, length) == 0) return &folder;
    return nullptr;
}

std::shared_ptr<const Config> ParseConfig(const char* bytes, size_t length, std::wstring* error) {
    json::Value root;
    if (!json::Parse(bytes, length, root, error)) return nullptr;
    const json::Value* folders = root.Get(L"folders");
    if (root.type != json::Type::Object || !folders || folders->type != json::Type::Array) {
        if (error) *error = L"there is no \"folders\" list";
        return nullptr;
    }
    auto config = std::make_shared<Config>();
    if (const json::Value* settings = root.Get(L"settings")) {
        const double width = Number(*settings, L"maxWidthPercent", 40), height = Number(*settings, L"maxHeightPercent", 50);
        if (width >= 10 && width <= 95) config->settings.maxWidthShare = static_cast<float>(width / 100);
        if (height >= 10 && height <= 95) config->settings.maxHeightShare = static_cast<float>(height / 100);
        config->settings.keepTaskbarShown = Flag(*settings, L"keepTaskbarShown", true);
        config->settings.markFolders = Flag(*settings, L"markFolders", true);
        config->settings.language = Text(*settings, L"language").substr(0, 20);
        if (const json::Value* manager = settings->Get(L"fileManager"); manager && manager->type == json::Type::Object) {
            FileManager& chosen = config->settings.fileManager;
            chosen.program = Text(*manager, L"program").substr(0, 1000);
            chosen.name = Text(*manager, L"name").substr(0, 60);
            chosen.open = Text(*manager, L"open").substr(0, 1000);
            chosen.show = Text(*manager, L"show").substr(0, 1000);
        }
    }
    size_t count = 0;
    for (const json::Value& value : folders->items) {
        if (value.type != json::Type::Object) continue;
        Folder folder;
        ReadItem(value, folder, count);
        if (!folder.isFolder) ReadItems(value, folder, count);
        folder.isFolder = true;
        folder.paged = Text(value, L"view") == L"pages";
        HandDown(folder);
        folder.id = Text(value, L"id");
        folder.appId = Text(value, L"appId");
        if (folder.appId.empty() && !folder.id.empty()) folder.appId = kAppIdPrefix + folder.id;
        if (!folder.appId.empty()) config->folders.push_back(std::move(folder));
    }
    return config;
}

std::shared_ptr<const Config> ConfigStore::Load(const std::wstring& dataDirectory) {
    const std::wstring path = dataDirectory + L"\\config.json";
    const Handle file(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                  nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!file) {
        if (const DWORD error = GetLastError(); error != ERROR_FILE_NOT_FOUND) Log(L"config: could not be opened, error %lu", error);
        return config_;
    }
    BY_HANDLE_FILE_INFORMATION information;
    if (!GetFileInformationByHandle(file.Get(), &information)) return config_;
    const auto written = static_cast<unsigned long long>(information.ftLastWriteTime.dwHighDateTime) << 32 |
                         information.ftLastWriteTime.dwLowDateTime;
    const auto size = static_cast<unsigned long long>(information.nFileSizeHigh) << 32 | information.nFileSizeLow;
    if (config_ && written == written_ && size == size_) return config_;
    if (size == 0 || size > kLargestFile) {
        Log(L"config: ignored, it is %llu bytes", size);
        return config_;
    }
    std::vector<char> bytes(static_cast<size_t>(size));
    DWORD read = 0;
    if (!ReadFile(file.Get(), bytes.data(), static_cast<DWORD>(bytes.size()), &read, nullptr) || read != bytes.size()) {
        Log(L"config: could not be read, error %lu", GetLastError());
        return config_;
    }
    std::wstring error;
    std::shared_ptr<const Config> parsed = ParseConfig(bytes.data(), bytes.size(), &error);
    if (!parsed) {
        Log(L"config: not used (%s)", error.c_str());
        return config_;
    }
    config_ = parsed;
    written_ = written;
    size_ = size;
    Log(L"config: %zu folders", config_->folders.size());
    return config_;
}

void ConfigStore::Forget() {
    config_.reset();
    written_ = size_ = 0;
}

}  // namespace tbf
