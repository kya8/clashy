#include "pch.h"
#include "Tray.hpp"
#include "Storage.hpp"
#include <objidl.h>
using std::max;
using std::min;
#include <gdiplus.h>

static void draw_badge(Gdiplus::Graphics& g, bool running, bool proxy) {
    using namespace Gdiplus;
    int diameter = proxy ? 9 : 7;
    int offset = 16 - diameter;
    // Let the taskbar show through the gap around the badge in either theme.
    SolidBrush clear(Color(0, 0, 0, 0));
    g.SetCompositingMode(CompositingModeSourceCopy);
    g.FillEllipse(&clear, offset - 1, offset - 1, diameter + 2, diameter + 2);
    g.SetCompositingMode(CompositingModeSourceOver);

    SolidBrush fill(running ? Color(21, 161, 15) : proxy ? Color(215, 48, 48) : Color(132, 143, 161));
    g.FillEllipse(&fill, offset, offset, diameter, diameter);
    if (!proxy) return;

    SolidBrush white(Color(255, 255, 255));
    Pen stroke(&white, 1.35f);
    if (running) {
        PointF const points[]{{9.25f, 11.25f}, {11.0f, 13.0f}, {13.75f, 10.25f}};
        g.DrawLines(&stroke, points, 3);
    } else {
        stroke.SetLineCap(LineCapRound, LineCapRound, DashCapRound);
        g.DrawLine(&stroke, 11.5f, 9.0f, 11.5f, 11.5f);
        g.FillEllipse(&white, 10.75f, 12.75f, 1.5f, 1.5f);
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
    // Supersample the cutout and check mark together, even at the smallest tray size.
    int size = key.size * 2;
    Bitmap canvas(size, size, PixelFormat32bppARGB);
    {
        Graphics g(&canvas);
        g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        g.SetPixelOffsetMode(PixelOffsetModeHalf);
        float scale = size / 16.0f;
        g.ScaleTransform(scale, scale);
        // Use the artwork's transparent padding to make room for the badge.
        g.DrawImage(&source, -1, -1, 17, 17);
        draw_badge(g, key.running, key.proxy);
    }
    Bitmap image(key.size, key.size, PixelFormat32bppARGB);
    {
        Graphics g(&image);
        g.SetInterpolationMode(InterpolationModeBilinear);
        g.SetPixelOffsetMode(PixelOffsetModeHalf);
        g.DrawImage(&canvas, 0, 0, key.size, key.size);
    }
    HICON icon{};
    if (image.GetHICON(&icon) == Ok) {
        if (status_icon) DestroyIcon(status_icon);
        status_icon = icon;
        last_key = key;
    }
}
