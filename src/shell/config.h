// The folders, as the editor saves them in config.json. Read-only here: nothing in explorer
// writes the file.
#pragma once
#include <algorithm>
#include <memory>
#include <string>
#include <vector>

namespace tbf {

struct Item {
    bool isFolder = false;
    std::wstring name;
    std::wstring target;      // program, file, folder, shortcut, URL or shell:AppsFolder\...
    std::wstring args;
    std::wstring workingDir;
    std::wstring icon;        // a PNG file name in icons\, or empty
    bool runAsAdmin = false;
    int columns = 0;          // folders only; 0 = choose automatically
    std::vector<Item> items;  // folders only
    // A live folder shows what is in a directory at the moment (shell\live.h). `live` is its path, or
    // shell:Downloads and the like; the items here are then none.
    std::wstring live;
    int most = 23;            // live folders: so many of the files
    bool byName = false;      // and in this order; else the newest first
    bool unasked = false;     // folders: everything in it opens without the question
    bool markDirect = false;  // folders: the bar under it is for the programs right in it, not for those in folders inside
    bool ownPicture = false;  // folders: the picture is not made from what is inside
    std::wstring note;        // a second line under the name, where the panel makes the item itself
};

// Whether something in the folder is open, however deep unless it is `direct`; `open` says it of one program.
template <class Open>
bool AnyOpen(const Item& folder, bool direct, const Open& open) {
    return std::any_of(folder.items.begin(), folder.items.end(),
                       [&](const Item& inside) { return inside.isFolder ? !direct && AnyOpen(inside, false, open) : open(inside); });
}

// Whether the bar for open programs belongs under the folder. How the folders inside have theirs does not matter for it.
template <class Open>
bool Marked(const Item& folder, const Open& open) {
    return AnyOpen(folder, folder.markDirect, open);
}

// A folder that is pinned to the taskbar. How its panel lays itself out goes for every folder inside.
struct Folder : Item {
    std::wstring id;
    std::wstring appId;              // the pin's AppUserModelID
    bool paged = false;              // pages that slide sideways, not a list that scrolls
    int maxColumns = 0, maxRows = 0;  // both set: at most this many; 0: as much of the screen as allowed
};

// The program that is to show directories, where the user has chosen one. Settings has written down how it is started.
struct FileManager {
    std::wstring name;     // empty: File Explorer
    std::wstring program;  // its path; empty: whatever Windows opens a directory with
    std::wstring open;     // its arguments for a directory (open\manager.h); empty: the directory
    std::wstring show;     // its arguments for a file in its directory; empty: only the directory is opened
};

struct Settings {
    float maxWidthShare = 0.40f;  // of the monitor
    float maxHeightShare = 0.50f;
    bool keepTaskbarShown = true;
    bool markFolders = true;  // a bar under folders with an open program somewhere inside
    std::wstring language;    // "en", "ar"; empty: as Windows
    FileManager fileManager;
};

struct Config {
    Settings settings;
    std::vector<Folder> folders;

    const Folder* Find(const wchar_t* appId) const;
};

// Parses the file's text (UTF-8). Returns null if it is not a usable configuration.
std::shared_ptr<const Config> ParseConfig(const char* bytes, size_t length, std::wstring* error);

// Reads config.json from a data directory, again only when the file has changed. A file that
// cannot be read or understood leaves the last good configuration in place.
class ConfigStore {
public:
    std::shared_ptr<const Config> Load(const std::wstring& dataDirectory);
    void Forget();
    // What an edit in the panel made of it, until the file that says the same has been written.
    void Take(std::shared_ptr<const Config> edited) { config_ = std::move(edited); }
    unsigned long long Written() const { return written_; }  // of the file it last read

private:
    std::shared_ptr<const Config> config_;
    unsigned long long written_ = 0;
    unsigned long long size_ = 0;
};

}  // namespace tbf
