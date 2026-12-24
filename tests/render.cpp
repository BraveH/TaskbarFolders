// Draws a folder into a PNG file, as it would look on a given monitor. No window is shown.
//
//   render.exe <data> <appId> <out.png> [--scale 1.5] [--monitor 2560x1600] [--into 3,0]
//              [--scroll rows] [--select n] [--hover n] [--theme light|dark] [--accent RRGGBB]
//              [--taskbar-accent 1] [--side top|left|right] [--language ar] [--search text]
//              [--rename text] [--ask 1] [--notice 1] [--move n,before|n,-1,inside] [--running 1,4]
//              [--styled body,line,corner,plate]   beside a styled taskbar: 0 or AARRGGBB, and how round
#include <windows.h>

#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <string>

#include "../src/shell/look.h"
#include "../src/shell/panel.h"

int wmain(int argc, wchar_t** argv) {
    if (argc < 4) return wprintf(L"usage: render <data> <appId> <out.png> [options]\n"), 2;
    tbf::panel::Picture picture;
    bool light = false, accentOnTaskbar = false, hasAccent = false, contrast = false;
    BYTE palette[32] = {};
    tbf::Look look;
    for (int i = 4; i + 1 < argc; i += 2) {
        const std::wstring option = argv[i];
        const wchar_t* value = argv[i + 1];
        if (option == L"--scale") {
            picture.scale = static_cast<float>(_wtof(value));
        } else if (option == L"--monitor") {
            picture.monitor.cx = _wtoi(value);
            if (const wchar_t* by = wcschr(value, L'x')) picture.monitor.cy = _wtoi(by + 1);
        } else if (option == L"--into") {
            for (const wchar_t* at = value; at && *at; at = wcschr(at, L',') ? wcschr(at, L',') + 1 : nullptr)
                picture.into.push_back(_wtoi(at));
        } else if (option == L"--scroll") {
            picture.scrolledRows = static_cast<float>(_wtof(value));
        } else if (option == L"--select") {
            picture.selected = _wtoi(value);
        } else if (option == L"--hover") {
            picture.hover = _wtoi(value);
        } else if (option == L"--side") {
            picture.side = value;
        } else if (option == L"--language") {
            picture.language = value;
        } else if (option == L"--search") {
            picture.search = value;
        } else if (option == L"--rename") {
            picture.rename = value;
        } else if (option == L"--ask") {
            picture.ask = _wtoi(value) != 0;
        } else if (option == L"--notice") {
            picture.notice = _wtoi(value) != 0;
        } else if (option == L"--move") {
            swscanf_s(value, L"%d,%d,%d", &picture.moving, &picture.before, &picture.inside);
        } else if (option == L"--running") {
            for (const wchar_t* at = value; at && *at; at = wcschr(at, L',') ? wcschr(at, L',') + 1 : nullptr)
                picture.running.push_back(_wtoi(at));
        } else if (option == L"--styled") {
            unsigned long body = 0, line = 0;
            look.styled = swscanf_s(value, L"%lx,%lx,%f,%f", &body, &line, &look.corner, &look.plate) == 4;
            if (!look.styled) return wprintf(L"--styled wants four values\n"), 2;
            look.body = body;
            look.line = line;
        } else if (option == L"--theme") {
            light = wcscmp(value, L"light") == 0;
        } else if (option == L"--contrast") {  // as Windows' "Night sky"
            contrast = _wtoi(value) != 0;
        } else if (option == L"--taskbar-accent") {
            accentOnTaskbar = _wtoi(value) != 0;
        } else if (option == L"--accent") {  // every shade the one colour
            const unsigned long color = wcstoul(value, nullptr, 16);
            for (int shade = 0; shade < 8; ++shade) {
                palette[4 * shade] = static_cast<BYTE>(color >> 16);
                palette[4 * shade + 1] = static_cast<BYTE>(color >> 8);
                palette[4 * shade + 2] = static_cast<BYTE>(color);
            }
            hasAccent = true;
        } else {
            return wprintf(L"unknown option %s\n", option.c_str()), 2;
        }
    }
    picture.colours = contrast ? tbf::ContrastTheme(RGB(0, 0, 0), RGB(255, 255, 255), RGB(214, 180, 253), RGB(43, 43, 43))
                               : tbf::MakeTheme(light, accentOnTaskbar, hasAccent ? palette : nullptr);
    picture.colours = tbf::StyledTheme(picture.colours, look, tbf::Told(look, picture.colours));
    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) return 1;
    const bool drawn = tbf::panel::RenderPng(argv[3], argv[1], argv[2], picture);
    CoUninitialize();
    wprintf(drawn ? L"wrote %s\n" : L"could not draw %s\n", argv[3]);
    return drawn ? 0 : 1;
}
