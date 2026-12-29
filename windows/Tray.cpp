#include "pch.h"
#include "Tray.hpp"
#include "Storage.hpp"
#include <objidl.h>
using std::max;
using std::min;
#include <gdiplus.h>

static void draw_tun_badge(Gdiplus::Graphics& g, bool proxy) {
    using namespace Gdiplus;
    auto saved = g.Save();
    g.TranslateTransform(9.0f, proxy ? 0.0f : 9.0f);
    GraphicsPath tile;
    tile.AddArc(0, 0, 4, 4, 180, 90);
    tile.AddArc(3, 0, 4, 4, 270, 90);
    tile.AddArc(3, 3, 4, 4, 0, 90);
    tile.AddArc(0, 3, 4, 4, 90, 90);
    tile.CloseFigure();
    Pen clear(Color(0, 0, 0, 0), 2);
    g.SetCompositingMode(CompositingModeSourceCopy);
    g.DrawPath(&clear, &tile);
    g.SetCompositingMode(CompositingModeSourceOver);
    SolidBrush purple(Color(125, 84, 215));
    g.FillPath(&purple, &tile);
    Pen white(Color(255, 255, 255), 1.5f);
    white.SetLineCap(LineCapRound, LineCapRound, DashCapRound);
    g.DrawLine(&white, 1.75f, 2.0f, 5.25f, 2.0f);
    g.DrawLine(&white, 3.5f, 2.0f, 3.5f, 5.25f);
    g.Restore(saved);
}

static void draw_badge(Gdiplus::Graphics& g, bool running, bool proxy, bool tun) {
    using namespace Gdiplus;
    if (tun) {
        draw_tun_badge(g, proxy);
        if (!proxy) return;
    }
    int diameter = !proxy ? 7 : tun ? 8 : 9;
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
        float center = 16 - diameter / 2.0f;
        PointF const points[]{{center - 2.25f, center - 0.25f}, {center - 0.5f, center + 1.5f},
                              {center + 2.25f, center - 1.25f}};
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
    // Supersample the artwork and badges together, even at the smallest tray size.
    int size = key.size * 2;
    Bitmap canvas(size, size, PixelFormat32bppARGB);
    {
        Graphics g(&canvas);
        g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        g.SetPixelOffsetMode(PixelOffsetModeHalf);
        float scale = size / 16.0f;
        g.ScaleTransform(scale, scale);
        // Keep the face visible to the left of the stacked badges.
        if (key.tun && key.proxy) g.DrawImage(&source, -1, 1, 14, 14);
        else g.DrawImage(&source, -1, -1, 17, 17);
        draw_badge(g, key.running, key.proxy, key.tun);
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
