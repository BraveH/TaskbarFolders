// Checks of what changes, finds and lists what is in the folders; part of unit.exe.
#include <windows.h>

#include <objbase.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <random>
#include <string>

#include "../src/common/words.h"
#include "../src/open/change.h"
#include "../src/shell/apps.h"
#include "../src/shell/config.h"
#include "../src/shell/edit.h"
#include "../src/shell/json.h"
#include "../src/shell/layout.h"
#include "../src/shell/live.h"
#include "../src/shell/search.h"

void Check(bool ok, const char* what);

namespace {

using tbf::Config;
using tbf::Item;
using tbf::edit::Address;
using tbf::edit::Change;
using tbf::json::Value;

std::shared_ptr<const Config> Read(const std::string& text) {
    std::wstring error;
    return tbf::ParseConfig(text.data(), text.size(), &error);
}

Value Parse(const std::string& text) {
    Value value;
    std::wstring error;
    Check(tbf::json::Parse(text.data(), text.size(), value, &error), "what was written can be read");
    return value;
}

bool Same(const Item& a, const Item& b) {
    return a.name == b.name && a.target == b.target && a.isFolder == b.isFolder && a.icon == b.icon && a.unasked == b.unasked && a.markDirect == b.markDirect &&
           a.live == b.live && std::equal(a.items.begin(), a.items.end(), b.items.begin(), b.items.end(), Same);
}

bool Same(const Config& a, const Config& b) {
    return std::equal(a.folders.begin(), a.folders.end(), b.folders.begin(), b.folders.end(),
                      [](const Item& x, const Item& y) { return Same(x, y); });
}

const char kSmall[] = R"({"version":1,"other":{"kept":[1,2.5,null]},"folders":[
  {"id":"a","kind":"folder","name":"Create","icon":"a.png","items":[
    {"kind":"app","name":"One","target":"1.exe","mine":"kept"},
    {"kind":"folder","name":"3D","icon":"b.png","items":[{"kind":"app","name":"Two","target":"2.exe"},{"kind":"app","name":"Three","target":"3.exe"}]},
    {"kind":"app","name":"Four","target":"4.exe"},
    {"kind":"folder","name":"Own","icon":"own.png","iconStyle":"image","items":[]},
    {"kind":"folder","name":"Files","live":"shell:Downloads","liveCount":5}]},
  {"id":"b","kind":"folder","name":"Work","items":[{"kind":"app","name":"One","target":"5.exe"}]}]})";

std::vector<std::wstring> Names(const Item& folder) {
    std::vector<std::wstring> names;
    for (const Item& item : folder.items) names.push_back(item.name);
    return names;
}

using List = std::vector<std::wstring>;

