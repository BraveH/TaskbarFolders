#include "list.h"

#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <shobjidl.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <set>
#include <vector>

#include "../common/run.h"
#include "../common/util.h"
#include "../common/words.h"
#include "../shell/live.h"
#include "../shell/log.h"
#include "files.h"
#include "manager.h"
#include "patience.h"

using Microsoft::WRL::ComPtr;

namespace tbf::list {
namespace {

unsigned long long Number(DWORD high, DWORD low) {
    return static_cast<unsigned long long>(high) << 32 | low;
}

}  // namespace

std::wstring PathOf(const std::wstring& live) {
    if (_wcsnicmp(live.c_str(), L"shell:", 6) == 0) {
        ComPtr<IShellItem> item;
        PWSTR path = nullptr;
        if (FAILED(SHCreateItemFromParsingName(live.c_str(), nullptr, IID_PPV_ARGS(&item))) ||
            FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)))
            return L"";
        const std::wstring found = path;
        CoTaskMemFree(path);
        return found;
    }
    wchar_t path[2048] = {};
    const DWORD length = ExpandEnvironmentStringsW(live.c_str(), path, ARRAYSIZE(path));
    std::wstring found = length && length <= ARRAYSIZE(path) ? path : live;
    while (found.size() > 3 && found.back() == L'\\') found.pop_back();
    return found;
}

namespace {

// A download that is still under way has a name of its own until it is done.
bool Unfinished(const std::wstring& name) {
    for (const wchar_t* end : {L".crdownload", L".part", L".partial", L".download", L".opdownload", L".tmp"}) {
        const size_t length = wcslen(end);
        if (name.size() > length && _wcsicmp(name.c_str() + name.size() - length, end) == 0) return true;
    }
    return false;
}

}  // namespace

