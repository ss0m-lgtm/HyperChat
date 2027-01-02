#pragma once
#define NOMINMAX
#include <windows.h>
#include <dwmapi.h>
#include <gdiplus.h>
#include <shlobj.h>
#include <commdlg.h>

#include "emoji_render.hpp"
#include "hw_detect.hpp"

#include <algorithm>
#include <cmath>
#include <string>

namespace hc {

using Gdiplus::Color;
using Gdiplus::Graphics;
using Gdiplus::GraphicsPath;
using Gdiplus::Pen;
using Gdiplus::RectF;
using Gdiplus::SolidBrush;

struct Theme {
    bool is_dark = true;
    bool rounded_aa = true;
    bool rich_surfaces = true;
    Color bg_main;
    Color bg_sidebar;
    Color bg_surface;
    Color bg_surface_hover;
    Color bg_surface_active;
    Color bg_user_bubble;
    Color bg_code;
    Color bg_popover;
    Color border;
    Color border_strong;
    Color text_primary;
    Color text_secondary;
    Color text_muted;
    Color accent_blue;
    Color accent_amber;
    Color accent_green;
    Color accent_red;
    Color send_btn_bg;
    Color send_btn_fg;
    COLORREF win_bg_edit;
    COLORREF win_fg_edit;

    static Theme make(const std::string& mode, const std::string& accent = "blue",
                      bool rounded_aa_on = true, bool rich_surfaces_on = true) {
        bool dark = true;
        if (mode == "light") {
            dark = false;
        } else if (mode == "system") {
            DWORD val = 0, sz = sizeof(val);
            if (RegGetValueW(HKEY_CURRENT_USER,
                L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &val, &sz) == ERROR_SUCCESS) {
                dark = (val == 0);
            }
        }
        Theme t;
        t.is_dark = dark;
        t.rounded_aa = rounded_aa_on;
        t.rich_surfaces = rich_surfaces_on;
        if (dark) {
            // Exact 1:1 Llama Chat Dark Charcoal palette from screenshots
            t.bg_main           = Color(255, 10, 10, 10);     // #0A0A0A
            t.bg_sidebar        = Color(255, 18, 18, 18);     // #121212
            t.bg_surface        = Color(255, 24, 24, 24);     // #181818
            t.bg_surface_hover  = Color(255, 34, 34, 34);     // #222222
            t.bg_surface_active = Color(255, 38, 38, 38);     // #262626
            t.bg_user_bubble    = Color(255, 36, 36, 36);     // #242424
            t.bg_code           = Color(255, 20, 20, 22);     // #141416
            t.bg_popover        = Color(255, 20, 20, 20);     // #141414
            t.border            = Color(255, 42, 42, 42);     // #2A2A2A
            t.border_strong     = Color(255, 64, 64, 64);     // #404040
            t.text_primary      = Color(255, 242, 242, 242);  // #F2F2F2
            t.text_secondary    = Color(255, 180, 180, 180);  // #B4B4B4
            t.text_muted        = Color(255, 128, 128, 128);  // #808080
            t.accent_blue       = Color(255, 45, 127, 249);   // #2D7FF9 (iOS toggle blue)
            t.accent_amber      = Color(255, 245, 158, 11);   // #F59E0B (80% context warning)
            t.accent_green      = Color(255, 34, 197, 94);    // #22C55E
            t.accent_red        = Color(255, 239, 68, 68);    // #EF4444
            t.send_btn_bg       = Color(255, 130, 130, 130);  // #828282 (pill arrow circle)
            t.send_btn_fg       = Color(255, 16, 16, 16);
            t.win_bg_edit       = RGB(24, 24, 24);
            t.win_fg_edit       = RGB(242, 242, 242);
        } else {
            t.bg_main           = Color(255, 250, 250, 250);
            t.bg_sidebar        = Color(255, 240, 240, 242);
            t.bg_surface        = Color(255, 255, 255, 255);
            t.bg_surface_hover  = Color(255, 232, 232, 236);
            t.bg_surface_active = Color(255, 224, 224, 230);
            t.bg_user_bubble    = Color(255, 235, 235, 240);
            t.bg_code           = Color(255, 242, 242, 245);
            t.bg_popover        = Color(255, 255, 255, 255);
            t.border            = Color(255, 214, 214, 220);
            t.border_strong     = Color(255, 180, 180, 190);
            t.text_primary      = Color(255, 20, 20, 22);
            t.text_secondary    = Color(255, 72, 72, 78);
            t.text_muted        = Color(255, 120, 120, 128);
            t.accent_blue       = Color(255, 37, 99, 235);
            t.accent_amber      = Color(255, 217, 119, 6);
            t.accent_green      = Color(255, 22, 163, 74);
            t.accent_red        = Color(255, 220, 38, 38);
            t.send_btn_bg       = Color(255, 30, 30, 34);
            t.send_btn_fg       = Color(255, 255, 255, 255);
            t.win_bg_edit       = RGB(255, 255, 255);
            t.win_fg_edit       = RGB(20, 20, 22);
        }
        if (accent == "purple")       t.accent_blue = dark ? Color(255, 139, 92, 246) : Color(255, 124, 58, 237);
        else if (accent == "emerald") t.accent_blue = dark ? Color(255, 16, 185, 129) : Color(255, 5, 150, 105);
        else if (accent == "amber")   t.accent_blue = dark ? Color(255, 245, 158, 11) : Color(255, 217, 119, 6);
        else if (accent == "crimson") t.accent_blue = dark ? Color(255, 239, 68, 68)  : Color(255, 220, 38, 38);
        else if (accent == "mono")    t.accent_blue = dark ? Color(255, 212, 212, 216): Color(255, 63, 63, 70);
        return t;
    }
};

inline void apply_render_quality(Graphics& g, bool rounded_aa) {
    g.SetCompositingQuality(Gdiplus::CompositingQualityHighSpeed);
    g.SetInterpolationMode(Gdiplus::InterpolationModeNearestNeighbor);
    if (rounded_aa) {
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);
    } else {
        g.SetSmoothingMode(Gdiplus::SmoothingModeHighSpeed);
        g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighSpeed);
        g.SetTextRenderingHint(Gdiplus::TextRenderingHintSystemDefault);
    }
}

