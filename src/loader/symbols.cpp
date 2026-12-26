#include "symbols.h"

#include <windows.h>

#include <dbghelp.h>
#include <shlobj.h>
#include <strsafe.h>
#include <winhttp.h>

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "../common/util.h"

#pragma comment(lib, "dbghelp.lib")
#pragma comment(lib, "winhttp.lib")

namespace tbf::symbols {
namespace {

constexpr wchar_t kServer[] = L"https://msdl.microsoft.com/download/symbols";
constexpr DWORD kLargest = 64u << 20;  // of the DLL and of its symbol file

bool ReadWhole(const std::wstring& path, std::vector<BYTE>& out) {
    const Handle file(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr,
                                  OPEN_EXISTING, 0, nullptr));
    LARGE_INTEGER size = {};
    if (!file || !GetFileSizeEx(file.Get(), &size) || size.QuadPart <= 0 || size.QuadPart > kLargest) return false;
    out.resize(static_cast<size_t>(size.QuadPart));
    DWORD read = 0;
    return ReadFile(file.Get(), out.data(), static_cast<DWORD>(out.size()), &read, nullptr) && read == out.size();
}

// A DLL as a file: its headers, and where an address in the loaded image lies in the file.
struct Image {
    std::vector<BYTE> bytes;
    const IMAGE_NT_HEADERS64* headers = nullptr;

    bool Read(const std::wstring& path) {
        if (!ReadWhole(path, bytes) || bytes.size() < sizeof(IMAGE_DOS_HEADER)) return false;
        const auto dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(bytes.data());
        if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew < 0 ||
            dos->e_lfanew + sizeof(IMAGE_NT_HEADERS64) > bytes.size())
            return false;
        headers = reinterpret_cast<const IMAGE_NT_HEADERS64*>(bytes.data() + dos->e_lfanew);
        return headers->Signature == IMAGE_NT_SIGNATURE && headers->FileHeader.Machine == IMAGE_FILE_MACHINE_AMD64;
    }

    const BYTE* At(DWORD address, DWORD length) const {
        const IMAGE_SECTION_HEADER* section = IMAGE_FIRST_SECTION(headers);
        for (WORD i = 0; i < headers->FileHeader.NumberOfSections; ++i, ++section) {
            if (reinterpret_cast<const BYTE*>(section + 1) > bytes.data() + bytes.size()) break;
            const DWORD into = address - section->VirtualAddress;
            if (address < section->VirtualAddress || into >= section->SizeOfRawData ||
                section->SizeOfRawData - into < length)
                continue;
            const size_t offset = static_cast<size_t>(section->PointerToRawData) + into;
            return offset + length <= bytes.size() ? bytes.data() + offset : nullptr;
        }
        return nullptr;
    }
};

// The name the symbol server files this DLL's symbols under: its GUID and age.
bool PdbKey(const Image& image, std::wstring& key) {
    const IMAGE_DATA_DIRECTORY& directory = image.headers->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_DEBUG];
    const DWORD count = directory.Size / sizeof(IMAGE_DEBUG_DIRECTORY);
    for (DWORD i = 0; i < count; ++i) {
        const auto entry = reinterpret_cast<const IMAGE_DEBUG_DIRECTORY*>(image.At(
            directory.VirtualAddress + i * sizeof(IMAGE_DEBUG_DIRECTORY), sizeof(IMAGE_DEBUG_DIRECTORY)));
        if (!entry || entry->Type != IMAGE_DEBUG_TYPE_CODEVIEW || entry->SizeOfData < 24 ||
            static_cast<size_t>(entry->PointerToRawData) + 24 > image.bytes.size())
            continue;
        const BYTE* record = image.bytes.data() + entry->PointerToRawData;
        if (memcmp(record, "RSDS", 4) != 0) continue;
        GUID id;
        DWORD age;
        memcpy(&id, record + 4, sizeof(id));
        memcpy(&age, record + 20, sizeof(age));
        wchar_t text[64];
        StringCchPrintfW(text, ARRAYSIZE(text), L"%08lX%04X%04X%02X%02X%02X%02X%02X%02X%02X%02X%X", id.Data1, id.Data2,
                         id.Data3, id.Data4[0], id.Data4[1], id.Data4[2], id.Data4[3], id.Data4[4], id.Data4[5],
                         id.Data4[6], id.Data4[7], age);
        key = text;
        return true;
    }
    return false;
}

