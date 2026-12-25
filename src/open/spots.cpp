#include "spots.h"

#include <cstddef>
#include <string>

#include "patience.h"

using Microsoft::WRL::ComPtr;

namespace tbf::spots {
namespace {

constexpr wchar_t kId[] = L"Appid: ";  // how the taskbar names its buttons, before the identity

// Every button of a folder on one bar, in pixels from the bar's own corner: that stays the same when a bar
// that hides slides away.
void Look(HWND bar, IUIAutomationElement* element, IUIAutomationCondition* buttons, IUIAutomationCacheRequest* cache, bool others, std::vector<Spot>& found) {
    ComPtr<IUIAutomationElementArray> all;
    int count = 0;
    RECT tray = {};
    if (FAILED(element->FindAllBuildCache(TreeScope_Descendants, buttons, cache, &all)) || !all ||
        FAILED(all->get_Length(&count)) || !GetWindowRect(bar, &tray))
        return;
    for (int i = 0; i < count && found.size() < kMostSpots; ++i) {
        ComPtr<IUIAutomationElement> button;
        BSTR id = nullptr;
        RECT at = {};
        if (FAILED(all->GetElement(i, &button)) || FAILED(button->get_CachedAutomationId(&id)) || !id) continue;
        std::wstring identity = wcsncmp(id, kId, ARRAYSIZE(kId) - 1) == 0 ? id + ARRAYSIZE(kId) - 1 : L"";
        SysFreeString(id);
        if (!IsFolderAppId(identity.c_str())) {
            if (!others) continue;
            identity.clear();
        }
        if (FAILED(button->get_CachedBoundingRectangle(&at)) || at.right <= at.left) continue;
        Spot spot = {};
        spot.bar = bar;
        OffsetRect(&at, -tray.left, -tray.top);
        spot.at = at;
        wcsncpy_s(spot.appId, identity.c_str(), _TRUNCATE);
        found.push_back(spot);
    }
}

}  // namespace

bool Reader::Start(HWND panel) {
    ComPtr<IUIAutomation> automation;
    VARIANT type;
    VariantInit(&type);
    type.vt = VT_I4;
    type.lVal = UIA_ButtonControlTypeId;
    if (FAILED(patience::Automation(automation)) || FAILED(automation->CreatePropertyCondition(UIA_ControlTypePropertyId, type, &buttons_)) ||
        FAILED(automation->CreateCacheRequest(&cache_)) || FAILED(cache_->AddProperty(UIA_AutomationIdPropertyId)) ||
        FAILED(cache_->AddProperty(UIA_BoundingRectanglePropertyId)) ||
        FAILED(cache_->put_AutomationElementMode(AutomationElementMode_None)))
        return false;
    DWORD explorer = 0;
    GetWindowThreadProcessId(panel, &explorer);
    for (const wchar_t* name : {L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd"})
        for (HWND tray = FindWindowExW(nullptr, nullptr, name, nullptr); tray; tray = FindWindowExW(nullptr, tray, name, nullptr)) {
            DWORD process = 0;
            GetWindowThreadProcessId(tray, &process);
            // The bar is the XAML in it. Other programs have windows of these class names too, without it.
            const HWND bridge = FindWindowExW(tray, nullptr, L"Windows.UI.Composition.DesktopWindowContentBridge", nullptr);
            Bar bar = {tray};
            if (process == explorer && bridge && SUCCEEDED(automation->ElementFromHandle(bridge, &bar.element)))
                bars_.push_back(std::move(bar));
        }
    return !bars_.empty();
}

std::vector<Spot> Reader::Read(bool all) const {
    std::vector<Spot> found;
    for (const Bar& bar : bars_) Look(bar.tray, bar.element.Get(), buttons_.Get(), cache_.Get(), all, found);
    return found;
}

void Tell(HWND panel, DWORD token) {
    patience::Watch(6000);
    Reader reader;
    if (!reader.Start(panel)) return;

    // While buttons slide, their places change from one look to the next; at rest they are the same twice.
    std::vector<Spot> last, told;
    bool any = false;
    int still = 0;
    for (const ULONGLONG began = GetTickCount64(); GetTickCount64() - began < 4000 && still < 8; Sleep(60)) {
        patience::Beat();
        const std::vector<Spot> now = reader.Read();
        const auto same = [](const std::vector<Spot>& a, const std::vector<Spot>& b) {
            return a.size() == b.size() && (a.empty() || memcmp(a.data(), b.data(), a.size() * sizeof(Spot)) == 0);
        };
        still = same(now, last) ? still + 1 : 0;
        last = now;
        if (!still || (any && same(now, told))) continue;
        std::vector<BYTE> message(offsetof(Spots, spots) + now.size() * sizeof(Spot));
        auto* const spots = reinterpret_cast<Spots*>(message.data());
        spots->token = token;
        spots->count = static_cast<DWORD>(now.size());
        if (!now.empty()) memcpy(spots->spots, now.data(), now.size() * sizeof(Spot));
        COPYDATASTRUCT data = {kSpots, static_cast<DWORD>(message.size()), message.data()};
        DWORD_PTR wanted = 0;
        if (!SendMessageTimeoutW(panel, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&data), SMTO_ABORTIFHUNG, 1000, &wanted) || !wanted)
            return;
        told = now;
        any = true;
    }
}

}  // namespace tbf::spots