inline void fast_fill_rect_gdi(HDC hdc, int x, int y, int w, int h, COLORREF col) {
    if (w <= 0 || h <= 0) return;
    RECT rc{x, y, x + w, y + h};
    COLORREF prev = SetBkColor(hdc, col);
    ExtTextOutW(hdc, 0, 0, ETO_OPAQUE, &rc, nullptr, 0, nullptr);
    SetBkColor(hdc, prev);
}

inline void trim_app_memory() {
    SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1);
}

inline void apply_dark_titlebar(HWND hwnd, bool dark) {
    BOOL val = dark ? TRUE : FALSE;
    DwmSetWindowAttribute(hwnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &val, sizeof(val));
}

inline void add_round_rect(GraphicsPath& path, float x, float y, float w, float h, float r) {
    float d = std::min(r * 2.0f, std::min(w, h));
    if (d <= 0.5f) {
        path.AddRectangle(RectF(x, y, w, h));
        return;
    }
    path.AddArc(x, y, d, d, 180.0f, 90.0f);
    path.AddArc(x + w - d, y, d, d, 270.0f, 90.0f);
    path.AddArc(x + w - d, y + h - d, d, d, 0.0f, 90.0f);
    path.AddArc(x, y + h - d, d, d, 90.0f, 90.0f);
    path.CloseFigure();
}

inline GraphicsPath*& round_rect_tl_ptr() {
    thread_local GraphicsPath* p = nullptr;
    return p;
}

inline GraphicsPath& build_round_rect_tl(float x, float y, float w, float h, float r) {
    auto*& p = round_rect_tl_ptr();
    if (!p) p = new GraphicsPath();
    p->Reset();
    add_round_rect(*p, x, y, w, h, r);
    return *p;
}

inline void clear_ui_theme_caches() {
    auto*& p = round_rect_tl_ptr();
    if (p) { delete p; p = nullptr; }
    EmojiAtlas::instance().clear();
}

inline void fill_round_rect(Graphics& g, float x, float y, float w, float h, float r, Color fill) {
    SolidBrush br(fill);
    if (r <= 0.5f) {
        g.FillRectangle(&br, x, y, w, h);
        return;
    }
    g.FillPath(&br, &build_round_rect_tl(x, y, w, h, r));
}

inline void stroke_round_rect(Graphics& g, float x, float y, float w, float h, float r, Color stroke, float width = 1.0f) {
    Pen pen(stroke, width);
    if (r <= 0.5f) {
        g.DrawRectangle(&pen, x, y, w, h);
        return;
    }
    g.DrawPath(&pen, &build_round_rect_tl(x, y, w, h, r));
}

