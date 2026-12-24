#include "entries.h"

#include <propsys.h>
#include <propvarutil.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <shobjidl.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <vector>

#include "../common/product.h"
#include "../common/words.h"
#include "destinations.h"
#include "files.h"
#include "jump.h"

using Microsoft::WRL::ComPtr;
using tbf::words::Say;

namespace tbf::entries {
namespace {

constexpr size_t kMost = 10;  // in one part, as on the Dock
constexpr size_t kLargest = 8 << 20;
constexpr PROPERTYKEY kTitle = {{0xF29F85E0, 0x4FF9, 0x1068, {0xAB, 0x91, 0x08, 0x00, 0x2B, 0x27, 0xB3, 0xD9}}, 2};
constexpr PROPERTYKEY kSeparator = {{0x9F4C2855, 0x9F79, 0x4B39, {0xA8, 0xD0, 0xE1, 0xD4, 0x2D, 0xE1, 0xD5, 0xF3}}, 6};

struct Entry {
    std::wstring name, picture, target, args, workingDir;
};
struct Section {
    std::wstring title;
    std::vector<Entry> entries;
};

std::wstring Whole(const std::wstring& name) {  // a text that is kept in a program's file
    if (name.empty() || name[0] != L'@') return name;
    wchar_t text[512] = {};
    return SUCCEEDED(SHLoadIndirectString(name.c_str(), text, ARRAYSIZE(text), nullptr)) ? text : L"";
}

std::wstring Leaf(const std::wstring& path) {
    const size_t slash = path.find_last_of(L'\\', path.size() - 2);
    return slash == std::wstring::npos ? path : path.substr(slash + 1);
}

// What was noted, as something that can be opened: one of Windows' own folders is noted by its number. Else nothing.
std::wstring Openable(const std::wstring& noted) {
    constexpr wchar_t kKnown[] = L"knownfolder:";
    const size_t length = ARRAYSIZE(kKnown) - 1;
    if (_wcsnicmp(noted.c_str(), kKnown, length) == 0) {
        KNOWNFOLDERID id;
        PWSTR path = nullptr;
        std::wstring found;
        if (SUCCEEDED(CLSIDFromString(noted.c_str() + length, &id)) && SUCCEEDED(SHGetKnownFolderPath(id, KF_FLAG_DONT_VERIFY, nullptr, &path))) found = path;
        CoTaskMemFree(path);
        return found;
    }
    const bool file = noted.size() > 2 && (noted[1] == L':' || (noted[0] == L'\\' && noted[1] == L'\\'));
    return file ? noted : std::wstring();
}

// Whether a file has gone. One on a drive that may have to wake up, or in another computer, is not asked for.
bool Gone(const std::wstring& path) {
    if (path.size() < 3 || path[1] != L':') return false;
    const wchar_t root[] = {path[0], L':', L'\\', 0};
    return GetDriveTypeW(root) == DRIVE_FIXED && !list::There(path);
}

destinations::Bytes Contents(IStream* stream) {
    destinations::Bytes bytes;
    STATSTG about = {};
    if (!stream || FAILED(stream->Stat(&about, STATFLAG_NONAME)) || about.cbSize.QuadPart > kLargest) return bytes;
    bytes.resize(static_cast<size_t>(about.cbSize.QuadPart));
    ULONG read = 0;
    if (FAILED(stream->Read(bytes.data(), static_cast<ULONG>(bytes.size()), &read))) read = 0;
    bytes.resize(read);
    return bytes;
}

class Reader {
public:
    explicit Reader(const Request& request) : request_(request), directory_(request.data + L"\\entries") {
        CreateDirectoryW(directory_.c_str(), nullptr);
        CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic_));
    }

    std::vector<Section> Read(const jump::Known& program) {
        program_ = program;
        const std::wstring name = destinations::FileName(program.appId);
        std::vector<Section> tasks, own, all;
        bool listed = false, recent = false, frequent = false;
        PWSTR folder = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Recent, 0, nullptr, &folder))) {
            const std::wstring recents = folder;
            ComPtr<IStream> file;
            if (SUCCEEDED(SHCreateStreamOnFileEx((recents + L"\\CustomDestinations\\" + name + L".customDestinations-ms").c_str(),
                                                 STGM_READ | STGM_SHARE_DENY_NONE, 0, FALSE, nullptr, &file))) {
                const destinations::Bytes bytes = Contents(file.Get());
                for (const destinations::Part& part : destinations::Parts(bytes)) {
                    using Kind = destinations::Part::Kind;
                    listed = true;
                    if (part.kind == Kind::Recent) recent = true;
                    else if (part.kind == Kind::Frequent) frequent = true;
                    else if (Section section = Links(bytes, part); !section.entries.empty())
                        (part.kind == Kind::Tasks ? tasks : own).push_back(std::move(section));
                }
            }
            all = std::move(tasks);
            all.insert(all.end(), own.begin(), own.end());
            Section pinned = {Say(L"Pinned"), {}};
            for (const std::wstring& noted : PinnedIn(recents + L"\\AutomaticDestinations\\" + name + L".automaticDestinations-ms"))
                if (const std::wstring path = Openable(noted); pinned.entries.size() < kMost && !path.empty() && !Gone(path))
                    pinned.entries.push_back(File(path));
            if (!pinned.entries.empty()) all.push_back(std::move(pinned));
        }
        CoTaskMemFree(folder);
        // A program without a list of its own has its latest files in it; one with a list has them if it asked.
        if (recent || !listed) Lately(ADLT_RECENT, Say(L"Recent"), all);
        if (frequent) Lately(ADLT_FREQUENT, Say(L"Frequent"), all);
        Sweep();
        return all;
    }

