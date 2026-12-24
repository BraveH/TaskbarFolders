// Looking for files by name, in a directory and in all those inside it: TbfOpen.exe --find (common\run.h).
// All of them are looked at, however many: the first are shown as they are found, and one of these goes on for
// as long as the panel is looking for something there. It keeps the names, so that another letter is answered
// from memory and not from the disk.
#include <shlobj.h>
#include <shlwapi.h>
#include <wrl/client.h>

#include <algorithm>
#include <condition_variable>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <thread>

#include "../common/product.h"
#include "../common/run.h"
#include "../common/words.h"
#include "../shell/live.h"
#include "../shell/log.h"
#include "../shell/search.h"
#include "files.h"
#include "patience.h"

using Microsoft::WRL::ComPtr;

namespace tbf::list {
namespace {

constexpr int kReaders = 6;             // directories read at a time: a disk is quicker to answer several at once
constexpr size_t kMostKept = 3000000;   // names, some 300 MB of them
constexpr ULONGLONG kShowEveryMs = 300;

struct Entry {
    std::wstring name;
    std::shared_ptr<const std::wstring> in;  // the directory, from the one looked through: "Work\2024", or empty
    bool directory = false;
    unsigned long long when = 0, size = 0;
};

// The names, as they are read by a few threads.
class Tree {
public:
    Tree(std::wstring root) : root_(std::move(root)), waiting_{std::make_shared<const std::wstring>()} {}

    std::wstring PathOf(const std::wstring& in) const {
        return in.empty() ? root_ : root_ + (root_.back() == L'\\' ? L"" : L"\\") + in;
    }
    void Read() {
        for (std::unique_lock lock(guard_);;) {
            more_.wait(lock, [this] { return !waiting_.empty() || !busy_; });
            if (waiting_.empty()) return;
            const auto in = std::move(waiting_.front());
            waiting_.pop_front();
            ++busy_;
            lock.unlock();
            std::vector<File> files;
            ReadDirectory(PathOf(*in), files);  // one that cannot be read has nothing to find
            lock.lock();
            --busy_;
            for (File& file : files) {
                if (file.directory && !file.elsewhere && count_ < kMostKept)
                    waiting_.push_back(std::make_shared<const std::wstring>(in->empty() ? file.name : *in + L"\\" + file.name));
                fresh_.push_back({std::move(file.name), in, file.directory, file.when, file.size});
            }
            count_ += files.size();
            more_.notify_all();
        }
    }
    // Moves what has been read since to `entries`. True once that is all there is.
    bool Take(std::vector<Entry>& entries) {
        const std::lock_guard lock(guard_);
        entries.insert(entries.end(), std::make_move_iterator(fresh_.begin()), std::make_move_iterator(fresh_.end()));
        fresh_.clear();
        return waiting_.empty() && !busy_;
    }

private:
    const std::wstring root_;
    std::mutex guard_;
    std::condition_variable more_;
    std::deque<std::shared_ptr<const std::wstring>> waiting_;  // directories
    int busy_ = 0;                                             // being read
    size_t count_ = 0;
    std::vector<Entry> fresh_;
};

// Hears from the panel what is typed next, while the rest of this is busy: a window on a thread of its own.
class Ear {
public:
    Ear() : heard_(CreateEventW(nullptr, FALSE, FALSE, nullptr)) {
        const HANDLE ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        std::thread([this, ready] {
            WNDCLASSEXW type = {sizeof(type)};
            type.lpfnWndProc = Handle;
            type.hInstance = GetModuleHandleW(nullptr);
            type.lpszClassName = L"TaskbarFolders.Find";
            RegisterClassExW(&type);
            window_ = CreateWindowExW(0, type.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, type.hInstance, nullptr);
            if (window_) SetWindowLongPtrW(window_, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
            SetEvent(ready);
            for (MSG message; GetMessageW(&message, nullptr, 0, 0) > 0;) DispatchMessageW(&message);
        }).detach();
        WaitForSingleObject(ready, 5000);
    }
    HWND Window() const { return window_; }
    HANDLE Heard() const { return heard_; }  // set by it, and by whoever else wants to be looked at
    // True if something else has been typed, which `typed` then is.
    bool Changed(std::wstring& typed) {
        const std::lock_guard lock(guard_);
        if (!fresh_) return false;
        fresh_ = false;
        typed = text_;
        return true;
    }

private:
    static LRESULT CALLBACK Handle(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
        auto* const ear = reinterpret_cast<Ear*>(GetWindowLongPtrW(window, GWLP_USERDATA));
        if (message != WM_COPYDATA || !ear) return DefWindowProcW(window, message, wParam, lParam);
        const auto* const data = reinterpret_cast<const COPYDATASTRUCT*>(lParam);
        if (!data || data->dwData != kFindRequest || data->cbData > 400 || data->cbData % sizeof(wchar_t)) return FALSE;
        {
            const std::lock_guard lock(ear->guard_);
            ear->text_.assign(static_cast<const wchar_t*>(data->lpData), data->cbData / sizeof(wchar_t));
            ear->fresh_ = true;
        }
        SetEvent(ear->heard_);
        return TRUE;
    }

    HWND window_ = nullptr;
    const HANDLE heard_;
    std::mutex guard_;
    std::wstring text_;
    bool fresh_ = false;
};

// Makes the pictures of what is shown, on a thread of its own: a film's can take a while, and the next letter
// does not wait for it.
class Pictures {
public:
    Pictures(std::wstring directory, int pixels, HANDLE made) : directory_(std::move(directory)), pixels_(pixels), made_(made) {
        std::thread([this] { Work(); }).detach();
    }
    void Want(const std::vector<File>& files) {
        const std::lock_guard lock(guard_);
        wanted_.clear();
        for (const File& file : files)
            if (file.picture.empty() && !tried_.count(PictureName(file, pixels_))) wanted_.push_back(file);
        more_.notify_all();
    }
    // Gives the files those that have been made. True if there were any.
    bool Give(std::vector<File>& files) {
        const std::lock_guard lock(guard_);
        bool any = false;
        for (File& file : files) {
            if (!file.picture.empty()) continue;
            const auto at = tried_.find(PictureName(file, pixels_));
            if (at != tried_.end() && at->second) file.picture = at->first, any = true;
        }
        return any;
    }

private:
    void Work() {
        if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE))) return;
        ComPtr<IWICImagingFactory> wic;
        if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic)))) return;
        for (std::unique_lock lock(guard_);;) {
            more_.wait(lock, [this] { return !wanted_.empty(); });
            const File file = std::move(wanted_.front());
            wanted_.pop_front();
            lock.unlock();
            const std::wstring name = PictureName(file, pixels_);
            const bool saved = SavePicture(wic.Get(), file.path, pixels_, file.directory, directory_ + L"\\" + name);
            lock.lock();
            tried_[name] = saved;
            if (saved) SetEvent(made_);
        }
    }

    const std::wstring directory_;
    const int pixels_;
    const HANDLE made_;
    std::mutex guard_;
    std::condition_variable more_;
    std::deque<File> wanted_;
    std::map<std::wstring, bool> tried_;
};

}  // namespace