inline void fill_stroke_round_rect(Graphics& g, float x, float y, float w, float h, float r, Color fill, Color stroke, float width = 1.0f) {
    SolidBrush br(fill);
    Pen pen(stroke, width);
    if (r <= 0.5f) {
        g.FillRectangle(&br, x, y, w, h);
        g.DrawRectangle(&pen, x, y, w, h);
        return;
    }
    GraphicsPath& path = build_round_rect_tl(x, y, w, h, r);
    g.FillPath(&br, &path);
    g.DrawPath(&pen, &path);
}

inline void fill_surface_rect(Graphics& g, float x, float y, float w, float h, float r, Color fill, const Theme& t) {
    fill_round_rect(g, x, y, w, h, t.rounded_aa ? r : 0.0f, fill);
}

inline void stroke_surface_rect(Graphics& g, float x, float y, float w, float h, float r, Color stroke, const Theme& t, float width = 1.0f) {
    stroke_round_rect(g, x, y, w, h, t.rounded_aa ? r : 0.0f, stroke, width);
}

inline void fill_stroke_surface_rect(Graphics& g, float x, float y, float w, float h, float r, Color fill, Color stroke, const Theme& t, float width = 1.0f) {
    fill_stroke_round_rect(g, x, y, w, h, t.rounded_aa ? r : 0.0f, fill, stroke, width);
}

inline void draw_toggle_switch(Graphics& g, float x, float y, bool on, const Theme& t) {
    const float w = 38.0f, h = 21.0f;
    Color bg = on ? t.accent_blue : Color(255, t.is_dark ? 54 : 195, t.is_dark ? 54 : 195, t.is_dark ? 58 : 200);
    fill_round_rect(g, x, y, w, h, h * 0.5f, bg);
    float knob_d = 15.0f;
    float kx = on ? (x + w - knob_d - 3.0f) : (x + 3.0f);
    float ky = y + 3.0f;
    SolidBrush kb(Color(255, 255, 255, 255));
    g.FillEllipse(&kb, kx, ky, knob_d, knob_d);
}

inline void draw_context_ring(Graphics& g, float cx, float cy, float radius, float frac, const Theme& t) {
    float d = radius * 2.0f;
    Pen track(Color(255, t.is_dark ? 58 : 205, t.is_dark ? 58 : 205, t.is_dark ? 62 : 210), 2.0f);
    g.DrawEllipse(&track, cx - radius, cy - radius, d, d);
    if (frac > 0.005f) {
        float clamped = std::min(1.0f, std::max(0.0f, frac));
        Color col = (clamped >= 0.78f) ? t.accent_amber : t.accent_blue;
        Pen arc(col, 2.2f);
        g.DrawArc(&arc, cx - radius, cy - radius, d, d, -90.0f, clamped * 360.0f);
    }
}

inline void draw_lightning_logo(Graphics& g, float x, float y, float sz, Color col) {
    Gdiplus::PointF pts[6] = {
        {x + sz * 0.56f, y + sz * 0.06f},
        {x + sz * 0.18f, y + sz * 0.55f},
        {x + sz * 0.48f, y + sz * 0.55f},
        {x + sz * 0.40f, y + sz * 0.94f},
        {x + sz * 0.82f, y + sz * 0.44f},
        {x + sz * 0.52f, y + sz * 0.44f},
    };
    SolidBrush br(col);
    g.FillPolygon(&br, pts, 6);
}

