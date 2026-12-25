#include "pch.h"
#include "Tray.hpp"
#include "Storage.hpp"
#include <objidl.h>
using std::max;
using std::min;
#include <gdiplus.h>

static void draw_badge(Gdiplus::Graphics& g, bool running, bool proxy) {
    using namespace Gdiplus;
    int diameter = proxy ? 8 : 6;
    int offset = 16 - diameter;
    // Let the taskbar show through the gap around the badge in either theme.
    SolidBrush clear(Color(0, 0, 0, 0));
    g.SetCompositingMode(CompositingModeSourceCopy);
    g.FillEllipse(&clear, offset - 1, offset - 1, diameter + 2, diameter + 2);
    g.SetCompositingMode(CompositingModeSourceOver);

    SolidBrush fill(running ? Color(48, 203, 113) : proxy ? Color(215, 48, 48) : Color(132, 143, 161));
    g.FillEllipse(&fill, offset, offset, diameter, diameter);
    if (!proxy) return;

    if (running) {
        Pen check(Color(8, 51, 30), 1.4f);
        check.SetLineCap(LineCapRound, LineCapRound, DashCapRound);
        check.SetLineJoin(LineJoinRound);
        PointF const points[]{{9.8f, 12.0f}, {11.3f, 13.5f}, {14.2f, 10.5f}};
        g.DrawLines(&check, points, 3);
    } else {
        SolidBrush white(Color(255, 255, 255));
        Pen stroke(&white, 1.5f);
        stroke.SetLineCap(LineCapRound, LineCapRound, DashCapRound);
        g.DrawLine(&stroke, 12.0f, 9.9f, 12.0f, 11.9f);
        g.FillEllipse(&white, 11.2f, 13.0f, 1.6f, 1.6f);
    }
}

void Tray::change_icon(HWND window, IconKey key) {
    using namespace Gdiplus;
    GdiplusStartupInput input;
    ULONG_PTR token{};
    if (GdiplusStartup(&token, &input, nullptr) != Ok) return;
    struct Shutdown {
        ULONG_PTR token;
        ~Shutdown() { GdiplusShutdown(token); }
    } shutdown{token};

    auto path = clashy::bundled_core().parent_path().parent_path() / icon_files.at(key.index);
    Bitmap source(path.c_str());
    if (source.GetLastStatus() != Ok) return;
    if (!app_icon || key.index != last_key.index) {
        HICON icon{};
        if (source.GetHICON(&icon) == Ok) {
            SendMessageW(window, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(icon));
            SendMessageW(window, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(icon));
            if (app_icon) DestroyIcon(app_icon);
            app_icon = icon;
        }
    }
    Bitmap image(key.size, key.size, PixelFormat32bppARGB);
    {
        Graphics g(&image);
        g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        g.SetPixelOffsetMode(PixelOffsetModeHalf);
        float scale = key.size / 16.0f;
        g.ScaleTransform(scale, scale);
        g.DrawImage(&source, 0, 0, 15, 15);
        draw_badge(g, key.running, key.proxy);
    }
    HICON icon{};
    if (image.GetHICON(&icon) == Ok) {
        if (status_icon) DestroyIcon(status_icon);
        status_icon = icon;
        last_key = key;
    }
}