private:
    std::wstring NameFor(const std::wstring& what) const {
        unsigned long long hash = 1469598103934665603ull;
        for (const wchar_t c : what) hash = (hash ^ c) * 1099511628211ull;
        wchar_t name[20] = {};
        swprintf_s(name, L"%016llx", hash);
        return directory_ + L"\\" + name;
    }

    Section Links(const destinations::Bytes& bytes, const destinations::Part& part) {
        Section section = {part.kind == destinations::Part::Kind::Tasks ? Say(L"Tasks") : Whole(part.name), {}};
        for (const auto& [from, to] : part.links) {
            if (section.entries.size() >= kMost) break;
            const ComPtr<IStream> stream{SHCreateMemStream(bytes.data() + from, static_cast<UINT>(to - from))};
            ComPtr<IShellLinkW> link;
            Entry entry;
            if (SUCCEEDED(OleLoadFromStream(stream.Get(), IID_PPV_ARGS(&link))) && Link(link.Get(), entry)) section.entries.push_back(std::move(entry));
        }
        return section;
    }

    // One that the program has made. It is kept as a file, which starts all that it stands for: also what has no path.
    bool Link(IShellLinkW* link, Entry& entry) {
        wchar_t path[MAX_PATH * 4] = {}, arguments[4096] = {}, icon[MAX_PATH * 2] = {};
        link->GetPath(path, ARRAYSIZE(path), nullptr, SLGP_RAWPATH);
        link->GetArguments(arguments, ARRAYSIZE(arguments));
        wchar_t whole[MAX_PATH * 4] = {};
        if (!ExpandEnvironmentStringsW(path, whole, ARRAYSIZE(whole))) whole[0] = 0;
        if (whole[0] && Gone(whole)) return false;
        ComPtr<IPropertyStore> store;
        PROPVARIANT value;
        PropVariantInit(&value);
        if (SUCCEEDED(link->QueryInterface(IID_PPV_ARGS(&store)))) {
            const bool line = SUCCEEDED(store->GetValue(kSeparator, &value)) && value.vt == VT_BOOL && value.boolVal;
            PropVariantClear(&value);
            if (line) return false;
            if (SUCCEEDED(store->GetValue(kTitle, &value)) && value.vt == VT_LPWSTR && value.pwszVal) entry.name = Whole(value.pwszVal);
            PropVariantClear(&value);
        }
        if (entry.name.empty() && whole[0]) entry.name = list::ShownName(whole, Leaf(whole));
        if (entry.name.empty()) return false;
        int index = 0;
        if (link->GetIconLocation(icon, ARRAYSIZE(icon), &index) == S_OK && icon[0]) entry.picture = Icon(icon, index);
        else if (whole[0]) entry.picture = PictureOf(whole);
        const std::wstring file = NameFor(program_.appId + L"\n" + entry.name + L"\n" + whole + L"\n" + arguments) + L".lnk";
        ComPtr<IPersistFile> persist;
        if (FAILED(link->QueryInterface(IID_PPV_ARGS(&persist))) || FAILED(persist->Save(file.c_str(), FALSE))) return false;
        entry.target = file;
        return true;
    }

    // One of its files, which it is started with again.
    Entry File(const std::wstring& path) {
        Entry entry;
        entry.name = list::ShownName(path, Leaf(path));
        entry.picture = PictureOf(path);
        const DWORD attributes = Gone(path) ? INVALID_FILE_ATTRIBUTES : GetFileAttributesW(path.c_str());
        if (program_.exe.empty() || (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY))) {
            entry.target = path;
        } else {
            entry.target = program_.exe;
            entry.args = L"\"" + path + L"\"";
        }
        return entry;
    }

    std::vector<std::wstring> PinnedIn(const std::wstring& path) {
        ComPtr<IStorage> storage;
        ComPtr<IStream> stream;
        if (FAILED(StgOpenStorageEx(path.c_str(), STGM_READ | STGM_TRANSACTED | STGM_SHARE_DENY_NONE, STGFMT_DOCFILE, 0, nullptr, nullptr, IID_PPV_ARGS(&storage))) ||
            FAILED(storage->OpenStream(L"DestList", nullptr, STGM_READ | STGM_SHARE_EXCLUSIVE, 0, &stream)))
            return {};
        return destinations::Pinned(Contents(stream.Get()));
    }

    void Lately(APPDOCLISTTYPE which, const wchar_t* title, std::vector<Section>& all) {
        ComPtr<IApplicationDocumentLists> lists;
        ComPtr<IObjectArray> found;
        UINT count = 0;
        Section section = {title, {}};
        if (FAILED(CoCreateInstance(CLSID_ApplicationDocumentLists, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&lists))) ||
            FAILED(lists->SetAppID(program_.appId.c_str())) || FAILED(lists->GetList(which, kMost, IID_PPV_ARGS(&found))) ||
            FAILED(found->GetCount(&count)))
            return;
        for (UINT i = 0; i < count && section.entries.size() < kMost; ++i) {
            ComPtr<IShellItem> item;
            ComPtr<IShellLinkW> link;
            if (SUCCEEDED(found->GetAt(i, IID_PPV_ARGS(&item)))) {
                PWSTR path = nullptr;
                if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)) && !Gone(path)) section.entries.push_back(File(path));
                CoTaskMemFree(path);
            } else if (Entry entry; SUCCEEDED(found->GetAt(i, IID_PPV_ARGS(&link))) && Link(link.Get(), entry)) {
                section.entries.push_back(std::move(entry));
            }
        }
        if (!section.entries.empty()) all.push_back(std::move(section));
    }

    std::wstring PictureOf(const std::wstring& path) {
        const std::wstring to = NameFor(path + L"\n" + std::to_wstring(request_.pixels)) + L".png";
        return list::There(to) || (wic_ && list::SavePicture(wic_.Get(), path, request_.pixels, true, to)) ? to : std::wstring();
    }

    std::wstring Icon(const wchar_t* location, int index) {
        wchar_t file[MAX_PATH * 2] = {};
        if (!ExpandEnvironmentStringsW(location, file, ARRAYSIZE(file))) return L"";
        const std::wstring to = NameFor(std::wstring(file) + L"\n" + std::to_wstring(index) + L"\n" + std::to_wstring(request_.pixels)) + L".png";
        if (list::There(to)) return to;
        HICON icon = nullptr;
        if (!wic_ || SHDefExtractIconW(file, index, 0, &icon, nullptr, static_cast<UINT>(request_.pixels)) != S_OK || !icon) return L"";
        ComPtr<IWICBitmap> bitmap;
        const HRESULT hr = wic_->CreateBitmapFromHICON(icon, &bitmap);
        DestroyIcon(icon);
        return SUCCEEDED(hr) && list::WritePicture(wic_.Get(), bitmap.Get(), request_.pixels, to) ? to : std::wstring();
    }

    // What has not been asked for in a while.
    void Sweep() {
        WIN32_FIND_DATAW data;
        const HANDLE find = FindFirstFileW((directory_ + L"\\*").c_str(), &data);
        if (find == INVALID_HANDLE_VALUE) return;
        FILETIME now;
        GetSystemTimeAsFileTime(&now);
        const auto number = [](const FILETIME& time) { return static_cast<ULONGLONG>(time.dwHighDateTime) << 32 | time.dwLowDateTime; };
        constexpr ULONGLONG kWeek = 7ull * 86400 * 10000000;
        do {
            const bool ours = PathMatchSpecW(data.cFileName, L"*.png;*.lnk") != FALSE;
            if (ours && number(data.ftLastWriteTime) + kWeek < number(now)) DeleteFileW((directory_ + L"\\" + data.cFileName).c_str());
        } while (FindNextFileW(find, &data));
        FindClose(find);
    }

    const Request& request_;
    std::wstring directory_;
    jump::Known program_;
    ComPtr<IWICImagingFactory> wic_;
};