// Crisp Lucide-style vector icons (zero missing-glyph tofu boxes in GDI+!)
inline void draw_icon(Graphics& g, const std::string& name, float x, float y, float s, Color col) {
    Pen p(col, 1.45f);
    p.SetLineCap(Gdiplus::LineCapRound, Gdiplus::LineCapRound, Gdiplus::DashCapFlat);
    p.SetLineJoin(Gdiplus::LineJoinRound);

    if (name == "plus") {
        g.DrawLine(&p, x + s * 0.5f, y + s * 0.18f, x + s * 0.5f, y + s * 0.82f);
        g.DrawLine(&p, x + s * 0.18f, y + s * 0.5f, x + s * 0.82f, y + s * 0.5f);
    } else if (name == "search") {
        g.DrawEllipse(&p, x + s * 0.14f, y + s * 0.14f, s * 0.54f, s * 0.54f);
        g.DrawLine(&p, x + s * 0.62f, y + s * 0.62f, x + s * 0.86f, y + s * 0.86f);
    } else if (name == "settings" || name == "sliders") {
        // 3 vertical sliders like Screenshot 6 General icon
        float xs[3] = {x + s * 0.22f, x + s * 0.50f, x + s * 0.78f};
        float ks[3] = {y + s * 0.62f, y + s * 0.34f, y + s * 0.58f};
        for (int i = 0; i < 3; ++i) {
            g.DrawLine(&p, xs[i], y + s * 0.16f, xs[i], y + s * 0.84f);
            g.DrawLine(&p, xs[i] - s * 0.08f, ks[i], xs[i] + s * 0.08f, ks[i]);
        }
    } else if (name == "gear") {
        g.DrawEllipse(&p, x + s * 0.32f, y + s * 0.32f, s * 0.36f, s * 0.36f);
        g.DrawEllipse(&p, x + s * 0.16f, y + s * 0.16f, s * 0.68f, s * 0.68f);
    } else if (name == "chat") {
        GraphicsPath path;
        add_round_rect(path, x + s * 0.14f, y + s * 0.16f, s * 0.72f, s * 0.56f, s * 0.14f);
        g.DrawPath(&p, &path);
        g.DrawLine(&p, x + s * 0.26f, y + s * 0.72f, x + s * 0.16f, y + s * 0.86f);
    } else if (name == "models") {
        // Isometric cube (exact match to Screenshot 10 Models icon)
        float cx = x + s * 0.50f;
        Gdiplus::PointF top[4] = {
            {cx, y + s * 0.12f}, {x + s * 0.84f, y + s * 0.30f},
            {cx, y + s * 0.48f}, {x + s * 0.16f, y + s * 0.30f}
        };
        g.DrawPolygon(&p, top, 4);
        g.DrawLine(&p, x + s * 0.16f, y + s * 0.30f, x + s * 0.16f, y + s * 0.70f);
        g.DrawLine(&p, x + s * 0.84f, y + s * 0.30f, x + s * 0.84f, y + s * 0.70f);
        g.DrawLine(&p, cx, y + s * 0.48f, cx, y + s * 0.88f);
        g.DrawLine(&p, x + s * 0.16f, y + s * 0.70f, cx, y + s * 0.88f);
        g.DrawLine(&p, x + s * 0.84f, y + s * 0.70f, cx, y + s * 0.88f);
    } else if (name == "agent" || name == "bolt") {
        draw_lightning_logo(g, x, y, s, col);
    } else if (name == "mcp") {
        // Plug / connector icon
        g.DrawLine(&p, x + s * 0.22f, y + s * 0.78f, x + s * 0.44f, y + s * 0.56f);
        g.DrawLine(&p, x + s * 0.56f, y + s * 0.44f, x + s * 0.78f, y + s * 0.22f);
        g.DrawEllipse(&p, x + s * 0.34f, y + s * 0.34f, s * 0.32f, s * 0.32f);
    } else if (name == "voice") {
        // Microphone icon (exact match to Screenshot 14)
        GraphicsPath cap;
        add_round_rect(cap, x + s * 0.36f, y + s * 0.14f, s * 0.28f, s * 0.44f, s * 0.14f);
        g.DrawPath(&p, &cap);
        g.DrawArc(&p, x + s * 0.24f, y + s * 0.30f, s * 0.52f, s * 0.40f, 0.0f, 180.0f);
        g.DrawLine(&p, x + s * 0.50f, y + s * 0.70f, x + s * 0.50f, y + s * 0.86f);
        g.DrawLine(&p, x + s * 0.34f, y + s * 0.86f, x + s * 0.66f, y + s * 0.86f);
    } else if (name == "data") {
        // Database cylinder icon
        g.DrawEllipse(&p, x + s * 0.20f, y + s * 0.14f, s * 0.60f, s * 0.22f);
        g.DrawLine(&p, x + s * 0.20f, y + s * 0.25f, x + s * 0.20f, y + s * 0.76f);
        g.DrawLine(&p, x + s * 0.80f, y + s * 0.25f, x + s * 0.80f, y + s * 0.76f);
        g.DrawArc(&p, x + s * 0.20f, y + s * 0.40f, s * 0.60f, s * 0.20f, 0.0f, 180.0f);
        g.DrawArc(&p, x + s * 0.20f, y + s * 0.65f, s * 0.60f, s * 0.20f, 0.0f, 180.0f);
    } else if (name == "dev") {
        // < > chevrons
        g.DrawLine(&p, x + s * 0.36f, y + s * 0.26f, x + s * 0.14f, y + s * 0.50f);
        g.DrawLine(&p, x + s * 0.14f, y + s * 0.50f, x + s * 0.36f, y + s * 0.74f);
        g.DrawLine(&p, x + s * 0.64f, y + s * 0.26f, x + s * 0.86f, y + s * 0.50f);
        g.DrawLine(&p, x + s * 0.86f, y + s * 0.50f, x + s * 0.64f, y + s * 0.74f);
    } else if (name == "clip") {
        // Paperclip
        GraphicsPath cp;
        add_round_rect(cp, x + s * 0.28f, y + s * 0.16f, s * 0.44f, s * 0.68f, s * 0.20f);
        g.DrawPath(&p, &cp);
    } else if (name == "monitor") {
        g.DrawRectangle(&p, x + s * 0.14f, y + s * 0.18f, s * 0.72f, s * 0.48f);
        g.DrawLine(&p, x + s * 0.34f, y + s * 0.82f, x + s * 0.66f, y + s * 0.82f);
        g.DrawLine(&p, x + s * 0.50f, y + s * 0.66f, x + s * 0.50f, y + s * 0.82f);
    } else if (name == "sun") {
        g.DrawEllipse(&p, x + s * 0.32f, y + s * 0.32f, s * 0.36f, s * 0.36f);
        g.DrawLine(&p, x + s * 0.50f, y + s * 0.10f, x + s * 0.50f, y + s * 0.22f);
        g.DrawLine(&p, x + s * 0.50f, y + s * 0.78f, x + s * 0.50f, y + s * 0.90f);
        g.DrawLine(&p, x + s * 0.10f, y + s * 0.50f, x + s * 0.22f, y + s * 0.50f);
        g.DrawLine(&p, x + s * 0.78f, y + s * 0.50f, x + s * 0.90f, y + s * 0.50f);
    } else if (name == "moon") {
        g.DrawArc(&p, x + s * 0.18f, y + s * 0.18f, s * 0.64f, s * 0.64f, 40.0f, 250.0f);
    } else if (name == "sparkle") {
        float cx = x + s * 0.50f, cy = y + s * 0.50f;
        g.DrawLine(&p, cx, y + s * 0.12f, cx, y + s * 0.88f);
        g.DrawLine(&p, x + s * 0.12f, cy, x + s * 0.88f, cy);
        g.DrawLine(&p, x + s * 0.25f, y + s * 0.25f, x + s * 0.75f, y + s * 0.75f);
        g.DrawLine(&p, x + s * 0.75f, y + s * 0.25f, x + s * 0.25f, y + s * 0.75f);
    } else if (name == "globe") {
        g.DrawEllipse(&p, x + s * 0.14f, y + s * 0.14f, s * 0.72f, s * 0.72f);
        g.DrawLine(&p, x + s * 0.14f, y + s * 0.50f, x + s * 0.86f, y + s * 0.50f);
        g.DrawEllipse(&p, x + s * 0.32f, y + s * 0.14f, s * 0.36f, s * 0.72f);
    } else if (name == "vision") {
        GraphicsPath vf;
        add_round_rect(vf, x + s * 0.12f, y + s * 0.16f, s * 0.76f, s * 0.68f, s * 0.14f);
        g.DrawPath(&p, &vf);
        g.DrawEllipse(&p, x + s * 0.26f, y + s * 0.30f, s * 0.16f, s * 0.16f);
        g.DrawLine(&p, x + s * 0.18f, y + s * 0.72f, x + s * 0.44f, y + s * 0.50f);
        g.DrawLine(&p, x + s * 0.44f, y + s * 0.50f, x + s * 0.60f, y + s * 0.64f);
        g.DrawLine(&p, x + s * 0.60f, y + s * 0.64f, x + s * 0.74f, y + s * 0.46f);
        g.DrawLine(&p, x + s * 0.74f, y + s * 0.46f, x + s * 0.84f, y + s * 0.66f);
    } else if (name == "film") {
        GraphicsPath fp;
        add_round_rect(fp, x + s * 0.12f, y + s * 0.18f, s * 0.76f, s * 0.64f, s * 0.12f);
        g.DrawPath(&p, &fp);
        Gdiplus::PointF tri[3] = {
            {x + s * 0.42f, y + s * 0.34f},
            {x + s * 0.42f, y + s * 0.66f},
            {x + s * 0.68f, y + s * 0.50f}
        };
        SolidBrush tb(col);
        g.FillPolygon(&tb, tri, 3);
    } else if (name == "mic") {
        GraphicsPath cap;
        add_round_rect(cap, x + s * 0.36f, y + s * 0.14f, s * 0.28f, s * 0.44f, s * 0.14f);
        g.DrawPath(&p, &cap);
        g.DrawArc(&p, x + s * 0.22f, y + s * 0.28f, s * 0.56f, s * 0.42f, 0.0f, 180.0f);
        g.DrawLine(&p, x + s * 0.50f, y + s * 0.70f, x + s * 0.50f, y + s * 0.86f);
        g.DrawLine(&p, x + s * 0.34f, y + s * 0.86f, x + s * 0.66f, y + s * 0.86f);
    } else if (name == "speaker") {
        Gdiplus::PointF poly[6] = {
            {x + s * 0.18f, y + s * 0.38f}, {x + s * 0.34f, y + s * 0.38f},
            {x + s * 0.54f, y + s * 0.20f}, {x + s * 0.54f, y + s * 0.80f},
            {x + s * 0.34f, y + s * 0.62f}, {x + s * 0.18f, y + s * 0.62f}
        };
        g.DrawPolygon(&p, poly, 6);
        g.DrawArc(&p, x + s * 0.44f, y + s * 0.32f, s * 0.26f, s * 0.36f, -55.0f, 110.0f);
        g.DrawArc(&p, x + s * 0.48f, y + s * 0.20f, s * 0.38f, s * 0.60f, -55.0f, 110.0f);
    } else if (name == "stop") {
        SolidBrush sb(col);
        fill_round_rect(g, x + s * 0.24f, y + s * 0.24f, s * 0.52f, s * 0.52f, s * 0.10f, col);
    } else if (name == "branch") {
        g.DrawEllipse(&p, x + s * 0.18f, y + s * 0.14f, s * 0.20f, s * 0.20f);
        g.DrawEllipse(&p, x + s * 0.18f, y + s * 0.66f, s * 0.20f, s * 0.20f);
        g.DrawEllipse(&p, x + s * 0.62f, y + s * 0.24f, s * 0.20f, s * 0.20f);
        g.DrawLine(&p, x + s * 0.28f, y + s * 0.34f, x + s * 0.28f, y + s * 0.66f);
        g.DrawLine(&p, x + s * 0.72f, y + s * 0.44f, x + s * 0.72f, y + s * 0.54f);
        g.DrawLine(&p, x + s * 0.72f, y + s * 0.54f, x + s * 0.28f, y + s * 0.54f);
    } else if (name == "folder") {
        GraphicsPath fp;
        fp.AddLine(x + s * 0.12f, y + s * 0.28f, x + s * 0.40f, y + s * 0.28f);
        fp.AddLine(x + s * 0.40f, y + s * 0.28f, x + s * 0.48f, y + s * 0.38f);
        fp.AddLine(x + s * 0.48f, y + s * 0.38f, x + s * 0.88f, y + s * 0.38f);
        fp.AddLine(x + s * 0.88f, y + s * 0.38f, x + s * 0.88f, y + s * 0.78f);
        fp.AddLine(x + s * 0.88f, y + s * 0.78f, x + s * 0.12f, y + s * 0.78f);
        fp.CloseFigure();
        g.DrawPath(&p, &fp);
    } else if (name == "wifi_off") {
        g.DrawArc(&p, x + s * 0.14f, y + s * 0.24f, s * 0.72f, s * 0.60f, 220.0f, 100.0f);
        g.DrawArc(&p, x + s * 0.28f, y + s * 0.40f, s * 0.44f, s * 0.38f, 220.0f, 100.0f);
        g.DrawLine(&p, x + s * 0.16f, y + s * 0.18f, x + s * 0.84f, y + s * 0.84f);
        SolidBrush db(col);
        g.FillEllipse(&db, x + s * 0.44f, y + s * 0.70f, s * 0.12f, s * 0.12f);
    } else if (name == "compare") {
        g.DrawRectangle(&p, x + s * 0.12f, y + s * 0.18f, s * 0.32f, s * 0.64f);
        g.DrawRectangle(&p, x + s * 0.56f, y + s * 0.18f, s * 0.32f, s * 0.64f);
    }
}

