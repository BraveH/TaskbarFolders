// Explorer's own list of what is pinned to the taskbar. It is not published: the places in its table are those that Microsoft's
// symbols for shell32.dll give, the same from Windows 10 1809 to Windows 11 (used on builds 19045, 22631, 26100 and 26300).
// Before, it had another interface, with an identifier of its own (as in the symbols of 1607 to 1803). The editor has the same
// in PinnedList.cs.
#pragma once
#include <windows.h>

#include <shlobj.h>
#include <wrl/client.h>

#include <string>

namespace tbf::pinned {

class List {
public:
    HRESULT Open() {
        const auto as = [this](REFIID interfaceId) {
            return CoCreateInstance(kClass, nullptr, CLSCTX_INPROC_SERVER, interfaceId, reinterpret_cast<void**>(list_.ReleaseAndGetAddressOf()));
        };
        const HRESULT hr = as(kInterface);
        older_ = hr == E_NOINTERFACE;
        return older_ ? as(kOlderInterface) : hr;
    }

    // Windows keeps a block of memory per pin every time the list is gone through (measured on 22631):
    // for programs that end, never for code inside Explorer.
    //
    // Calls visit(item, identity) for the pins in the order of the taskbar, until it returns true.
    // False if they cannot be gone through.
    template <typename Visit>
    bool Each(Visit visit) const {
        Microsoft::WRL::ComPtr<IUnknown> items;
        if (!list_ || FAILED(Call(list_.Get(), kEnumObjects, items.GetAddressOf())) || !items) return false;
        for (int i = 0; i < kMostPins; ++i) {
            PIDLIST_ABSOLUTE item = nullptr;
            ULONG fetched = 0;
            if (Call(items.Get(), kNext, 1UL, &item, &fetched) != S_OK || !fetched) break;
            PWSTR text = nullptr;
            bool enough = false;
            if (SUCCEEDED(Call(list_.Get(), kIdentityOfItem, static_cast<PCIDLIST_ABSOLUTE>(item), &text)) && text)
                enough = visit(static_cast<PCIDLIST_ABSOLUTE>(item), std::wstring(text));
            CoTaskMemFree(text);
            ILFree(item);
            if (enough) break;
        }
        return true;
    }

    // Both: `to` takes the place of `from`. Only `to`: it is pinned at the end. Only `from`: unpinned.
    // Windows asks the user first unless the caller is Explorer itself.
    HRESULT Modify(PCIDLIST_ABSOLUTE from, PCIDLIST_ABSOLUTE to) const {
        if (!list_) return E_POINTER;
        return older_ ? Call(list_.Get(), kOlderModify, from, to) : Call(list_.Get(), kModify, from, to, kAsExplorer);
    }

    // "Pin to taskbar" as Explorer has it in the menu of a file, by itself: nothing that other programs have added to that
    // menu comes along.
    static HRESULT Command(IShellExtInit** command) {
        return CoCreateInstance(kClass, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(command));
    }

private:
    static constexpr CLSID kClass = {0x90aa3a4e, 0x1cba, 0x4233, {0xb8, 0xbb, 0x53, 0x57, 0x73, 0xd4, 0x84, 0x49}};
    static constexpr IID kInterface = {0x0dd79ae2, 0xd156, 0x45d4, {0x9e, 0xeb, 0x3b, 0x54, 0x97, 0x69, 0xe9, 0x40}};
    static constexpr IID kOlderInterface = {0x60274fa2, 0x611f, 0x4b8a, {0xa2, 0x93, 0xf2, 0x7b, 0xf1, 0x03, 0xd1, 0x48}};
    static constexpr int kEnumObjects = 3, kNext = 3, kIdentityOfItem = 11, kModify = 16, kOlderModify = 7;
    static constexpr int kAsExplorer = 4;  // who is asking
    static constexpr int kMostPins = 1000;

    template <typename... Args>
    static HRESULT Call(void* object, int slot, Args... args) {
        using Function = HRESULT(STDMETHODCALLTYPE*)(void*, Args...);
        return reinterpret_cast<Function>((*static_cast<void***>(object))[slot])(object, args...);
    }

    Microsoft::WRL::ComPtr<IUnknown> list_;
    bool older_ = false;
};

}  // namespace tbf::pinned
