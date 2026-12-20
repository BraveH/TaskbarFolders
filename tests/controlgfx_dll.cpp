// A second stand-in for the panel: the same Windows graphics set up, used and released on a thread of
// its own, and nothing of ours. What a load and unload of this keeps, or does to private memory, is
// Windows' doing. Kept in step with Panel::CreateDevices and ReleaseDevices by hand.
#include <windows.h>

#include <d2d1_1.h>
#include <d3d11.h>
#include <dcomp.h>
#include <dwrite.h>
#include <imm.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <string>

using Microsoft::WRL::ComPtr;

namespace {

HANDLE g_thread, g_ready, g_leave;
std::wstring g_data;

void Run(HWND window) {
    ComPtr<ID3D11Device> d3d;
    ComPtr<IDXGIDevice> dxgi;
    ComPtr<ID2D1Factory1> d2dFactory;
    ComPtr<ID2D1Device> d2d;
    ComPtr<IDWriteFactory> dwrite;
    ComPtr<IDWriteTextFormat> format;
    ComPtr<IWICImagingFactory> wic;
    ComPtr<IDCompositionDesktopDevice> composition;
    ComPtr<IDCompositionTarget> target;
    ComPtr<IDCompositionVisual2> root;
    ComPtr<IDCompositionSurface> surface;

    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr,
                                   D3D11_CREATE_DEVICE_BGRA_SUPPORT |
                                       D3D11_CREATE_DEVICE_PREVENT_INTERNAL_THREADING_OPTIMIZATIONS,
                                   nullptr, 0, D3D11_SDK_VERSION, &d3d, nullptr, nullptr);
    if (SUCCEEDED(hr)) hr = d3d.As(&dxgi);
    if (SUCCEEDED(hr)) hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2dFactory.GetAddressOf());
    if (SUCCEEDED(hr)) hr = d2dFactory->CreateDevice(dxgi.Get(), &d2d);
    if (SUCCEEDED(hr))
        hr = DWriteCreateFactory(DWRITE_FACTORY_TYPE_ISOLATED, __uuidof(IDWriteFactory),
                                 reinterpret_cast<IUnknown**>(dwrite.GetAddressOf()));
    if (SUCCEEDED(hr))
        hr = dwrite->CreateTextFormat(L"Segoe UI Variable Text", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                                      DWRITE_FONT_STRETCH_NORMAL, 12.0f, L"en-us", &format);
    if (SUCCEEDED(hr)) hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic));
    if (SUCCEEDED(hr)) hr = DCompositionCreateDevice2(d2d.Get(), IID_PPV_ARGS(&composition));
    if (SUCCEEDED(hr)) hr = composition->CreateTargetForHwnd(window, TRUE, &target);
    if (SUCCEEDED(hr)) hr = composition->CreateVisual(&root);
    if (SUCCEEDED(hr))
        hr = composition->CreateSurface(700, 600, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_ALPHA_MODE_PREMULTIPLIED, &surface);
    ComPtr<ID2D1DeviceContext> context;
    POINT offset = {};
    if (SUCCEEDED(hr)) hr = surface->BeginDraw(nullptr, IID_PPV_ARGS(&context), &offset);
    if (SUCCEEDED(hr)) {
        context->Clear(D2D1::ColorF(0.17f, 0.17f, 0.19f));
        ComPtr<ID2D1SolidColorBrush> brush;
        context->CreateSolidColorBrush(D2D1::ColorF(D2D1::ColorF::White), &brush);
        for (int i = 0; brush && i < 12; ++i) {
            const std::wstring path = g_data + L"\\icons\\test" + std::to_wstring(i) + L".png";
            ComPtr<IWICStream> stream;
            ComPtr<IWICBitmapDecoder> decoder;
            ComPtr<IWICBitmapFrameDecode> frame;
            ComPtr<IWICFormatConverter> converter;
            ComPtr<ID2D1Bitmap> bitmap;
            const float x = 20.0f + (i % 5) * 120.0f, y = 40.0f + (i / 5) * 120.0f;
            if (SUCCEEDED(wic->CreateStream(&stream)) && SUCCEEDED(stream->InitializeFromFilename(path.c_str(), GENERIC_READ)) &&
                SUCCEEDED(wic->CreateDecoder(GUID_ContainerFormatPng, nullptr, &decoder)) &&
                SUCCEEDED(decoder->Initialize(stream.Get(), WICDecodeMetadataCacheOnDemand)) &&
                SUCCEEDED(decoder->GetFrame(0, &frame)) && SUCCEEDED(wic->CreateFormatConverter(&converter)) &&
                SUCCEEDED(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr,
                                                0.0, WICBitmapPaletteTypeCustom)) &&
                SUCCEEDED(context->CreateBitmapFromWicBitmap(converter.Get(), nullptr, &bitmap)))
                context->DrawBitmap(bitmap.Get(), D2D1::RectF(x, y, x + 48, y + 48));
            context->DrawText(L"Adobe Substance", 15, format.Get(), D2D1::RectF(x - 20, y + 56, x + 90, y + 76), brush.Get());
        }
        brush.Reset();
        surface->EndDraw();
        root->SetContent(surface.Get());
        target->SetRoot(root.Get());
        composition->Commit();
    }
    context.Reset();
    SetEvent(g_ready);

    MSG message;
    while (MsgWaitForMultipleObjects(1, &g_leave, FALSE, INFINITE, QS_ALLINPUT) == WAIT_OBJECT_0 + 1)
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&message);

    surface.Reset();
    root.Reset();
    target.Reset();
    composition.Reset();
    wic.Reset();
    format.Reset();
    dwrite.Reset();
    d2d.Reset();
    d2dFactory.Reset();
    if (d3d) {
        ComPtr<ID3D11DeviceContext> immediate;
        d3d->GetImmediateContext(&immediate);
        immediate->ClearState();
        immediate->Flush();
    }
}

DWORD WINAPI ThreadMain(void*) {
    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    ImmDisableIME(GetCurrentThreadId());
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    const HWND window = CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOOLWINDOW, L"STATIC", L"", WS_POPUP, 0, 0, 700,
                                        600, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    Run(window);
    if (window) DestroyWindow(window);
    CoUninitialize();
    return 0;
}

}  // namespace

extern "C" __declspec(dllexport) BOOL TbfPanelStart(const wchar_t* data, BOOL, BOOL) {
    g_data = data;
    g_ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    g_leave = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    g_thread = CreateThread(nullptr, 0, ThreadMain, nullptr, 0, nullptr);
    return g_ready && g_leave && g_thread && WaitForSingleObject(g_ready, 5000) == WAIT_OBJECT_0;
}

extern "C" __declspec(dllexport) BOOL TbfPanelReady() { return TRUE; }

extern "C" __declspec(dllexport) void TbfPanelStop() {
    SetEvent(g_leave);
    WaitForSingleObject(g_thread, INFINITE);
    CloseHandle(g_thread);
    CloseHandle(g_ready);
    CloseHandle(g_leave);
    g_data.clear();
    g_data.shrink_to_fit();
}

extern "C" __declspec(dllexport) void TbfTestIsControl() {}