void Find(const Request& request, const std::wstring& path, const std::wstring& directory) {
    if (path.empty()) {
        WriteList(directory + L"\\" + live::kFoundFile, L"unreadable", 0, request.find, {});
        Tell(request);
        return;
    }
    // These are left to the end of the process, as are their threads: one can be waiting for a disk.
    Tree& tree = *new Tree(path);
    Ear& ear = *new Ear;
    Pictures& pictures = *new Pictures(directory, request.pixels, ear.Heard());
    for (int i = 0; i < kReaders; ++i) std::thread([&tree] { tree.Read(); }).detach();
    if (!Tell(request, reinterpret_cast<LPARAM>(ear.Window()))) return;

    const wchar_t* const between = words::RightToLeft() ? L" \x2039 " : L" \x203A ";
    std::wstring typed = request.find;
    std::vector<Entry> entries;
    std::vector<std::pair<int, size_t>> fits;  // how well, and which
    std::vector<File> shown;
    std::map<std::wstring, std::wstring> names;  // by path, as File Explorer has them
    size_t looked = 0, shownOf = 0;
    bool complete = false, said = false, drawn = false;
    ULONGLONG told = 0, asked = GetTickCount64();
    const auto say = [&](bool more) {
        // Asked first: once something else is being looked for, that has this file.
        if (!Tell(request, 1)) return false;
        WriteList(directory + L"\\" + live::kFoundFile, more ? L"part" : L"ok", fits.size(), typed, shown);
        told = asked = GetTickCount64();
        drawn = false;
        return Tell(request);
    };
    for (;;) {
        patience::Beat();
        if (ear.Changed(typed)) {
            fits.clear();
            looked = shownOf = 0;
            said = false;
            told = 0;
        }
        const bool was = complete;
        complete = tree.Take(entries);
        if (complete && !was) Log(L"find: %zu names in %s", entries.size(), request.live.c_str());
        // A part at a time, so that what is typed meanwhile is heard.
        const size_t until = (std::min)(entries.size(), looked + 20000);
        for (; looked < until; ++looked)
            if (const int fit = search::Fit(entries[looked].name, typed); fit >= 0) fits.push_back({fit, looked});
        const bool all = complete && looked == entries.size();
        const ULONGLONG now = GetTickCount64();

        if ((all && !said) || (fits.size() != shownOf && now - told > kShowEveryMs)) {
            const size_t count = (std::min)(fits.size(), static_cast<size_t>(request.most));
            std::partial_sort(fits.begin(), fits.begin() + count, fits.end(), [&entries](const auto& a, const auto& b) {
                if (a.first != b.first) return a.first < b.first;
                const Entry &one = entries[a.second], &other = entries[b.second];
                if (one.when != other.when) return one.when > other.when;
                const int order = StrCmpLogicalW(one.name.c_str(), other.name.c_str());
                return order ? order < 0 : a.second < b.second;
            });
            shown.clear();
            for (size_t i = 0; i < count; ++i) {
                const Entry& entry = entries[fits[i].second];
                File file;
                file.name = entry.name;
                file.path = tree.PathOf(entry.in->empty() ? entry.name : *entry.in + L"\\" + entry.name);
                file.directory = entry.directory;
                file.when = entry.when;
                file.size = entry.size;
                std::wstring& name = names[file.path];
                if (name.empty()) name = ShownName(file.path, file.name);
                file.shown = name;
                file.note = When(entry.when);
                if (!entry.in->empty()) {  // where it is says more than its time
                    file.note.clear();
                    for (const wchar_t c : *entry.in) {
                        if (c == L'\\') file.note += between;
                        else file.note += c;
                    }
                }
                if (const std::wstring picture = PictureName(file, request.pixels); There(directory + L"\\" + picture)) file.picture = picture;
                shown.push_back(std::move(file));
            }
            shownOf = fits.size();
            said = all;
            if (!say(!all)) return;
            pictures.Want(shown);
            continue;
        }
        drawn = pictures.Give(shown) || drawn;
        if (drawn && now - told > kShowEveryMs) {
            if (!say(!all)) return;
            continue;
        }
        if (now - asked > 1000) {
            if (!Tell(request, 1)) return;
            asked = now;
        }
        if (looked < entries.size()) continue;
        WaitForSingleObject(ear.Heard(), drawn ? 100 : complete ? 1000 : 40);
    }
}

}  // namespace tbf::list
