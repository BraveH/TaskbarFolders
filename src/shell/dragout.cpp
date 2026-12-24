#include "dragout.h"

#include <ole2.h>
#include <shlobj.h>
#include <wrl/client.h>
#include <wrl/implements.h>

#include <iterator>

using Microsoft::WRL::ClassicCom;
using Microsoft::WRL::ComPtr;
using Microsoft::WRL::Make;
using Microsoft::WRL::RuntimeClass;
using Microsoft::WRL::RuntimeClassFlags;

namespace tbf::dragout {
namespace {

bool g_ole;     // this thread has been made ready for it
bool g_cancel;

const FORMATETC kFormat = {CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};

// Offers the one form that everything taking files understands: a list of paths, with one in it.
struct File : RuntimeClass<RuntimeClassFlags<ClassicCom>, IDataObject> {
    explicit File(const std::wstring& to) : path(to) {}
    const std::wstring path;

    IFACEMETHODIMP GetData(FORMATETC* format, STGMEDIUM* medium) override {
        *medium = {};
        if (const HRESULT hr = QueryGetData(format); hr != S_OK) return hr;
        const size_t bytes = sizeof(DROPFILES) + (path.size() + 2) * sizeof(wchar_t);
        const HGLOBAL memory = GlobalAlloc(GHND, bytes);
        auto* const files = memory ? static_cast<DROPFILES*>(GlobalLock(memory)) : nullptr;
        if (!files) return GlobalFree(memory), E_OUTOFMEMORY;
        files->pFiles = sizeof(DROPFILES);
        files->fWide = TRUE;
        memcpy(files + 1, path.c_str(), path.size() * sizeof(wchar_t));  // the rest is zero: the list's end
        GlobalUnlock(memory);
        medium->tymed = TYMED_HGLOBAL;
        medium->hGlobal = memory;
        return S_OK;
    }
    IFACEMETHODIMP QueryGetData(FORMATETC* format) override {
        return format->cfFormat == CF_HDROP && (format->tymed & TYMED_HGLOBAL) && format->dwAspect == DVASPECT_CONTENT ? S_OK
                                                                                                                    : DV_E_FORMATETC;
    }
    IFACEMETHODIMP EnumFormatEtc(DWORD direction, IEnumFORMATETC** out) override {
        *out = nullptr;
        return direction == DATADIR_GET ? SHCreateStdEnumFmtEtc(1, &kFormat, out) : E_NOTIMPL;
    }
    IFACEMETHODIMP GetDataHere(FORMATETC*, STGMEDIUM*) override { return E_NOTIMPL; }
    IFACEMETHODIMP GetCanonicalFormatEtc(FORMATETC*, FORMATETC* out) override {
        out->ptd = nullptr;
        return E_NOTIMPL;
    }
    IFACEMETHODIMP SetData(FORMATETC*, STGMEDIUM*, BOOL) override { return E_NOTIMPL; }
    IFACEMETHODIMP DAdvise(FORMATETC*, DWORD, IAdviseSink*, DWORD*) override { return OLE_E_ADVISENOTSUPPORTED; }
    IFACEMETHODIMP DUnadvise(DWORD) override { return OLE_E_ADVISENOTSUPPORTED; }
    IFACEMETHODIMP EnumDAdvise(IEnumSTATDATA**) override { return OLE_E_ADVISENOTSUPPORTED; }
};

struct Source : RuntimeClass<RuntimeClassFlags<ClassicCom>, IDropSource> {
    IFACEMETHODIMP QueryContinueDrag(BOOL escape, DWORD keys) override {
        if (escape || g_cancel) return DRAGDROP_S_CANCEL;
        return keys & (MK_LBUTTON | MK_RBUTTON) ? S_OK : DRAGDROP_S_DROP;
    }
    IFACEMETHODIMP GiveFeedback(DWORD) override { return DRAGDROP_S_USEDEFAULTCURSORS; }
};

}  // namespace

bool Drag(const std::wstring& path, bool atOnce) {
    if (!g_ole) g_ole = SUCCEEDED(OleInitialize(nullptr));
    const ComPtr<File> file = Make<File>(path);
    const ComPtr<Source> source = Make<Source>();
    if (!g_ole || !file || !source) return false;
    g_cancel = atOnce;
    DWORD effect = DROPEFFECT_NONE;
    // Windows looks up only when something happens: Esc, in a test where nothing does.
    if (atOnce) PostThreadMessageW(GetCurrentThreadId(), WM_KEYDOWN, VK_ESCAPE, 0);
    return DoDragDrop(file.Get(), source.Get(), DROPEFFECT_COPY | DROPEFFECT_LINK, &effect) == DRAGDROP_S_DROP && effect != DROPEFFECT_NONE;
}

void Cancel() {
    g_cancel = true;
    PostThreadMessageW(GetCurrentThreadId(), WM_KEYDOWN, VK_ESCAPE, 0);
}

void End() {
    if (g_ole) OleUninitialize();
    g_ole = false;
}

}  // namespace tbf::dragout
