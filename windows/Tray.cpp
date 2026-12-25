#include "pch.h"
#include "Tray.hpp"
#include "Storage.hpp"
#include <objidl.h>
using std::max;
using std::min;
#include <gdiplus.h>

void Tray::change_icon(HWND window, int index, bool running, bool proxy) {
    using namespace Gdiplus;
    GdiplusStartupInput input;
    ULONG_PTR token{};
    if (GdiplusStartup(&token, &input, nullptr) != Ok) return;
    struct Shutdown {
        ULONG_PTR token;
        ~Shutdown() { GdiplusShutdown(token); }
    } shutdown{token};

    auto path = clashy::bundled_core().parent_path().parent_path() / icon_files.at(index);
    Bitmap source(path.c_str());
    if (source.GetLastStatus() != Ok) return;
    if (!app_icon || index != last_key / 4) {
        HICON icon{};
        if (source.GetHICON(&icon) == Ok) {
            SendMessageW(window, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(icon));
            SendMessageW(window, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(icon));
            if (app_icon) DestroyIcon(app_icon);
            app_icon = icon;
        }
    }
    Bitmap image(64, 64, PixelFormat32bppARGB);
    {
        Graphics g(&image);
        g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        g.DrawImage(&source, 0, 0, 64, 64);
        SolidBrush outline(Color(255, 255, 255));
        SolidBrush fill(running ? Color(16, 150, 87) : proxy ? Color(189, 54, 40) : Color(100, 109, 124));
        g.FillEllipse(&outline, 30, 30, 34, 34);
        g.FillEllipse(&fill, 33, 33, 28, 28);
        if (proxy) {
            Pen pen(Color(255, 255, 255), 4.0f);
            if (running) {
                g.DrawLine(&pen, 38, 47, 45, 53);
                g.DrawLine(&pen, 45, 53, 55, 41);
            } else {
                g.DrawLine(&pen, 47, 38, 47, 49);
                g.DrawLine(&pen, 47, 52, 47, 56);
            }
        }
    }
    HICON icon{};
    if (image.GetHICON(&icon) == Ok) {
        if (status_icon) DestroyIcon(status_icon);
        status_icon = icon;
    }
}