std::wstring Plain(std::wstring text) {  // for a line with tabs in it
    std::replace_if(text.begin(), text.end(), [](wchar_t c) { return c < L' '; }, L' ');
    return text;
}

}  // namespace

void Tell(const Request& request) {
    jump::Request asked;
    asked.data = request.data;
    asked.panel = request.panel;
    asked.target = request.target;
    asked.args = request.args;
    asked.workingDir = request.workingDir;
    const jump::Known program = jump::Identified(asked);
    if (program.appId.empty()) return;
    const std::vector<Section> sections = Reader(request).Read(program);
    if (sections.empty()) return;

    std::vector<unsigned char> message(sizeof(request.token));
    memcpy(message.data(), &request.token, sizeof(request.token));
    std::wstring text;
    for (const Section& section : sections) {
        text += Plain(section.title) + L"\n";
        for (const Entry& entry : section.entries)
            text += Plain(entry.name) + L"\t" + entry.picture + L"\t" + Plain(entry.target) + L"\t" + Plain(entry.args) + L"\t" + Plain(entry.workingDir) + L"\n";
    }
    text.pop_back();
    const auto* const from = reinterpret_cast<const unsigned char*>(text.data());
    message.insert(message.end(), from, from + text.size() * sizeof(wchar_t));
    if (message.size() > kMostEntriesBytes) return;
    COPYDATASTRUCT data = {kEntriesFound, static_cast<DWORD>(message.size()), message.data()};
    DWORD_PTR taken = 0;
    SendMessageTimeoutW(request.panel, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&data), SMTO_ABORTIFHUNG, 3000, &taken);
}

}  // namespace tbf::entries