struct Internet {
    HINTERNET handle = nullptr;
    ~Internet() {
        if (handle) WinHttpCloseHandle(handle);
    }
};

// What kept a request from being answered, for the log: whether a name filter, a firewall or a broken certificate is in the
// way cannot be told from outside. The server passes requests on to another, and either can be the one that is blocked.
std::wstring Reason(HINTERNET request, DWORD error, const wchar_t* host) {
    wchar_t url[2048] = {}, at[256] = {};
    DWORD size = sizeof(url);
    if (request && WinHttpQueryOption(request, WINHTTP_OPTION_URL, url, &size)) {
        URL_COMPONENTS parts = {sizeof(parts)};
        parts.lpszHostName = at;
        parts.dwHostNameLength = ARRAYSIZE(at);
        if (WinHttpCrackUrl(url, 0, 0, &parts) && at[0]) host = at;
    }
    const wchar_t* const what = error == ERROR_WINHTTP_NAME_NOT_RESOLVED ? L"no address is known for"
                                : error == ERROR_WINHTTP_CANNOT_CONNECT  ? L"no connection to"
                                : error == ERROR_WINHTTP_TIMEOUT         ? L"no answer in time from"
                                : error == ERROR_WINHTTP_SECURE_FAILURE  ? L"no secure connection to"
                                                                         : L"trouble with";
    return std::wstring(what) + L" " + host + L" (error " + std::to_wstring(error) + L")";
}