inline std::string lf_to_crlf(const std::string& in) {
    std::string out;
    out.reserve(in.size() + 16);
    for (size_t i = 0; i < in.size(); ++i) {
        if (in[i] == '\n' && (i == 0 || in[i - 1] != '\r')) out += "\r\n";
        else out.push_back(in[i]);
    }
    return out;
}

inline std::string crlf_to_lf(const std::string& in) {
    std::string out;
    out.reserve(in.size());
    for (char c : in) if (c != '\r') out.push_back(c);
    return out;
}

inline void draw_text_utf8(
    Graphics& g,
    const std::string& text,
    const Gdiplus::Font& font,
    const RectF& rect,
    Color color,
    Gdiplus::StringAlignment align = Gdiplus::StringAlignmentNear,
    Gdiplus::StringAlignment valign = Gdiplus::StringAlignmentNear,
    bool ellipsis = false) {

    std::wstring w = utf8_to_wide(text);
    SolidBrush br(color);
    Gdiplus::StringFormat sf;
    sf.SetAlignment(align);
    sf.SetLineAlignment(valign);
    if (ellipsis) {
        sf.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);
        sf.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);
    }
    if (!contains_emoji_utf16(w)) {
        g.DrawString(w.c_str(), (INT)w.size(), &font, rect, &sf, &br);
        return;
    }

    // Color emoji path (0% GPU software atlas)
    auto segs = split_emoji_segments(w);
    float font_pt = font.GetSize();
    int ebox = (int)emoji_box_px_for_pt(font_pt);
    Gdiplus::StringFormat sf_run(Gdiplus::StringFormat::GenericTypographic());
    sf_run.SetFormatFlags(Gdiplus::StringFormatFlagsMeasureTrailingSpaces | Gdiplus::StringFormatFlagsNoWrap);

    auto measure_run = [&](const std::wstring& s) -> float {
        if (s.empty()) return 0.0f;
        RectF lay(0, 0, 10000.0f, 200.0f), b;
        g.MeasureString(s.c_str(), (INT)s.size(), &font, lay, &sf_run, &b);
        return b.Width;
    };

    float total_w = 0.0f;
    std::vector<float> seg_w(segs.size(), 0.0f);
    for (size_t i = 0; i < segs.size(); ++i) {
        seg_w[i] = segs[i].is_emoji ? ((float)ebox + 1.0f) : measure_run(segs[i].text);
        total_w += seg_w[i];
    }

    float cur_x = rect.X;
    if (align == Gdiplus::StringAlignmentCenter) cur_x = rect.X + (rect.Width - total_w) * 0.5f;
    else if (align == Gdiplus::StringAlignmentFar) cur_x = rect.X + rect.Width - total_w;

    float text_h = font.GetHeight(&g);
    float cur_y = rect.Y;
    if (valign == Gdiplus::StringAlignmentCenter) cur_y = rect.Y + (rect.Height - text_h) * 0.5f;
    else if (valign == Gdiplus::StringAlignmentFar) cur_y = rect.Y + rect.Height - text_h;
    float emoji_y = cur_y + (text_h - (float)ebox) * 0.5f;

    auto prev_state = g.Save();
    g.SetClip(rect, Gdiplus::CombineModeIntersect);
    for (size_t i = 0; i < segs.size(); ++i) {
        if (segs[i].is_emoji) {
            if (auto* bmp = EmojiAtlas::instance().get_glyph(segs[i].text, ebox, true)) {
                g.DrawImage(bmp, cur_x, emoji_y, (float)ebox, (float)ebox);
            }
        } else {
            g.DrawString(segs[i].text.c_str(), (INT)segs[i].text.size(), &font,
                Gdiplus::PointF(cur_x, cur_y), &sf_run, &br);
        }
        cur_x += seg_w[i];
    }
    g.Restore(prev_state);
}