bool ReadDirectory(const std::wstring& path, std::vector<File>& files) {
    WIN32_FIND_DATAW data;
    const HANDLE find = FindFirstFileExW((path + (path.back() == L'\\' ? L"*" : L"\\*")).c_str(), FindExInfoBasic, &data,
                                         FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
    if (find == INVALID_HANDLE_VALUE) return GetLastError() == ERROR_FILE_NOT_FOUND;
    do {
        File file;
        file.name = data.cFileName;
        file.directory = (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        file.elsewhere = (data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0 &&
                         (data.dwReserved0 == IO_REPARSE_TAG_MOUNT_POINT || data.dwReserved0 == IO_REPARSE_TAG_SYMLINK);
        if ((data.dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) || file.name == L"." ||
            file.name == L".." || (!file.directory && Unfinished(file.name)))
            continue;
        file.path = path + (path.back() == L'\\' ? L"" : L"\\") + file.name;
        // The later of the two: what was unpacked or copied here keeps the time it was written elsewhere.
        file.when = (std::max)(Number(data.ftLastWriteTime.dwHighDateTime, data.ftLastWriteTime.dwLowDateTime),
                               Number(data.ftCreationTime.dwHighDateTime, data.ftCreationTime.dwLowDateTime));
        file.size = Number(data.nFileSizeHigh, data.nFileSizeLow);
        files.push_back(std::move(file));
    } while (FindNextFileW(find, &data));
    FindClose(find);
    return true;
}

// The user's own way of writing times, unless that is of another language than ours.
static const wchar_t* Locale() {
    static wchar_t name[LOCALE_NAME_MAX_LENGTH] = {};
    if (!name[0]) {
        if (!GetUserDefaultLocaleName(name, ARRAYSIZE(name)) || !words::IsOf(name))
            if (!ResolveLocaleName(words::Dates(), name, ARRAYSIZE(name)) || !name[0]) wcscpy_s(name, L"en-US");
    }
    return name;
}

// "now", the time today, the day this week, and then the date.
std::wstring When(unsigned long long when) {
    FILETIME now, local, file = {static_cast<DWORD>(when), static_cast<DWORD>(when >> 32)};
    GetSystemTimeAsFileTime(&now);
    const unsigned long long current = Number(now.dwHighDateTime, now.dwLowDateTime);
    constexpr unsigned long long kSecond = 10000000ull, kDay = 86400 * kSecond;
    if (when <= current && current - when < 120 * kSecond) return words::Say(L"now");
    SYSTEMTIME at = {}, today = {};
    if (!FileTimeToLocalFileTime(&file, &local) || !FileTimeToSystemTime(&local, &at)) return L"";
    GetLocalTime(&today);
    wchar_t text[64] = {};
    if (at.wYear == today.wYear && at.wMonth == today.wMonth && at.wDay == today.wDay)
        GetTimeFormatEx(Locale(), TIME_NOSECONDS, &at, nullptr, text, ARRAYSIZE(text));
    else
        GetDateFormatEx(Locale(), 0, &at,
                        when <= current && current - when < 6 * kDay ? L"ddd" : at.wYear == today.wYear ? L"d MMM" : L"MMM yyyy",
                        text, ARRAYSIZE(text), nullptr);
    return text;
}

std::wstring ShownName(const std::wstring& path, const std::wstring& name) {
    SHFILEINFOW info = {};
    if (SHGetFileInfoW(path.c_str(), 0, &info, sizeof(info), SHGFI_DISPLAYNAME) && info.szDisplayName[0])
        return info.szDisplayName;
    return name;
}

// The picture the shell has for a file.
bool SavePicture(IWICImagingFactory* wic, const std::wstring& path, int pixels, bool own, const std::wstring& to) {
    ComPtr<IShellItemImageFactory> item;
    HBITMAP bitmap = nullptr;
    HRESULT hr = SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&item));
    if (SUCCEEDED(hr)) hr = item->GetImage({pixels, pixels}, own ? SIIGBF_ICONONLY : SIIGBF_RESIZETOFIT, &bitmap);
    if (FAILED(hr)) return false;
    ComPtr<IWICBitmap> picture;
    hr = wic->CreateBitmapFromHBITMAP(bitmap, nullptr, WICBitmapUsePremultipliedAlpha, &picture);
    DeleteObject(bitmap);
    return SUCCEEDED(hr) && WritePicture(wic, picture.Get(), pixels, to);
}

// In the middle of a square, as a PNG.
bool WritePicture(IWICImagingFactory* wic, IWICBitmapSource* source, int pixels, const std::wstring& to) {
    ComPtr<IWICBitmapSource> picture;
    HRESULT hr = WICConvertBitmapSource(GUID_WICPixelFormat32bppPBGRA, source, &picture);
    UINT width = 0, height = 0;
    if (SUCCEEDED(hr)) hr = picture->GetSize(&width, &height);
    if (FAILED(hr) || !width || !height || width > 1024 || height > 1024) return false;
    std::vector<UINT32> from(static_cast<size_t>(width) * height);
    hr = picture->CopyPixels(nullptr, width * 4, static_cast<UINT>(from.size() * 4), reinterpret_cast<BYTE*>(from.data()));
    if (FAILED(hr)) return false;
    // A photograph can come with nothing where its transparency would be.
    if (std::none_of(from.begin(), from.end(), [](UINT32 pixel) { return pixel >> 24; }))
        for (UINT32& pixel : from) pixel |= 0xFF000000;
    const UINT side = (std::max)({width, height, static_cast<UINT>(pixels)});
    std::vector<UINT32> square(static_cast<size_t>(side) * side);
    for (UINT y = 0; y < height; ++y)
        std::copy_n(from.data() + static_cast<size_t>(y) * width, width,
                    square.data() + static_cast<size_t>(y + (side - height) / 2) * side + (side - width) / 2);

    const std::wstring partial = to + L"." + std::to_wstring(GetCurrentProcessId());
    {
        ComPtr<IWICBitmap> made;
        ComPtr<IWICStream> stream;
        ComPtr<IWICBitmapEncoder> encoder;
        ComPtr<IWICBitmapFrameEncode> frame;
        hr = wic->CreateBitmapFromMemory(side, side, GUID_WICPixelFormat32bppPBGRA, side * 4,
                                         static_cast<UINT>(square.size() * 4), reinterpret_cast<BYTE*>(square.data()), &made);
        if (SUCCEEDED(hr)) hr = wic->CreateStream(&stream);
        if (SUCCEEDED(hr)) hr = stream->InitializeFromFilename(partial.c_str(), GENERIC_WRITE);
        if (SUCCEEDED(hr)) hr = wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder);
        if (SUCCEEDED(hr)) hr = encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache);
        if (SUCCEEDED(hr)) hr = encoder->CreateNewFrame(&frame, nullptr);
        if (SUCCEEDED(hr)) hr = frame->Initialize(nullptr);
        if (SUCCEEDED(hr)) hr = frame->SetSize(side, side);
        WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
        if (SUCCEEDED(hr)) hr = frame->SetPixelFormat(&format);
        if (SUCCEEDED(hr)) hr = frame->WriteSource(made.Get(), nullptr);
        if (SUCCEEDED(hr)) hr = frame->Commit();
        if (SUCCEEDED(hr)) hr = encoder->Commit();
    }
    if (SUCCEEDED(hr) && MoveFileExW(partial.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING)) return true;
    DeleteFileW(partial.c_str());
    return false;
}

