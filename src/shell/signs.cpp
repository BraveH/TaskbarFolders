#include "signs.h"

#include <wrl/client.h>

#include <cmath>
#include <cwctype>

using Microsoft::WRL::ComPtr;

namespace tbf {
namespace {

// As an SVG has them, on a square of 24.
const char* PathOf(Sign sign) {
    switch (sign) {
        case Sign::Open:  // play
            return "M5 5a2 2 0 0 1 3.008-1.728l11.997 6.998a2 2 0 0 1 .003 3.458l-12 7A2 2 0 0 1 5 19z";
        case Sign::Admin:  // shield-check
            return "M20 13c0 5-3.5 7.5-7.66 8.95a1 1 0 0 1-.67-.01C7.5 20.5 4 18 4 13V6a1 1 0 0 1 1-1c2 0 4.5-1.2 6.24-2.72a1.17 "
                   "1.17 0 0 1 1.52 0C14.51 3.81 17 5 19 5a1 1 0 0 1 1 1zM9 12l2 2 4-4";
        case Sign::Location:  // folder-open
            return "M6 14l1.5-2.9A2 2 0 0 1 9.24 10H20a2 2 0 0 1 1.94 2.5l-1.54 6a2 2 0 0 1-1.95 1.5H4a2 2 0 0 1-2-2V5a2 2 0 0 1 "
                   "2-2h3.9a2 2 0 0 1 1.69.9l.81 1.2a2 2 0 0 0 1.67.9H18a2 2 0 0 1 2 2v2";
        case Sign::Properties:  // wrench
            return "M14.7 6.3a1 1 0 0 0 0 1.4l1.6 1.6a1 1 0 0 0 1.4 0l3.106-3.105c.32-.322.863-.22.983.218a6 6 0 0 1-8.259 "
                   "7.057l-7.91 7.91a1 1 0 0 1-2.999-3l7.91-7.91a6 6 0 0 1 7.057-8.259c.438.12.54.662.219.984z";
        case Sign::Grid:  // layout-grid
            return "M4 3h5a1 1 0 0 1 1 1v5a1 1 0 0 1-1 1H4a1 1 0 0 1-1-1V4a1 1 0 0 1 1-1z"
                   "M15 3h5a1 1 0 0 1 1 1v5a1 1 0 0 1-1 1h-5a1 1 0 0 1-1-1V4a1 1 0 0 1 1-1z"
                   "M15 14h5a1 1 0 0 1 1 1v5a1 1 0 0 1-1 1h-5a1 1 0 0 1-1-1v-5a1 1 0 0 1 1-1z"
                   "M4 14h5a1 1 0 0 1 1 1v5a1 1 0 0 1-1 1H4a1 1 0 0 1-1-1v-5a1 1 0 0 1 1-1z";
        case Sign::Rename:  // pencil
            return "M21.174 6.812a1 1 0 0 0-3.986-3.987L3.842 16.174a2 2 0 0 0-.5.83l-1.321 4.352a.5.5 0 0 0 "
                   ".623.622l4.353-1.32a2 2 0 0 0 .83-.497zM15 5l4 4";
        case Sign::Remove:  // folder-minus
            return "M9 13h6M20 20a2 2 0 0 0 2-2V8a2 2 0 0 0-2-2h-7.9a2 2 0 0 1-1.69-.9L9.6 3.9A2 2 0 0 0 7.93 3H4a2 2 0 0 0-2 "
                   "2v13a2 2 0 0 0 2 2z";
        case Sign::Edit:  // settings-2
            return "M14 17H5M19 7h-9M14 17a3 3 0 1 0 6 0a3 3 0 1 0-6 0M4 7a3 3 0 1 0 6 0a3 3 0 1 0-6 0";
        case Sign::Close:  // x
            return "M18 6L6 18M6 6l12 12";
        case Sign::End:  // circle-slash
            return "M2 12a10 10 0 1 0 20 0a10 10 0 1 0-20 0M9 15l6-6";
        case Sign::Keep:  // pin
            return "M12 17v5M9 10.76a2 2 0 0 1-1.11 1.79l-1.78.9A2 2 0 0 0 5 15.24V16a1 1 0 0 0 1 1h12a1 1 0 0 0 1-1v-.76a2 2 0 0 "
                   "0-1.11-1.79l-1.78-.9A2 2 0 0 1 15 10.76V7a1 1 0 0 1 1-1 2 2 0 0 0 0-4H8a2 2 0 0 0 0 4 1 1 0 0 1 1 1z";
        case Sign::Settings:  // settings
            return "M12.22 2h-.44a2 2 0 0 0-2 2v.18a2 2 0 0 1-1 1.73l-.43.25a2 2 0 0 1-2 0l-.15-.08a2 2 0 0 0-2.73.73l-.22.38a2 2 0 0 0 "
                   ".73 2.73l.15.1a2 2 0 0 1 1 1.72v.51a2 2 0 0 1-1 1.74l-.15.09a2 2 0 0 0-.73 2.73l.22.38a2 2 0 0 0 2.73.73l.15-.08a2 "
                   "2 0 0 1 2 0l.43.25a2 2 0 0 1 1 1.73V20a2 2 0 0 0 2 2h.44a2 2 0 0 0 2-2v-.18a2 2 0 0 1 1-1.73l.43-.25a2 2 0 0 1 2 "
                   "0l.15.08a2 2 0 0 0 2.73-.73l.22-.39a2 2 0 0 0-.73-2.73l-.15-.08a2 2 0 0 1-1-1.74v-.5a2 2 0 0 1 1-1.74l.15-.09a2 2 0 "
                   "0 0 .73-2.73l-.22-.38a2 2 0 0 0-2.73-.73l-.15.08a2 2 0 0 1-2 0l-.43-.25a2 2 0 0 1-1-1.73V4a2 2 0 0 0-2-2z"
                   "M9 12a3 3 0 1 0 6 0a3 3 0 1 0-6 0";
        case Sign::None: break;
    }
    return "";
}

// Reads one number and what stands before it: "1-.67" is two of them.
float Number(const char*& at) {
    while (*at == ' ' || *at == ',') ++at;
    const bool minus = *at == '-';
    if (minus) ++at;
    float value = 0, part = 1;
    for (; *at >= '0' && *at <= '9'; ++at) value = value * 10 + (*at - '0');
    if (*at == '.')
        for (++at; *at >= '0' && *at <= '9'; ++at) value += (*at - '0') * (part /= 10);
    return minus ? -value : value;
}

bool Another(const char* at) {
    while (*at == ' ' || *at == ',') ++at;
    return *at == '-' || *at == '.' || (*at >= '0' && *at <= '9');
}

void Trace(const char* at, ID2D1GeometrySink* sink) {
    D2D1_POINT_2F here = {}, began = {};
    bool open = false;
    const auto end = [&](D2D1_FIGURE_END how) {
        if (open) sink->EndFigure(how);
        open = false;
    };
    while (*at) {
        const char kind = *at++;
        if (kind == ' ') continue;
        const bool relative = kind >= 'a';
        const auto point = [&] {
            const float x = Number(at), y = Number(at);
            return relative ? D2D1::Point2F(here.x + x, here.y + y) : D2D1::Point2F(x, y);
        };
        if (kind == 'z') {
            end(D2D1_FIGURE_END_CLOSED);
            here = began;
            continue;
        }
        bool first = kind == 'M' || kind == 'm';
        do {
            if (first) {
                end(D2D1_FIGURE_END_OPEN);
                here = began = point();
                sink->BeginFigure(here, D2D1_FIGURE_BEGIN_HOLLOW);
                open = true;
                first = false;
                continue;
            }
            switch (kind) {
                case 'M': case 'm': case 'L': case 'l': sink->AddLine(here = point()); break;
                case 'H': case 'h': here.x = relative ? here.x + Number(at) : Number(at); sink->AddLine(here); break;
                case 'V': case 'v': here.y = relative ? here.y + Number(at) : Number(at); sink->AddLine(here); break;
                case 'C': case 'c': {
                    const D2D1_POINT_2F a = point(), b = point(), c = point();
                    sink->AddBezier({a, b, c});
                    here = c;
                    break;
                }
                case 'A': case 'a': {
                    const float wide = Number(at), tall = Number(at), turned = Number(at);
                    const bool large = Number(at) != 0, clockwise = Number(at) != 0;
                    here = point();
                    sink->AddArc({here, {wide, tall}, turned, clockwise ? D2D1_SWEEP_DIRECTION_CLOCKWISE : D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE,
                                  large ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL});
                    break;
                }
                default: return end(D2D1_FIGURE_END_OPEN);  // not one of ours
            }
        } while (Another(at));
    }
    end(D2D1_FIGURE_END_OPEN);
}

}  // namespace

void DrawSign(ID2D1RenderTarget* target, Sign sign, float x, float y, float side, ID2D1Brush* brush) {
    const char* const path = PathOf(sign);
    if (!*path) return;
    ComPtr<ID2D1Factory> factory;
    target->GetFactory(&factory);
    ComPtr<ID2D1PathGeometry> geometry;
    ComPtr<ID2D1GeometrySink> sink;
    ComPtr<ID2D1StrokeStyle> round;
    HRESULT hr = factory->CreatePathGeometry(&geometry);
    if (SUCCEEDED(hr)) hr = geometry->Open(&sink);
    if (SUCCEEDED(hr)) {
        Trace(path, sink.Get());
        hr = sink->Close();
    }
    if (SUCCEEDED(hr))
        hr = factory->CreateStrokeStyle(D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND),
                                        nullptr, 0, &round);
    if (FAILED(hr)) return;
    D2D1_MATRIX_3X2_F was;
    target->GetTransform(&was);
    target->SetTransform(D2D1::Matrix3x2F::Scale(side / 24, side / 24) * D2D1::Matrix3x2F::Translation(x, y) * was);
    target->DrawGeometry(geometry.Get(), brush, 2.0f, round.Get());
    target->SetTransform(was);
}

}  // namespace tbf