void Changes() {
    const auto config = Read(kSmall);
    Check(config && config->folders.size() == 2, "the small configuration");
    Address create, landed;
    create.root = 0;
    Item item;

    Change move = {Change::Kind::Move, create.Child(0), create, 3};
    auto moved = tbf::edit::Apply(*config, move, item, landed);
    Check(moved && Names(moved->folders[0]) == List{L"3D", L"Four", L"One", L"Own", L"Files"} && landed == create.Child(2), "moved further on");
    move = {Change::Kind::Move, create.Child(2), create, 0};
    moved = tbf::edit::Apply(*config, move, item, landed);
    Check(moved && Names(moved->folders[0]) == List{L"Four", L"One", L"3D", L"Own", L"Files"} && landed == create.Child(0), "moved back");
    move = {Change::Kind::Move, create.Child(0), create.Child(1), -1};
    moved = tbf::edit::Apply(*config, move, item, landed);
    Check(moved && Names(moved->folders[0].items[0]) == List{L"Two", L"Three", L"One"} && landed == create.Child(0).Child(2),
          "into a folder after it, whose place moves up");
    Check(moved && moved->folders[0].icon.empty() && moved->folders[0].items[0].icon.empty() && moved->folders[0].items[2].icon == L"own.png",
          "pictures made of what is inside are forgotten, a picture of one's own is not");
    move = {Change::Kind::Move, create.Child(1).Child(0), create, 0};
    moved = tbf::edit::Apply(*config, move, item, landed);
    Check(moved && Names(moved->folders[0]) == List{L"Two", L"One", L"3D", L"Four", L"Own", L"Files"} &&
              Names(moved->folders[0].items[2]) == List{L"Three"},
          "out of a folder, to before it");
    move = {Change::Kind::Move, create.Child(1), create.Child(1), 0};
    Check(!tbf::edit::Apply(*config, move, item, landed), "a folder does not go into itself");
    move = {Change::Kind::Move, create.Child(0), create.Child(4), 0};
    Check(!tbf::edit::Apply(*config, move, item, landed), "nor anything into a live folder");
    const Change remove = {Change::Kind::Remove, create.Child(1)};
    moved = tbf::edit::Apply(*config, remove, item, landed);
    Check(moved && item.name == L"3D" && item.items.size() == 2 && moved->folders[0].items.size() == 4, "removed, with what was in it");
    Check(!tbf::edit::Apply(*config, {Change::Kind::Remove, create}, item, landed), "a folder on the taskbar is not removed here");
    Check(tbf::edit::Text(*config, create.Child(1).Child(0)) == L"TaskbarFolders.Folder.a\x1f" L"1|3D\x1f" L"0|Two", "an address as text");
    Check(tbf::edit::Way(*config, create.Child(1).Child(0), L" > ") == L"Create > 3D", "and as the way there");

    // In the file: what is not ours to know stays.
    Value file = Parse(kSmall), undo;
    Check(tbf::change::Apply(file, {L"move", L"TaskbarFolders.Folder.a\x1f" L"0|One", L"TaskbarFolders.Folder.b", -1, L""}, undo), "to another folder");
    const std::string written = tbf::json::Write(file);
    Check(written.find("\"mine\": \"kept\"") != std::string::npos && written.find("2.5") != std::string::npos &&
              written.find("taken") == std::string::npos,
          "with everything it said");
    const auto after = Read(written);
    Check(after && Names(after->folders[1]) == List{L"One", L"One"} && after->folders[0].items.size() == 4, "and it is there");
    Check(tbf::change::Apply(file, {L"rename", L"TaskbarFolders.Folder.a.0123abcd\x1f" L"7|Four", L"", 0, L"\"Q\" \x0645"}, undo),
          "a pin's own identity, and an item that is elsewhere by now");
    Check(Names(Read(tbf::json::Write(file))->folders[0])[1] == L"\"Q\" \x0645", "renamed to what needs escaping");
    Check(!tbf::change::Apply(file, {L"remove", L"TaskbarFolders.Folder.a\x1f" L"0|Gone", L"", 0, L""}, undo), "what is gone is not removed");

    // What is dropped on the panel comes in as one change, and goes again as one.
    const tbf::change::Request add = {L"add", L"", L"TaskbarFolders.Folder.a\x1f" L"1|3D", 1, L"",
                                      {{L"Notes", L"C:\\Some where\\Notes.txt", L"a.png"}, {L"Site", L"https://example.com/?a=1&b=2", L""}}};
    file = Parse(kSmall);
    Check(tbf::change::Apply(file, add, undo), "two are added");
    auto added = Read(tbf::json::Write(file));
    Check(added && Names(added->folders[0].items[1]) == List{L"Two", L"Notes", L"Site", L"Three"}, "between the others");
    Check(added && added->folders[0].items[1].items[1].target == L"C:\\Some where\\Notes.txt" && added->folders[0].items[1].items[1].icon == L"a.png" &&
              added->folders[0].items[1].items[2].target == L"https://example.com/?a=1&b=2" && !added->folders[0].items[1].items[1].runAsAdmin,
          "with what they open and their pictures");
    Check(added && added->folders[0].items[1].icon.empty() && added->folders[0].icon.empty(), "and the folder's picture is made again");
    const Address first = create.Child(1).Child(1);
    Check(added && tbf::change::Apply(file, {L"takeout", tbf::edit::Text(*added, first), L"", 2, L""}, undo), "taken out again");
    Check(Names(Read(tbf::json::Write(file))->folders[0].items[1]) == List{L"Two", L"Three"}, "both of them, and nothing else");
    const auto without = added ? tbf::edit::Apply(*added, {Change::Kind::TakeOut, first, {}, 2}, item, landed) : nullptr;
    Check(without && Names(without->folders[0].items[1]) == List{L"Two", L"Three"} && landed == create.Child(1), "in the panel too");
    Check(added && !tbf::edit::Apply(*added, {Change::Kind::TakeOut, first, {}, 4}, item, landed), "but not more than there are");
    file = Parse(kSmall);
    Check(!tbf::change::Apply(file, {L"add", L"", L"TaskbarFolders.Folder.a\x1f" L"4|Files", 0, L"", {{L"N", L"n", L""}}}, undo), "nothing goes into a live folder");
    Check(!tbf::change::Apply(file, {L"add", L"", L"TaskbarFolders.Folder.gone", 0, L"", {{L"N", L"n", L""}}}, undo), "nor into one that is gone");
    Check(tbf::change::Apply(file, {L"add", L"", L"TaskbarFolders.Folder.b", 99, L"", {{L"N", L"n", L""}}}, undo) &&
              Names(Read(tbf::json::Write(file))->folders[1]) == List{L"One", L"N"},
          "past the last is at the end");
}