std::wstring PictureName(const File& file, int pixels) {
    unsigned long long hash = 1469598103934665603ull;
    const auto mix = [&hash](unsigned long long value) { hash = (hash ^ value) * 1099511628211ull; };
    for (const wchar_t c : file.path) mix(c);
    mix(file.when);
    mix(file.size);
    mix(static_cast<unsigned long long>(pixels));
    wchar_t name[24];
    swprintf_s(name, L"%016llx.png", hash);
    return name;
}

bool There(const std::wstring& path) {
    return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
}

void WriteList(const std::wstring& to, const wchar_t* state, size_t total, const std::wstring& about, const std::vector<File>& files,
               const std::wstring& manager) {
    std::wstring text = std::wstring(state) + L"\t" + std::to_wstring(total) + L"\t" + about + L"\n";
    if (!manager.empty()) text += L"m\t" + manager + L"\t\t\t\n";
    for (const File& file : files)
        text += std::wstring(file.directory ? L"d" : L"f") + L"\t" + file.shown + L"\t" + file.path + L"\t" + file.note +
                L"\t" + file.picture + L"\n";
    const std::wstring partial = to + L"." + std::to_wstring(GetCurrentProcessId());
    const HANDLE out = CreateFileW(partial.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (out == INVALID_HANDLE_VALUE) return;
    DWORD written = 0;
    const DWORD bytes = static_cast<DWORD>(text.size() * sizeof(wchar_t));
    const bool ok = WriteFile(out, text.data(), bytes, &written, nullptr) && written == bytes;
    CloseHandle(out);
    if (!ok || !MoveFileExW(partial.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING)) DeleteFileW(partial.c_str());
}

// What the list that is there says directories are opened with: its second line, as WriteList puts it.
std::wstring ManagerIn(const std::wstring& list) {
    const HANDLE in = CreateFileW(list.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (in == INVALID_HANDLE_VALUE) return std::wstring();
    std::wstring text(2048, L'\0');
    DWORD read = 0;
    const bool ok = ReadFile(in, text.data(), static_cast<DWORD>(text.size() * sizeof(wchar_t)), &read, nullptr) != FALSE;
    CloseHandle(in);
    text.resize(ok ? read / sizeof(wchar_t) : 0);
    const size_t line = text.find(L"\nm\t"), from = line + 3, to = line == std::wstring::npos ? line : text.find(L'\t', from);
    return to != std::wstring::npos && line == text.find(L'\n') ? text.substr(from, to - from) : std::wstring();
}

bool Tell(const Request& request, LPARAM what) {
    DWORD_PTR wanted = 0;
    return SendMessageTimeoutW(request.panel, run::kListMessage, request.token, what, SMTO_ABORTIFHUNG, 2000, &wanted) && wanted;
}

namespace {

// Everything in a directory of ours that `wanted` turns down.
template <class Wanted>
void Clear(const std::wstring& directory, Wanted wanted) {
    WIN32_FIND_DATAW data;
    const HANDLE find = FindFirstFileW((directory + L"\\*").c_str(), &data);
    if (find == INVALID_HANDLE_VALUE) return;
    do {
        if (!(data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && !wanted(data)) DeleteFileW((directory + L"\\" + data.cFileName).c_str());
    } while (FindNextFileW(find, &data));
    FindClose(find);
}

// The lists of folders nobody has opened for two months.
void ForgetOld(const std::wstring& live) {
    FILETIME now;
    GetSystemTimeAsFileTime(&now);
    const unsigned long long old = Number(now.dwHighDateTime, now.dwLowDateTime) - 60ull * 86400 * 10000000;
    WIN32_FIND_DATAW data;
    const HANDLE find = FindFirstFileW((live + L"\\*").c_str(), &data);
    if (find == INVALID_HANDLE_VALUE) return;
    do {
        const std::wstring name = data.cFileName, path = live + L"\\" + name;
        WIN32_FILE_ATTRIBUTE_DATA list = {};
        if (name.size() != 16 || !(data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
        if (GetFileAttributesExW((path + L"\\" + live::kListFile).c_str(), GetFileExInfoStandard, &list) &&
            Number(list.ftLastWriteTime.dwHighDateTime, list.ftLastWriteTime.dwLowDateTime) > old)
            continue;
        Clear(path, [](const WIN32_FIND_DATAW&) { return false; });
        RemoveDirectoryW(path.c_str());
    } while (FindNextFileW(find, &data));
    FindClose(find);
}

}  // namespace

bool Make(const Request& request) {
    patience::Watch(30000);  // a picture that takes longer is done without, with those that would come after it
    const std::wstring path = PathOf(request.live);
    const std::wstring directory = live::DirectoryFor(request.data, request.live), list = directory + L"\\" + live::kListFile;
    CreateDirectoryW((request.data + L"\\live").c_str(), nullptr);
    CreateDirectoryW(directory.c_str(), nullptr);
    if (request.finds) {
        Find(request, path, directory);
        return true;
    }
    std::vector<File> files;
    const bool readable = !path.empty() && ReadDirectory(path, files);
    if (!readable) {
        Log(L"list: %s cannot be read (%lu)", request.live.c_str(), GetLastError());
        WriteList(list, L"unreadable", 0, path, {});
        Tell(request);
        return false;
    }
    const size_t total = files.size(), count = (std::min)(files.size(), static_cast<size_t>(request.most));
    std::partial_sort(files.begin(), files.begin() + count, files.end(), [&request](const File& a, const File& b) {
        if (request.byName) return StrCmpLogicalW(a.name.c_str(), b.name.c_str()) < 0;
        return a.when != b.when ? a.when > b.when : StrCmpLogicalW(a.name.c_str(), b.name.c_str()) < 0;
    });
    files.resize(count);
    std::set<std::wstring> kept = {live::kListFile, live::kFoundFile, live::kOwnPicture};
    std::vector<std::wstring> pictures;
    for (File& file : files) {
        file.shown = ShownName(file.path, file.name);
        file.note = When(file.when);
        pictures.push_back(PictureName(file, request.pixels));
        kept.insert(pictures.back());
        if (There(directory + L"\\" + pictures.back())) file.picture = pictures.back();
    }
    // As it was last time: asking Windows takes some 25 ms, and the panel is waiting for what is in the directory.
    std::wstring manager = ManagerIn(list);
    WriteList(list, L"ok", total, path, files, manager);
    if (!Tell(request)) return true;
    const std::wstring asked = manager::OfWindows(path);
    const bool other = asked != manager;
    manager = asked;

    ComPtr<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic)))) return true;
    const bool bare = !There(directory + L"\\" + live::kOwnPicture);
    bool fresh = bare || other;
    if (bare) SavePicture(wic.Get(), path, 96, true, directory + L"\\" + live::kOwnPicture);
    // Shown as they come, a few at a time: a film's picture can take a while.
    ULONGLONG told = GetTickCount64();
    for (size_t i = 0; i < files.size(); ++i) {
        patience::Beat();
        if (!files[i].picture.empty()) continue;
        if (SavePicture(wic.Get(), files[i].path, request.pixels, files[i].directory, directory + L"\\" + pictures[i])) {
            files[i].picture = pictures[i];
            fresh = true;
        }
        if (fresh && GetTickCount64() - told > 250) {
            WriteList(list, L"ok", total, path, files, manager);
            if (!Tell(request)) return true;
            told = GetTickCount64();
            fresh = false;
        }
    }
    if (fresh) {
        WriteList(list, L"ok", total, path, files, manager);
        Tell(request);
    }
    // Not those a search has only just made.
    FILETIME now;
    GetSystemTimeAsFileTime(&now);
    const unsigned long long lately = Number(now.dwHighDateTime, now.dwLowDateTime) - 600ull * 10000000;
    Clear(directory, [&](const WIN32_FIND_DATAW& data) {
        return kept.count(data.cFileName) != 0 || Number(data.ftLastWriteTime.dwHighDateTime, data.ftLastWriteTime.dwLowDateTime) > lately;
    });
    ForgetOld(request.data + L"\\live");
    return true;
}

}  // namespace tbf::list