// Fetches `url` into `path`, whole or not at all.
bool Download(const std::wstring& url, const std::wstring& path, std::wstring& why, bool& worthRetrying) {
    URL_COMPONENTS parts = {sizeof(parts)};
    wchar_t host[256] = {}, rest[1024] = {};
    parts.lpszHostName = host;
    parts.dwHostNameLength = ARRAYSIZE(host);
    parts.lpszUrlPath = rest;
    parts.dwUrlPathLength = ARRAYSIZE(rest);
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &parts) || parts.nScheme != INTERNET_SCHEME_HTTPS)
        return why = L"the server address is not one", false;

    Internet session, connection, request;
    session.handle = WinHttpOpen(L"TaskbarFolders", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                                 WINHTTP_NO_PROXY_BYPASS, 0);
    if (session.handle) WinHttpSetTimeouts(session.handle, 15000, 15000, 30000, 60000);
    if (session.handle) connection.handle = WinHttpConnect(session.handle, host, parts.nPort, 0);
    if (connection.handle)
        request.handle = WinHttpOpenRequest(connection.handle, L"GET", rest, nullptr, WINHTTP_NO_REFERER,
                                            WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
    DWORD status = 0, size = sizeof(status);
    if (!request.handle ||
        !WinHttpSendRequest(request.handle, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(request.handle, nullptr) ||
        !WinHttpQueryHeaders(request.handle, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                             WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX))
        return worthRetrying = true, why = L"the symbol server could not be reached: " + Reason(request.handle, GetLastError(), host), false;
    if (status != 200) return why = L"the symbol server does not have this build's symbols", false;
    // How long it is to be, if the server says: a connection cut short can look like the end.
    DWORD promised = 0;
    size = sizeof(promised);
    if (!WinHttpQueryHeaders(request.handle, WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER,
                             WINHTTP_HEADER_NAME_BY_INDEX, &promised, &size, WINHTTP_NO_HEADER_INDEX))
        promised = 0;

    const std::wstring partial = path + L".partial";
    bool whole = false;
    {
        const Handle file(CreateFileW(partial.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr));
        if (!file) return why = L"the symbol file could not be written", false;
        std::vector<BYTE> buffer(1 << 16);
        DWORD total = 0;
        for (;;) {
            DWORD read = 0, written = 0;
            if (!WinHttpReadData(request.handle, buffer.data(), static_cast<DWORD>(buffer.size()), &read)) break;
            if (!read) {
                whole = total > 0 && (!promised || total == promised);
                break;
            }
            if ((total += read) > kLargest || !WriteFile(file.Get(), buffer.data(), read, &written, nullptr) ||
                written != read)
                break;
        }
    }
    if (whole && MoveFileExW(partial.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) return true;
    DeleteFileW(partial.c_str());
    return worthRetrying = true, why = L"the download did not finish", false;
}

// What the symbol file of a DLL or program is called: its own name with another ending. (Taskbar.dll: Taskbar.pdb.)
std::wstring PdbOf(const std::wstring& dll) {
    const size_t slash = dll.find_last_of(L"\\/") + 1, dot = dll.find_last_of(L'.');
    const std::wstring name = dll.substr(slash, dot == std::wstring::npos || dot < slash ? dot : dot - slash);
    return (_wcsicmp(name.c_str(), L"taskbar") == 0 ? L"Taskbar" : name) + L".pdb";
}

// A symbol wanted, by its decorated name: the whole signature is in one, so a function that has
// changed what it takes is not found. Unless it is known to have had another one before, which is as good.
struct Wanted {
    const wchar_t* name;
    const wchar_t* before = nullptr;
    DWORD address = 0;
    bool found = false;
};

struct Search {
    std::vector<Wanted> wanted;
    std::vector<DWORD> addresses;  // of every public symbol: a table ends where the next one starts
    DWORD64 base = 0;
};

// Identical functions are merged, so several names can share an address; each name is still listed.
BOOL CALLBACK Symbol(PSYMBOL_INFOW info, ULONG, PVOID context) {
    Search& search = *static_cast<Search*>(context);
    const DWORD address = static_cast<DWORD>(info->Address - search.base);
    search.addresses.push_back(address);
    for (Wanted& wanted : search.wanted) {
        if (wcscmp(info->Name, wanted.name) != 0 && (!wanted.before || wcscmp(info->Name, wanted.before) != 0)) continue;
        wanted.address = address;
        wanted.found = true;
    }
    return TRUE;
}

// Symbol files are not kept: what is needed of one is written down, and a damaged one would be in the way of a good one
// for ever.
void Forget(const Image& image, const std::wstring& cache, const wchar_t* pdbName) {
    std::wstring key;
    if (!PdbKey(image, key)) return;
    const std::wstring directory = cache + L"\\" + pdbName + L"\\" + key;
    DeleteFileW((directory + L"\\" + pdbName).c_str());
    RemoveDirectoryW(directory.c_str());
    RemoveDirectoryW((cache + L"\\" + pdbName).c_str());
    RemoveDirectoryW(cache.c_str());
}

// Finds `search`'s symbols for `dll`, whose symbol file is called `pdbName`. All of them, or false.
bool Publics(const Image& image, const std::wstring& dll, const std::wstring& cache, const wchar_t* pdbName,
             bool mayDownload, Search& search, std::wstring& why, bool& worthRetrying) {
    std::wstring key;
    if (!PdbKey(image, key)) return why = L"a Windows DLL does not say which symbols are its own", false;

    const std::wstring directory = cache + L"\\" + pdbName + L"\\" + key;
    const std::wstring pdb = directory + L"\\" + pdbName;
    if (GetFileAttributesW(pdb.c_str()) == INVALID_FILE_ATTRIBUTES) {
        if (!mayDownload) return why = L"its symbols are needed, and downloading them is not allowed", false;
        SHCreateDirectoryExW(nullptr, directory.c_str(), nullptr);
        if (!Download(std::wstring(kServer) + L"/" + pdbName + L"/" + key + L"/" + pdbName, pdb, why, worthRetrying))
            return false;
    }

    const HANDLE session = reinterpret_cast<HANDLE>(&search);  // only tells dbghelp's sessions apart
    // Exact symbols: a file that is not the one for this DLL is refused.
    SymSetOptions(SYMOPT_PUBLICS_ONLY | SYMOPT_EXACT_SYMBOLS | SYMOPT_FAIL_CRITICAL_ERRORS);
    if (!SymInitializeW(session, directory.c_str(), FALSE)) return why = L"dbghelp would not start", false;
    search.base = SymLoadModuleExW(session, nullptr, dll.c_str(), nullptr, 0x180000000ull, 0, nullptr, 0);
    const bool listed = search.base && SymEnumSymbolsW(session, search.base, L"*", Symbol, &search);
    SymCleanup(session);
    if (!listed) return why = L"the symbol file could not be read", false;
    for (const Wanted& wanted : search.wanted)
        if (!wanted.found) return why = std::wstring(L"Windows changed too much: there is no ") + wanted.name, false;
    return true;
}

// The place of `function` in the table of functions from `table` to `end`: exactly one, or false.
bool Slot(const Image& image, DWORD table, DWORD end, DWORD function, DWORD& slot) {
    int found = 0;
    for (DWORD i = 0; i < 200 && table + 8 * i + 8 <= end; ++i) {
        const BYTE* entry = image.At(table + 8 * i, 8);
        if (!entry) break;
        ULONGLONG value;
        memcpy(&value, entry, sizeof(value));
        if (value == image.headers->OptionalHeader.ImageBase + function) slot = i, ++found;
    }
    return found == 1;
}

// Writes `text` as `path`, whole or not at all.
bool SaveText(const std::wstring& path, const std::string& text) {
    const std::wstring beside = path + L".new";
    {
        const Handle file(CreateFileW(beside.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr));
        DWORD written = 0;
        const DWORD length = static_cast<DWORD>(text.size());
        if (!file || !WriteFile(file.Get(), text.data(), length, &written, nullptr) || written != length) return false;
    }
    return MoveFileExW(beside.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
}

// The first symbol after `address`, or nothing if there is none.
DWORD Next(const std::vector<DWORD>& addresses, DWORD address) {
    DWORD next = 0;
    for (const DWORD other : addresses)
        if (other > address && (!next || other < next)) next = other;
    return next;
}

// The right-click list's symbols: the two tables, then the functions in the order of
// jumplist::Param and jumplist::Member.
#define PARAMS L"@CJumpViewParams@JumpView@Shell@Internal@Windows@@UEAAJ"
#define WRAPPER L"@CJumpViewExperienceWrapper@JumpView@Shell@Internal@Windows@@UEAAJ"
#define ADD(event)                                                                                        \
    L"?add_" event WRAPPER L"PEAU?$ITypedEventHandler@PEAVJumpViewExperienceWrapper@JumpView@Shell@"      \
    L"Internal@Windows@@PEAUHSTRING__@@@Foundation@5@PEAUEventRegistrationToken@@@Z"
#define REMOVE(event) L"?remove_" event WRAPPER L"UEventRegistrationToken@@@Z"
#define ASYNC L"PEAPEAUIAsyncAction@Foundation@5@@Z"
constexpr const wchar_t* kJumpNames[] = {
    L"??_7CJumpViewParams@JumpView@Shell@Internal@Windows@@6B@",
    L"??_7CJumpViewExperienceWrapper@JumpView@Shell@Internal@Windows@@6BIJumpViewExperienceWrapper@1234@@",
    L"?put_TargetAppId" PARAMS L"PEAUHSTRING__@@@Z",
    L"?put_TargetAppIdIsExplicit" PARAMS L"E@Z",
    L"?put_TargetPath" PARAMS L"PEAUHSTRING__@@@Z",
    L"?put_TargetPreferredDisplayName" PARAMS L"PEAUHSTRING__@@@Z",
    L"?put_WindowPosition" PARAMS L"UPoint@Foundation@5@@Z",
    L"?put_WindowHorizontalAlign" PARAMS L"W4HorizontalAlignment@Xaml@UI@5@@Z",
    L"?put_WindowVerticalAlign" PARAMS L"W4VerticalAlignment@Xaml@UI@5@@Z",
    L"?put_ShowAppActivateAction" PARAMS L"E@Z",
    L"?put_AppCloseActionMode" PARAMS L"W4AppCloseMode@2345@@Z",
    L"?put_TargetWindowHandle" PARAMS L"_K@Z",
    L"?put_TargetMonitorHandle" PARAMS L"_K@Z",
    L"?put_AppPinActionMode" PARAMS L"W4AppPinMode@2345@@Z",
    L"?put_InvocationSurface" PARAMS L"W4JumpViewInvocationSurfaceType@2345@@Z",
    L"?put_InvocationMethod" PARAMS L"W4JumpViewInvocationMethod@2345@@Z",
    L"?EnsureExperienceManagerAsync" WRAPPER ASYNC,
    L"?ShowViewAsync" WRAPPER L"PEAUIJumpViewParams@2345@" ASYNC,
    L"?DismissViewAsync" WRAPPER ASYNC,
    ADD(L"ViewShown"),
    REMOVE(L"ViewShown"),
    ADD(L"ViewDismissed"),
    REMOVE(L"ViewDismissed"),
    ADD(L"ShowCancelled"),
    REMOVE(L"ShowCancelled"),
};
#undef PARAMS
#undef WRAPPER
#undef ADD
#undef REMOVE
#undef ASYNC
static_assert(ARRAYSIZE(kJumpNames) == 2 + jumplist::kParams + jumplist::kMembers);

}  // namespace

bool Find(const std::wstring& dll, const std::wstring& cache, bool mayDownload, TaskbarOffsets& out,
          std::wstring& why, bool& worthRetrying) {
    worthRetrying = false;
    Image image;
    if (!image.Read(dll)) return why = L"the taskbar's code could not be read", false;
    const std::wstring pdb = PdbOf(dll);
    Search search;
    // Up to Windows 10 1803 it was told where by a pointer, and one thing by yes or no: passed in the same way.
    search.wanted = {{L"?Launch@CTaskBand@@UEAAJPEAUITaskGroup@@AEBUtagPOINT@@W4LaunchFromTaskbarOptions@@@Z",
                      L"?Launch@CTaskBand@@UEAAJPEAUITaskGroup@@PEAUtagPOINT@@_N@Z"},
                     {L"?GetAppID@CTaskGroup@@UEAAPEBGXZ"},
                     {L"??_7CTaskBand@@6BITaskListManager@@@"},
                     {L"??_7CTaskGroup@@6BITaskGroup@@@"}};
    if (!Publics(image, dll, cache, pdb.c_str(), mayDownload, search, why, worthRetrying))
        return Forget(image, cache, pdb.c_str()), false;

    TaskbarOffsets found;
    found.timeDateStamp = image.headers->FileHeader.TimeDateStamp;
    found.sizeOfImage = image.headers->OptionalHeader.SizeOfImage;
    found.launch = search.wanted[0].address;
    found.getAppId = search.wanted[1].address;
    found.taskBandVftable = search.wanted[2].address;
    found.taskGroupVftable = search.wanted[3].address;
    if (!Slot(image, found.taskBandVftable, Next(search.addresses, found.taskBandVftable), found.launch,
              found.launchSlot) ||
        !Slot(image, found.taskGroupVftable, Next(search.addresses, found.taskGroupVftable), found.getAppId,
              found.getAppIdSlot) ||
        !Plausible(found))
        return Forget(image, cache, pdb.c_str()), why = L"Windows changed too much: a function is not in its table", false;
    out = found;
    return true;
}

bool FindJump(const std::wstring& dll, const std::wstring& cache, bool mayDownload, jumplist::Layout& out,
              std::wstring& why, bool& worthRetrying) {
    worthRetrying = false;
    Image image;
    if (!image.Read(dll)) return why = L"the right-click list's DLL could not be read", false;
    Search search;
    for (const wchar_t* name : kJumpNames) search.wanted.push_back({name});
    const bool all = Publics(image, dll, cache, L"Windows.Internal.Shell.Broker.pdb", mayDownload, search, why, worthRetrying);
    Forget(image, cache, L"Windows.Internal.Shell.Broker.pdb");
    if (!all) return false;

    jumplist::Layout found;
    found.timeDateStamp = image.headers->FileHeader.TimeDateStamp;
    found.sizeOfImage = image.headers->OptionalHeader.SizeOfImage;
    found.paramsTable = search.wanted[0].address;
    found.wrapperTable = search.wanted[1].address;
    const DWORD paramsEnd = Next(search.addresses, found.paramsTable);
    const DWORD wrapperEnd = Next(search.addresses, found.wrapperTable);
    bool placed = true;
    for (int i = 0; i < jumplist::kParams; ++i)
        placed = placed && Slot(image, found.paramsTable, paramsEnd, search.wanted[2 + i].address, found.params[i]);
    for (int i = 0; i < jumplist::kMembers; ++i)
        placed = placed && Slot(image, found.wrapperTable, wrapperEnd,
                                search.wanted[2 + jumplist::kParams + i].address, found.members[i]);
    if (!placed || !jumplist::Plausible(found))
        return why = L"Windows changed too much: a function is not once in its table", false;
    out = found;
    return true;
}

bool FindRoute(const std::wstring& dll, const std::wstring& cache, bool mayDownload, Route& out, std::wstring& why,
               bool& worthRetrying) {
    worthRetrying = false;
    Image image;
    if (!image.Read(dll)) return why = L"Taskbar.dll could not be read", false;
    Search search;
    search.wanted = {{L"??_7CTaskBand@@6BITaskListWndSite@@@"},
                     {L"?GetTaskbarHost@CTaskBand@@UEBA?AV?$shared_ptr@VTaskbarHost@@@std@@XZ"},
                     {L"??_7CSecondaryTaskBand@@6BITaskListWndSite@@@"},
                     {L"?GetTaskbarHost@CSecondaryTaskBand@@UEBA?AV?$shared_ptr@VTaskbarHost@@@std@@XZ"},
                     {L"?FrameHeight@TaskbarHost@@QEBAHXZ"}};
    const bool all = Publics(image, dll, cache, L"Taskbar.pdb", mayDownload, search, why, worthRetrying);
    Forget(image, cache, L"Taskbar.pdb");
    if (!all) return false;

    Route found;
    found.timeDateStamp = image.headers->FileHeader.TimeDateStamp;
    found.sizeOfImage = image.headers->OptionalHeader.SizeOfImage;
    int next = 0;
    for (Route::Way* const way : {&found.main, &found.other}) {
        way->table = search.wanted[next++].address;
        way->host = search.wanted[next++].address;
        if (!Slot(image, way->table, Next(search.addresses, way->table), way->host, way->slot))
            return why = L"Windows changed too much: the taskbar's host is not in its table", false;
    }
    // FrameHeight is this short: it asks the host's element, if there is one, how tall it is. So it says where that is.
    //   sub rsp,28h / add rcx,<the element> / cmp qword ptr [rcx],0
    static constexpr BYTE kStart[] = {0x48, 0x83, 0xEC, 0x28, 0x48, 0x83, 0xC1}, kThen[] = {0x48, 0x83, 0x39, 0x00};
    const BYTE* const code = image.At(search.wanted[next].address, sizeof(kStart) + 1 + sizeof(kThen));
    if (!code || memcmp(code, kStart, sizeof(kStart)) != 0 || memcmp(code + sizeof(kStart) + 1, kThen, sizeof(kThen)) != 0)
        return why = L"Windows changed too much: the taskbar's host is another one", false;
    found.element = code[sizeof(kStart)];
    if (!Plausible(found)) return why = L"Windows changed too much: the taskbar's element is not where it could be", false;
    out = found;
    return true;
}

bool SaveRoute(const std::wstring& dataDirectory, const Route& route) {
    return SaveText(dataDirectory + L"\\look.txt", Format(route));
}

bool SaveJump(const std::wstring& dataDirectory, const jumplist::Layout& layout) {
    return SaveText(dataDirectory + L"\\jump.txt", jumplist::Format(layout));
}

bool Save(const std::wstring& dataDirectory, const TaskbarOffsets& o) {
    char text[200];
    if (FAILED(StringCchPrintfA(text, ARRAYSIZE(text), "TBF1 %lX %lX %lX %lX %lX %lX %lX %lX\r\n", o.timeDateStamp,
                                o.sizeOfImage, o.taskBandVftable, o.launchSlot, o.launch, o.taskGroupVftable,
                                o.getAppIdSlot, o.getAppId)))
        return false;
    return SaveText(dataDirectory + L"\\offsets.txt", text);
}

}  // namespace tbf::symbols