inline float measure_text_height(Graphics& g, const std::string& text, const Gdiplus::Font& font, float max_w) {
    if (text.empty()) return 18.0f;
    std::wstring w = utf8_to_wide(text);
    RectF layout(0, 0, std::max(40.0f, max_w), 100000.0f);
    RectF bounds;
    Gdiplus::StringFormat sf;
    g.MeasureString(w.c_str(), (INT)w.size(), &font, layout, &sf, &bounds);
    return std::max(18.0f, bounds.Height + 2.0f);
}

inline float measure_text_width(Graphics& g, const std::string& text, const Gdiplus::Font& font) {
    if (text.empty()) return 0.0f;
    std::wstring w = utf8_to_wide(text);
    Gdiplus::StringFormat sf;
    sf.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);
    if (!contains_emoji_utf16(w)) {
        RectF layout(0, 0, 10000.0f, 100.0f);
        RectF bounds;
        g.MeasureString(w.c_str(), (INT)w.size(), &font, layout, &sf, &bounds);
        return bounds.Width + 2.0f;
    }
    auto segs = split_emoji_segments(w);
    float ebox = emoji_box_px_for_pt(font.GetSize());
    float total = 0.0f;
    Gdiplus::StringFormat sf_run(Gdiplus::StringFormat::GenericTypographic());
    sf_run.SetFormatFlags(Gdiplus::StringFormatFlagsMeasureTrailingSpaces | Gdiplus::StringFormatFlagsNoWrap);
    for (const auto& sg : segs) {
        if (sg.is_emoji) {
            total += ebox + 1.0f;
        } else {
            RectF layout(0, 0, 10000.0f, 100.0f), bounds;
            g.MeasureString(sg.text.c_str(), (INT)sg.text.size(), &font, layout, &sf_run, &bounds);
            total += bounds.Width;
        }
    }
    return total + 2.0f;
}