// The panel changes its copy and TbfOpen.exe the file. They have to come to the same, whatever is done.
void SameEitherWay() {
    std::mt19937 random(20261223);
    const auto pick = [&random](int below) { return below > 0 ? static_cast<int>(random() % below) : 0; };
    int made = 0, refused = 0;
    for (int run = 0; run < 60; ++run) {
        int number = 0;
        const auto items = [&](const auto& self, int depth) -> std::string {
            std::string text = "[";
            for (int i = 0, count = pick(6); i < count; ++i) {
                if (i) text += ",";
                const std::string name = "\"n" + std::to_string(number++ % 9) + "\"";  // some names twice
                if (depth < 3 && pick(3) == 0)
                    text += "{\"kind\":\"folder\",\"name\":" + name + ",\"icon\":\"x.png\"" + (pick(4) ? "" : ",\"iconStyle\":\"image\"") +
                            ",\"items\":" + self(self, depth + 1) + "}";
                else
                    text += "{\"kind\":\"app\",\"name\":" + name + ",\"target\":\"" + std::to_string(number) + ".exe\"}";
            }
            return text + "]";
        };
        std::string text = "{\"folders\":[";
        for (int i = 0; i < 3; ++i)
            text += std::string(i ? "," : "") + "{\"id\":\"f" + std::to_string(i) + "\",\"kind\":\"folder\",\"name\":\"F\",\"items\":" + items(items, 0) + "}";
        text += "]}";
        auto config = Read(text);
        Value file = Parse(text), undo;
        Item taken;
        Address home;
        bool any = false;
        int index = 0;
        for (int step = 0; step < 60; ++step) {
            std::vector<Address> all, folders;
            const auto walk = [&](const auto& self, const Item& folder, const Address& at) -> void {
                folders.push_back(at);
                for (int i = 0; i < static_cast<int>(folder.items.size()); ++i) {
                    all.push_back(at.Child(i));
                    if (folder.items[i].isFolder) self(self, folder.items[i], at.Child(i));
                }
            };
            for (int i = 0; i < 3; ++i) {
                Address at;
                at.root = i;
                walk(walk, config->folders[i], at);
            }
            if (all.empty()) break;
            Change change = {static_cast<Change::Kind>(pick(6))};
            change.item = change.kind == Change::Kind::Unask ? folders[pick(static_cast<int>(folders.size()))] : all[pick(static_cast<int>(all.size()))];
            change.folder = folders[pick(static_cast<int>(folders.size()))];
            change.index = pick(7) - 1;
            change.name = L"r" + std::to_wstring(step);
            if (change.kind == Change::Kind::TakeOut) {
                if (pick(4)) continue;  // they would soon be empty
                change.index = pick(3);
            }
            if (change.kind == Change::Kind::PutBack) {
                if (!any) continue;
                change.folder = home;
                change.index = index;
            }
            const tbf::change::Request request = {tbf::edit::kNames[static_cast<int>(change.kind)], tbf::edit::Text(*config, change.item),
                                                  tbf::edit::Text(*config, change.folder), change.index, change.name};
            Address landed;
            Item item = taken;
            const auto edited = tbf::edit::Apply(*config, change, item, landed);
            Value next = file;
            const bool also = tbf::change::Apply(next, request, undo);
            if (!edited || !also) {
                Check(!edited == !also, "both do it or neither does");
                ++refused;
                continue;
            }
            if (change.kind == Change::Kind::Remove) {
                taken = item;
                home = change.item.Parent();
                index = change.item.steps.back();
                any = true;
            } else if (change.kind == Change::Kind::TakeOut) {
                any = false;
                Check(landed == change.item.Parent(), "the folder is what is left");
            } else if (change.kind != Change::Kind::Unask && change.kind != Change::Kind::Rename) {
                any = false;  // the way back may lead elsewhere now
                const Item* const at = tbf::edit::At(*edited, landed);
                const Item* const was = change.kind == Change::Kind::PutBack ? &taken : tbf::edit::At(*config, change.item);
                Check(at && was && at->target == was->target && at->name == was->name, "it is where it says it landed");
            } else if (change.kind == Change::Kind::Rename) {
                any = false;  // the folder it was in may be called something else
            }
            config = edited;
            file = std::move(next);
            ++made;
            const auto again = Read(tbf::json::Write(file));
            if (!again || !Same(*again, *config)) {
                Check(false, "the file says what the panel shows");
                return;
            }
        }
    }
    Check(made > 1500, "many changes were tried");
    std::printf("  %d changes the same either way, %d refused by both\n", made, refused);
}

