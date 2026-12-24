// The menu of an item or of the folder. The panel keeps the keyboard and hands on what is pressed; what is chosen comes back
// to it as a message, so nothing waits in here.
#pragma once
#include <windows.h>

#include <string>
#include <vector>

#include "draw.h"
#include "layer.h"
#include "rows.h"

namespace tbf {

constexpr UINT kMenuChose = WM_APP + 19;  // posted to the panel: the row's command, and which menu it was

class Menu : public Layer {
public:
    // Where it goes: above the icon in `cell`, as on the Dock, or with its corner at the pointer.
    struct Where {
        const RECT* cell = nullptr;
        POINT at = {};
        RECT monitor = {};
        float scale = 1;
        bool mirrored = false;
        bool dock = false;  // whose look it has
    };

    Menu() : Layer(kMenuClass) {}
    bool Show(HINSTANCE instance, HWND owner, const Tools& tools, std::vector<rows::Row> always, const Where& where);
    void Add(std::vector<rows::Section> sections);  // the program's own list has been read
    unsigned Token() const { return token_; }

    const std::vector<rows::Row>& Rows() const { return rows_; }
    RECT Area(int row) const;  // on the screen
    int RowAt(POINT screen) const;
    int Picked() const { return picked_; }
    void Pick(int row);
    void Choose(int row);
    // The arrows and the like; false for a key that is of no use here.
    bool Key(WPARAM key, bool shift);
    void Letter(wchar_t letter);

    LRESULT Handle(HWND window, UINT message, WPARAM wParam, LPARAM lParam) override;

private:
    const rows::Style& Style() const { return where_.dock ? rows::kDocks : rows::kPanels; }
    bool Arrange();
    float Widest();
    HRESULT Prepare() override;
    void Forget() override;
    void Drop() override;
    void Draw(ID2D1DeviceContext* target, ID2D1SolidColorBrush* brush) override;

    Microsoft::WRL::ComPtr<IDWriteTextFormat> text_, strong_, title_;
    IconCache icons_;
    std::vector<rows::Row> always_, rows_;
    std::vector<rows::Section> sections_;
    Where where_;
    RECT cell_ = {};
    float width_ = 0;
    int picked_ = -1;
    bool tracking_ = false;
    POINT moved_ = {};  // where the pointer was last: a menu that comes up under it picks nothing
    unsigned token_ = 0;
};

}  // namespace tbf
