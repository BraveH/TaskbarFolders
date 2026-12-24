// A small window of its own beside the panel: the pictures of a program's windows (preview.h), a menu (menu.h). It is on top,
// never takes the focus, belongs to the panel's window and goes with it, and is drawn as a bubble like the panel's.
#pragma once
#include <windows.h>

#include <d2d1_1.h>
#include <dcomp.h>
#include <dwrite.h>
#include <wincodec.h>
#include <wrl/client.h>

namespace tbf {

class Layer {
public:
    // The panel's devices, which it is drawn with.
    struct Tools {
        IDCompositionDesktopDevice* composition = nullptr;
        IDWriteFactory* dwrite = nullptr;
        IWICImagingFactory* wic = nullptr;
    };

    static bool Register(HINSTANCE instance);
    static void Unregister(HINSTANCE instance);

    virtual ~Layer() = default;
    virtual void Hide();
    void Release();  // everything, before the devices go
    bool Shown() const { return shown_; }
    bool Fading() const { return fading_; }
    bool Covers(POINT screen) const;  // the bubble itself, not its shadow

    virtual LRESULT Handle(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
    void Fault();

protected:
    static constexpr float kShade = 14.0f;  // room around the bubble for its shadow, in units

    explicit Layer(const wchar_t* className) : className_(className) {}
    bool Create(HINSTANCE instance, HWND owner, const Tools& tools);
    virtual HRESULT Prepare() { return S_OK; }  // what to draw with, once
    virtual void Forget() {}                    // that again
    virtual void Drop() {}                      // what is shown; there may be no window any more

    // The window with the bubble's corner at `left`, `top` on the screen, drawn anew.
    bool Place(LONG left, LONG top, float width, float height, float corner);
    bool Paint();
    virtual void Draw(ID2D1DeviceContext* target, ID2D1SolidColorBrush* brush) = 0;  // in units, from the bubble's corner
    // Shows it, at once or coming out within `fade` milliseconds, risen by so many units.
    void Appear(DWORD fade, float rise);
    virtual void Strengthen(float) {}  // what is not the compositor's

    LONG Pixels(float units) const;
    RECT Bubble() const;  // on the screen

    HWND window_ = nullptr;
    Tools tools_;
    float scale_ = 1;
    bool shown_ = false;

private:
    void SetStrength(float strength);

    const wchar_t* className_;
    Microsoft::WRL::ComPtr<IDCompositionTarget> target_;
    Microsoft::WRL::ComPtr<IDCompositionVisual2> visual_;
    Microsoft::WRL::ComPtr<IDCompositionEffectGroup> effects_;
    Microsoft::WRL::ComPtr<IDCompositionSurface> surface_;
    SIZE surfaceSize_ = {}, size_ = {};
    float width_ = 0, height_ = 0, corner_ = 0;
    bool fading_ = false;
    DWORD fade_ = 0;
    float rise_ = 0;
    ULONGLONG since_ = 0;  // when it appeared
};

constexpr wchar_t kPreviewClass[] = L"TaskbarFolders.Preview", kMenuClass[] = L"TaskbarFolders.Menu";

}  // namespace tbf