void Searching() {
    using tbf::search::Fit;
    Check(Fit(L"Renders", L"re") == 0, "the start of a name");
    Check(Fit(L"Visual Studio Code", L"stu") == 1, "the start of a word");
    Check(Fit(L"Visual Studio Code", L"vsc") == 2, "the first letters");
    Check(Fit(L"Notepad", L"pad") == 3, "the middle");
    Check(Fit(L"Notepad", L"x") == -1 && Fit(L"Notepad", L"") == -1 && Fit(L"Notepad", L"  ") == -1, "and nothing else");
    Check(Fit(L"Visual Studio Code", L"code vis") == 1 && Fit(L"Visual Studio", L"code vis") == -1, "every word, in any order");
    Check(Fit(L"R\x00E9sum\x00E9", L"RESUME") == 0, "case and accents aside");
    Check(Fit(L"\x0627\x0644\x0645\x0644\x0641\x0627\x062A", L"\x0645\x0644\x0641") == 3, "in Arabic");
    const auto config = Read(kSmall);
    tbf::edit::Address first, second;
    first.root = 0;
    second.root = 1;
    const auto found = tbf::search::Find(*config, L"one", second, 10);
    Check(found.size() == 1 && found[0].root == 1, "only in the folder that is open");
    const auto here = tbf::search::Find(*config, L"three", first, 10);
    Check(here.size() == 1 && here[0].steps == std::vector<int>{1, 1}, "at any depth");
    Check(tbf::search::Find(*config, L"three", first.Child(1), 10).size() == 1 && tbf::search::Find(*config, L"three", second, 10).empty() &&
              tbf::search::Find(*config, L"one", first.Child(1), 10).empty(),
          "a folder inside has its own, and not what is beside it");
    Check(tbf::edit::Way(*config, here[0], L" > ", first) == config->folders[0].items[1].name &&
              tbf::edit::Way(*config, here[0], L" > ", first.Child(1)).empty() &&
              tbf::edit::Way(*config, here[0], L" > ") == config->folders[0].name + L" > " + config->folders[0].items[1].name,
          "the way there from where the search began");
    Check(tbf::search::Find(*config, L"create", first, 10).empty() && tbf::search::Find(*config, L"create", second, 10).empty(),
          "the folders on the taskbar are not in each other");
    Check(tbf::search::Find(*config, L"o", first, 1).size() == 1, "no more than asked for");
    Check(tbf::search::Find(*config, L"o", {}, 9).empty(), "nowhere, nothing");
}