inline bool set_clipboard_utf8(HWND hwnd, const std::string& text) {
    std::wstring w = utf8_to_wide(text);
    if (!OpenClipboard(hwnd)) return false;
    EmptyClipboard();
    HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, (w.size() + 1) * sizeof(wchar_t));
    if (hMem) {
        void* ptr = GlobalLock(hMem);
        if (ptr) {
            memcpy(ptr, w.c_str(), (w.size() + 1) * sizeof(wchar_t));
            GlobalUnlock(hMem);
            SetClipboardData(CF_UNICODETEXT, hMem);
        }
    }
    CloseClipboard();
    return true;
}

inline std::string pick_open_file_dialog(HWND owner, const wchar_t* filter = L"All Files (*.*)\0*.*\0Text & Code\0*.txt;*.md;*.py;*.cpp;*.hpp;*.h;*.js;*.ts;*.json;*.html;*.css;*.bat;*.ps1\0") {
    wchar_t file_buf[MAX_PATH * 2] = {};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = owner;
    ofn.lpstrFilter = filter;
    ofn.lpstrFile = file_buf;
    ofn.nMaxFile = MAX_PATH * 2;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetOpenFileNameW(&ofn)) return wide_to_utf8(file_buf);
    return {};
}

inline std::string pick_save_file_dialog(HWND owner, const std::string& suggested_name) {
    wchar_t file_buf[MAX_PATH * 2] = {};
    std::wstring wdef = utf8_to_wide(suggested_name);
    wcsncpy_s(file_buf, wdef.c_str(), _TRUNCATE);
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = owner;
    ofn.lpstrFilter = L"All Files (*.*)\0*.*\0HTML Files (*.html)\0*.html\0Python (*.py)\0*.py\0JavaScript (*.js)\0*.js\0C++ (*.cpp)\0*.cpp\0";
    ofn.lpstrFile = file_buf;
    ofn.nMaxFile = MAX_PATH * 2;
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_NOCHANGEDIR;
    if (GetSaveFileNameW(&ofn)) return wide_to_utf8(file_buf);
    return {};
}

inline std::string pick_folder_dialog(HWND owner, const wchar_t* title = L"Select Workspace Folder") {
    std::string out;
    BROWSEINFOW bi{};
    bi.hwndOwner = owner;
    bi.lpszTitle = title;
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    PIDLIST_ABSOLUTE pidl = SHBrowseForFolderW(&bi);
    if (pidl) {
        wchar_t path[MAX_PATH] = {};
        if (SHGetPathFromIDListW(pidl, path)) out = wide_to_utf8(path);
        CoTaskMemFree(pidl);
    }
    return out;
}

inline bool pt_in_rect(int px, int py, const RectF& r) {
    return px >= (int)r.X && px <= (int)(r.X + r.Width) && py >= (int)r.Y && py <= (int)(r.Y + r.Height);
}

} // namespace hc