void Speaking() {
    using namespace tbf;
    words::Use(L"en");
    Check(std::wstring(words::Say(L"Open")) == L"Open" && !words::RightToLeft(), "English is as written");
    Check(words::Count(L"{0} item|{0} items", 1) == L"1 item" && words::Count(L"{0} item|{0} items", 0) == L"0 items", "one, and the rest");
    Check(words::Say(L"Moved to place {0} of {1}", {L"2", L"9"}) == L"Moved to place 2 of 9", "with numbers filled in");
    words::Use(L"ar-SA");
    Check(words::RightToLeft() && std::wstring(words::Language()) == L"ar", "Arabic, from any country");
    Check(std::wstring(words::Say(L"Open")) == L"\x0641\x062A\x062D", "in Arabic");
    Check(std::wstring(words::Say(L"No such text")) == L"No such text", "what has no translation is said in English");
    const int numbers[] = {0, 1, 2, 3, 10, 11, 99, 100, 102, 103, 111}, forms[] = {0, 1, 2, 3, 3, 4, 4, 5, 5, 3, 4};
    for (int i = 0; i < 11; ++i) Check(words::FormOf(numbers[i]) == forms[i], "the six Arabic forms");
    Check(words::IsOf(L"ar-SA") && !words::IsOf(L"en-US") && std::wstring(words::Dates()) == L"ar-EG", "whose dates");

    // Each file says for itself what is particular to its language (tests\languages).
    const auto counts = [](int number) { return words::Count(L"{0} item|{0} items", number); };
    words::Use(L"he-IL");
    Check(words::RightToLeft() && std::wstring(words::Language()) == L"he", "another from right to left");
    Check(std::wstring(words::Say(L"Undo")) == L"Undo", "what is not translated yet is said in English");
    Check(counts(1) == L"\x05E4\x05E8\x05D9\x05D8 \x05D0\x05D7\x05D3" && counts(3).substr(0, 2) == L"3 ", "with its two forms");
    words::Use(L"ru");
    const int russian[] = {1, 2, 4, 5, 11, 12, 21, 22, 25, 111, 121}, kinds[] = {0, 1, 1, 2, 2, 2, 0, 1, 2, 2, 0};
    for (int i = 0; i < 11; ++i) Check(words::FormOf(russian[i]) == kinds[i], "Russian has three forms, and 21 is as 1");
    Check(!words::RightToLeft() && counts(21) == L"21 \x044D\x043B\x0435\x043C\x0435\x043D\x0442", "and from left to right");
    for (const wchar_t* place : {L"zh-Hant", L"zh-TW", L"zh-HK", L"ZH-hant-tw"}) {
        words::Use(place);
        Check(std::wstring(words::Language()) == L"zh-Hant" && words::FormOf(1) == 0 && counts(1).substr(0, 2) == L"1 ", "Chinese by its way of writing");
    }
    for (const wchar_t* place : {L"zh-CN", L"pt-PT", L"pt", L"en-GB", L"xx-Hant"}) {
        words::Use(place);
        Check(std::wstring(words::Language()) == L"en" && !words::Translated(), "not the other way of writing it");
    }
    words::Use(L"pt-br");
    Check(std::wstring(words::Say(L"Open")) == L"Abrir" && counts(0) == L"0 item" && words::IsOf(L"pt-BR") && !words::IsOf(L"pt-PT"), "one country's");
    words::Use(L"xx");
    Check(!words::RightToLeft() && std::wstring(words::Say(L"Open")) == L"Open", "a language there is none of is English");
    words::Use(L"en");
    Check(words::IsOf(L"en-GB") && !words::IsOf(L"fr-FR") && !words::IsOf(L"enq"), "English dates for who reads English");
}

void Files() {
    using namespace tbf;
    wchar_t temporary[MAX_PATH] = {};
    GetTempPathW(ARRAYSIZE(temporary), temporary);
    const std::wstring data = std::wstring(temporary) + L"tbf-unit-" + std::to_wstring(GetCurrentProcessId());
    Item folder;
    folder.live = L"C:\\Some\\Where";
    folder.most = 2;
    Check(live::Read(data, folder) == live::Known::Nothing && folder.items.empty(), "nothing is known at first");
    const std::wstring directory = live::DirectoryFor(data, folder.live), list = directory + L"\\list.tsv";
    CreateDirectoryW(data.c_str(), nullptr);
    CreateDirectoryW((data + L"\\live").c_str(), nullptr);
    CreateDirectoryW(directory.c_str(), nullptr);
    const auto write = [&list](const std::wstring& text) {
        const HANDLE file = CreateFileW(list.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
        DWORD written = 0;
        WriteFile(file, text.data(), static_cast<DWORD>(text.size() * 2), &written, nullptr);
        CloseHandle(file);
    };
    write(L"ok\t9\tC:\\Some\\Where\nf\tA file\tC:\\Some\\Where\\a.txt\tnow\ta.png\nd\tInside\tC:\\Some\\Where\\Inside\tTue\t\nbroken line\n");
    Check(live::Read(data, folder) == live::Known::Listed && folder.items.size() == 3, "two files, and the way to the whole of it");
    Check(folder.items[0].target == L"C:\\Some\\Where\\a.txt" && folder.items[0].note == L"now" && folder.items[0].icon == directory + L"\\a.png",
          "a file, its time and picture");
    Check(folder.items[1].isFolder && folder.items[1].live == L"C:\\Some\\Where\\Inside" && folder.items[1].most == 2, "a directory is a live folder too");
    Check(folder.items[2].target == L"C:\\Some\\Where" && folder.items[2].note == L"7 more", "and how many more there are");
    Check(folder.items[2].name == L"Open in File Explorer", "which opens in File Explorer");
    write(L"ok\t1\tC:\\Some\\Where\nm\tArke\t\t\t\nf\tA file\tC:\\Some\\Where\\a.txt\tnow\t\n");
    Check(live::Read(data, folder) == live::Known::Listed && folder.items.size() == 2 && folder.items[1].name == L"Open in Arke", "or in what Windows has in its place");
    Check(live::Read(data, folder, L"") == live::Known::Listed && folder.items[1].name == L"Open in File Explorer", "unless File Explorer has been chosen");
    Check(live::Read(data, folder, L"Files") == live::Known::Listed && folder.items[1].name == L"Open in Files", "or another");
    write(L"unreadable\t0\t\n");
    Check(live::Read(data, folder) == live::Known::Unreadable && folder.items.empty(), "one that cannot be read");
    for (const wchar_t* bad : {L"", L"ok", L"ok\t", L"\n\n\n"}) {
        write(bad);
        Check(live::Read(data, folder) != live::Known::Listed && folder.items.empty(), "a damaged list is no list");
    }
    DeleteFileW(list.c_str());
    RemoveDirectoryW(directory.c_str());
    RemoveDirectoryW((data + L"\\live").c_str());
    RemoveDirectoryW(data.c_str());
}

void Landings() {
    using namespace tbf;
    Limits limits = {1920, 1080, 1000, 0.40f, 0.50f};
    const Layout layout = LayoutFor(6, 4, limits);
    const auto folder = [](int i) { return i == 2; };
    const auto at = [&](int cell, float along) {
        const Box box = layout.Cell(cell, 0);
        return LandingAt(layout, box.left + metrics::kCellWidth * along, box.top + 20, 0, 0, folder);
    };
    Check(at(1, 0.2f).before == 1 && at(1, 0.8f).before == 2, "before or after the item it is over");
    Check(at(2, 0.5f).into == 2 && at(2, 0.1f).before == 2 && at(2, 0.9f).before == 3, "into a folder, or beside it");
    Check(at(5, 0.9f).before == 6, "after the last");
    const Box last = layout.Cell(5, 0);
    Check(LandingAt(layout, last.right + 100, last.top + 20, 0, 0, folder).before == 6, "past the last is the end");
    Check(LandingAt(layout, 100, -10, 0, 0, folder) == Landing(), "above the grid is nowhere");
    const Asking ask = AskingFor();
    Check(ask.open.right < ask.cancel.left && ask.check.bottom <= ask.open.top && ask.cancel.bottom < ask.height, "the question's parts are apart");
}

void ManyOpen() {
    using namespace tbf::apps;
    const std::vector<Window> windows = {{nullptr, L"C:\\a.exe", L""}, {nullptr, L"C:\\b.exe", L"Own.Name"}, {nullptr, L"C:\\c.exe", L"{guid}\\c.exe"}};
    const Running running(windows);
    const Identity asked[] = {{L"C:\\A.EXE", L""}, {L"C:\\b.exe", L""}, {L"C:\\b.exe", L"Other.Name"}, {L"", L"own.name"},
                              {L"C:\\c.exe", L"Other.Name"}, {L"C:\\d.exe", L""}, {L"", L""}};
    for (const Identity& identity : asked)
        Check(running.Has(identity) == (identity.Any() && !WindowsOf(identity, windows).empty()), "the quick way finds what the thorough one does");
}

}  // namespace

void FolderChecks() {
    Changes();
    SameEitherWay();
    Searching();
    Speaking();
    Files();
    Landings();
    ManyOpen();
}
