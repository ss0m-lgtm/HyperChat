#pragma once
#define NOMINMAX
#include <windows.h>

#include "engine_manager.hpp"
#include "storage.hpp"
#include "ui_theme.hpp"

#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace hc {

struct ModelInstallerState {
    HWND hwnd = nullptr;
    HWND edit_search = nullptr;
    HBRUSH edit_brush = nullptr;

    AppPaths paths;
    HardwareProfile hw;
    Settings* settings = nullptr;
    Theme theme;
    std::function<void(const std::string& installed_file, bool switch_now)> on_changed;

    std::mutex mu;
    std::vector<HfRepoHit> repos;
    int selected_repo = -1;
    std::vector<HfGgufFile> files;
    std::string status_line = "Pick a curated model or search Hugging Face for any GGUF.";
    bool loading_files = false;

    std::atomic<bool> downloading{false};
    std::atomic<bool> cancel_dl{false};
    uint64_t dl_done = 0;
    uint64_t dl_total = 0;
    double dl_mbps = 0.0;
    std::string dl_filename;

    int scroll_repos = 0;
    int scroll_files = 0;

    struct Hit { RectF rc; std::string action; int index = -1; };
    std::vector<Hit> hits;
};

static constexpr UINT WM_MI_REFRESH = WM_APP + 61;

inline LRESULT CALLBACK ModelInstallerProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* st = reinterpret_cast<ModelInstallerState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));

    switch (msg) {
    case WM_CREATE: {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        st = reinterpret_cast<ModelInstallerState*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)st);
        st->hwnd = hwnd;
        apply_dark_titlebar(hwnd, st->theme.is_dark);
        st->edit_brush = CreateSolidBrush(st->theme.win_bg_edit);

        st->edit_search = CreateWindowExW(0, L"EDIT", L"",
            WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
            24, 58, 520, 26, hwnd, (HMENU)101, GetModuleHandleW(nullptr), nullptr);
        HFONT hf = CreateFontW(-14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
            OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
        SendMessageW(st->edit_search, WM_SETFONT, (WPARAM)hf, TRUE);
        SendMessageW(st->edit_search, 0x1501 /* EM_SETCUEBANNER */, TRUE, (LPARAM)L"Search Hugging Face GGUF models (e.g. Qwen3.5, Gemma, Llama, DeepSeek)...");
        st->repos = LlamaEngineManager::curated_models();
        return 0;
    }
    case WM_CTLCOLOREDIT: {
        if (st) {
            HDC hdc = (HDC)wp;
            SetTextColor(hdc, st->theme.win_fg_edit);
            SetBkColor(hdc, st->theme.win_bg_edit);
            return (LRESULT)st->edit_brush;
        }
        break;
    }
    case WM_GETMINMAXINFO: {
        auto* mmi = reinterpret_cast<MINMAXINFO*>(lp);
        mmi->ptMinTrackSize.x = 640;
        mmi->ptMinTrackSize.y = 440;
        return 0;
    }
    case WM_SIZE:
        if (st && st->edit_search) {
            int W = (int)LOWORD(lp);
            MoveWindow(st->edit_search, 24, 58, std::max(200, W - 168), 26, TRUE);
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_MI_REFRESH:
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;

    case WM_COMMAND: {
        if (LOWORD(wp) == 101 && HIWORD(wp) == EN_UPDATE) return 0;
        break;
    }
    case WM_MOUSEWHEEL: {
        if (!st) break;
        int delta = GET_WHEEL_DELTA_WPARAM(wp);
        POINT pt = { (short)LOWORD(lp), (short)HIWORD(lp) };
        ScreenToClient(hwnd, &pt);
        RECT rc{}; GetClientRect(hwnd, &rc);
        int splitX = 28 + (int)std::clamp((float)rc.right * 0.40f, 240.0f, 380.0f);
        if (pt.x < splitX) st->scroll_repos = std::max(0, st->scroll_repos - (delta > 0 ? 40 : -40));
        else st->scroll_files = std::max(0, st->scroll_files - (delta > 0 ? 40 : -40));
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_LBUTTONDOWN: {
        if (!st) break;
        int mx = (short)LOWORD(lp), my = (short)HIWORD(lp);
        for (const auto& h : st->hits) {
            if (!pt_in_rect(mx, my, h.rc)) continue;
            if (h.action == "search") {
                if (is_offline_effective()) {
                    std::lock_guard<std::mutex> lk(st->mu);
                    st->status_line = "Offline — connect to Wi-Fi to search Hugging Face.";
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                }
                wchar_t buf[256] = {};
                GetWindowTextW(st->edit_search, buf, 256);
                std::string q = wide_to_utf8(buf);
                if (q.empty()) {
                    std::lock_guard<std::mutex> lk(st->mu);
                    st->repos = LlamaEngineManager::curated_models();
                    st->status_line = "Showing curated models for your PC.";
                    InvalidateRect(hwnd, nullptr, FALSE);
                } else {
                    {
                        std::lock_guard<std::mutex> lk(st->mu);
                        st->status_line = "Searching Hugging Face for '" + q + "'...";
                    }
                    InvalidateRect(hwnd, nullptr, FALSE);
                    std::thread([st, q]() {
                        auto res = LlamaEngineManager::search_hf_gguf(q);
                        {
                            std::lock_guard<std::mutex> lk(st->mu);
                            st->repos = res;
                            st->selected_repo = -1;
                            st->files.clear();
                            st->scroll_repos = 0;
                            st->status_line = res.empty() ? "No GGUF repos found." : ("Found " + std::to_string(res.size()) + " repositories. Click one to view quantizations.");
                        }
                        PostMessageW(st->hwnd, WM_MI_REFRESH, 0, 0);
                    }).detach();
                }
                return 0;
            }
            if (h.action == "repo" && h.index >= 0) {
                std::string repo_id;
                {
                    std::lock_guard<std::mutex> lk(st->mu);
                    if (h.index >= (int)st->repos.size()) break;
                    st->selected_repo = h.index;
                    repo_id = st->repos[h.index].repo_id;
                    st->loading_files = true;
                    st->files.clear();
                    st->scroll_files = 0;
                    st->status_line = "Loading GGUF files from " + repo_id + "...";
                }
                InvalidateRect(hwnd, nullptr, FALSE);
                std::thread([st, repo_id]() {
                    auto f = LlamaEngineManager::list_hf_repo_ggufs(repo_id, st->hw);
                    {
                        std::lock_guard<std::mutex> lk(st->mu);
                        st->files = f;
                        st->loading_files = false;
                        st->status_line = f.empty() ? "No .gguf files in repo." : ("Pick a quantization (Q4_K_M recommended) and click Install.");
                    }
                    PostMessageW(st->hwnd, WM_MI_REFRESH, 0, 0);
                }).detach();
                return 0;
            }
            if (h.action == "download" && h.index >= 0 && !st->downloading.load()) {
                if (is_offline_effective()) {
                    std::lock_guard<std::mutex> lk(st->mu);
                    st->status_line = "Offline — connect to Wi-Fi to download models.";
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                }
                HfGgufFile gf;
                {
                    std::lock_guard<std::mutex> lk(st->mu);
                    if (h.index >= (int)st->files.size()) break;
                    gf = st->files[h.index];
                    st->dl_filename = gf.filename;
                    st->dl_done = 0;
                    st->dl_total = (uint64_t)(gf.size_mb * 1024.0 * 1024.0);
                    st->dl_mbps = 0.0;
                    st->status_line = "Downloading " + gf.filename + "...";
                }
                st->cancel_dl.store(false);
                st->downloading.store(true);
                InvalidateRect(hwnd, nullptr, FALSE);
                std::thread([st, gf]() {
                    fs::path dest = st->paths.models_dir / gf.filename;
                    std::string err;
                    bool ok = http_download_file(gf.download_url, dest, st->cancel_dl,
                        [st](uint64_t done, uint64_t tot, double mbps) {
                            {
                                std::lock_guard<std::mutex> lk(st->mu);
                                st->dl_done = done;
                                if (tot > 0) st->dl_total = tot;
                                st->dl_mbps = mbps;
                            }
                            PostMessageW(st->hwnd, WM_MI_REFRESH, 0, 0);
                        }, err);
                    st->downloading.store(false);
                    {
                        std::lock_guard<std::mutex> lk(st->mu);
                        st->status_line = ok ? ("Installed " + gf.filename + "! Ready in your Model Picker.")
                                             : ("Download stopped: " + err);
                    }
                    if (ok && st->on_changed) st->on_changed(gf.filename, false);
                    PostMessageW(st->hwnd, WM_MI_REFRESH, 0, 0);
                }).detach();
                return 0;
            }
            if (h.action == "use_installed" && h.index >= 0) {
                std::string fname;
                {
                    std::lock_guard<std::mutex> lk(st->mu);
                    if (h.index < (int)st->files.size()) fname = st->files[h.index].filename;
                }
                if (!fname.empty() && st->on_changed) {
                    st->on_changed(fname, true);
                    DestroyWindow(hwnd);
                }
                return 0;
            }
            if (h.action == "cancel_dl") {
                st->cancel_dl.store(true);
                return 0;
            }
            if (h.action == "close") {
                DestroyWindow(hwnd);
                return 0;
            }
        }
        return 0;
    }
    case WM_PAINT: {
        if (!st) break;
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc; GetClientRect(hwnd, &rc);
        int W = rc.right, H = rc.bottom;

        HDC memDC = CreateCompatibleDC(hdc);
        HBITMAP bmp = CreateCompatibleBitmap(hdc, W, H);
        HGDIOBJ oldBmp = SelectObject(memDC, bmp);

        Graphics g(memDC);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);

        const Theme& t = st->theme;
        SolidBrush bg(t.bg_popover);
        g.FillRectangle(&bg, 0, 0, W, H);

        Gdiplus::Font fTitle(L"Segoe UI", 13.0f, Gdiplus::FontStyleBold, Gdiplus::UnitPoint);
        Gdiplus::Font fBold(L"Segoe UI", 9.5f, Gdiplus::FontStyleBold, Gdiplus::UnitPoint);
        Gdiplus::Font fReg(L"Segoe UI", 9.2f, Gdiplus::FontStyleRegular, Gdiplus::UnitPoint);
        Gdiplus::Font fSmall(L"Segoe UI", 8.2f, Gdiplus::FontStyleRegular, Gdiplus::UnitPoint);

        st->hits.clear();

        // Header
        draw_text_utf8(g, "Easy Model Installer (Hugging Face GGUF)", fTitle, RectF(24, 14, 500, 28), t.text_primary);
        if (is_offline_effective()) {
            draw_text_utf8(g, "Offline — connect to Wi-Fi to browse/download. Local models still work.", fSmall, RectF(24, 36, (float)W - 90, 18), t.accent_amber, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentNear, true);
        } else {
            draw_text_utf8(g, "Detected PC: " + st->hw.summary(), fSmall, RectF(24, 36, (float)W - 90, 18), t.text_muted, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentNear, true);
        }

        // Close button
        RectF rClose((float)W - 44, 14, 28, 28);
        draw_text_utf8(g, "×", fTitle, rClose, t.text_secondary, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
        st->hits.push_back({rClose, "close", -1});

        // Search input border + button
        float searchW = std::max(200.0f, (float)W - 160.0f);
        stroke_round_rect(g, 20, 54, searchW, 34, 8, t.border);
        RectF rSearchBtn((float)W - 130.0f, 54, 110, 34);
        fill_round_rect(g, rSearchBtn.X, rSearchBtn.Y, rSearchBtn.Width, rSearchBtn.Height, 8, t.accent_blue);
        draw_text_utf8(g, "Search HF", fBold, rSearchBtn, Color(255, 255, 255, 255), Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
        st->hits.push_back({rSearchBtn, "search", -1});

        // Two-pane split: Left = Repos, Right = GGUF files
        float paneTop = 100.0f;
        float paneH = (float)H - 178.0f;
        float leftW = std::clamp((float)W * 0.40f, 240.0f, 380.0f);
        float rightX = 20.0f + leftW + 16.0f;
        float rightW = std::max(200.0f, (float)W - rightX - 20.0f);

        fill_round_rect(g, 20, paneTop, leftW, paneH, 10, t.bg_sidebar);
        stroke_round_rect(g, 20, paneTop, leftW, paneH, 10, t.border);

        fill_round_rect(g, rightX, paneTop, rightW, paneH, 10, t.bg_sidebar);
        stroke_round_rect(g, rightX, paneTop, rightW, paneH, 10, t.border);

        std::lock_guard<std::mutex> lk(st->mu);

        // Render Repos
        g.SetClip(RectF(22, paneTop + 4, leftW - 4, paneH - 8));
        float ry = paneTop + 10.0f - (float)st->scroll_repos;
        for (int i = 0; i < (int)st->repos.size(); ++i) {
            RectF card(28, ry, leftW - 16, 48);
            bool sel = (i == st->selected_repo);
            if (card.Y + card.Height >= paneTop && card.Y <= paneTop + paneH) {
                fill_round_rect(g, card.X, card.Y, card.Width, card.Height, 8, sel ? t.bg_surface_active : t.bg_surface);
                if (sel) stroke_round_rect(g, card.X, card.Y, card.Width, card.Height, 8, t.accent_blue);
                draw_text_utf8(g, st->repos[i].repo_id, fBold, RectF(card.X + 10, card.Y + 6, card.Width - 20, 18), t.text_primary, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentNear, true);
                draw_text_utf8(g, st->repos[i].summary, fSmall, RectF(card.X + 10, card.Y + 26, card.Width - 20, 16), t.text_muted, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentNear, true);
                st->hits.push_back({card, "repo", i});
            }
            ry += 54.0f;
        }
        g.ResetClip();

        // Render GGUF files
        g.SetClip(RectF(rightX + 2, paneTop + 4, rightW - 4, paneH - 8));
        float fy = paneTop + 10.0f - (float)st->scroll_files;
        if (st->files.empty()) {
            draw_text_utf8(g, st->loading_files ? "Fetching GGUF files..." : "Select a model family on the left to browse downloadable GGUFs.",
                fReg, RectF(rightX + 16, paneTop + 20, rightW - 32, 50), t.text_muted);
        } else {
            for (int i = 0; i < (int)st->files.size(); ++i) {
                const auto& gf = st->files[i];
                RectF row(rightX + 10, fy, rightW - 20, 44);
                if (row.Y + row.Height >= paneTop && row.Y <= paneTop + paneH) {
                    fill_round_rect(g, row.X, row.Y, row.Width, row.Height, 8, t.bg_surface);
                    draw_text_utf8(g, gf.filename, fBold, RectF(row.X + 10, row.Y + 5, row.Width - 195, 18), t.text_primary, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentNear, true);

                    char szbuf[64];
                    std::snprintf(szbuf, sizeof(szbuf), "%.0f MB", gf.size_mb);
                    const char* fit_lbl = gf.fit_level == 0 ? "Fast Fit" : (gf.fit_level == 1 ? "Tight Fit" : "Large / CPU");
                    Color fit_col = gf.fit_level == 0 ? t.accent_green : (gf.fit_level == 1 ? t.accent_amber : t.accent_red);
                    draw_text_utf8(g, std::string(szbuf) + "  ·  " + fit_lbl, fSmall, RectF(row.X + 10, row.Y + 24, row.Width - 195, 16), fit_col);

                    bool installed = fs::exists(st->paths.models_dir / gf.filename);
                    RectF btn(row.X + row.Width - 98, row.Y + 8, 88, 28);
                    fill_round_rect(g, btn.X, btn.Y, btn.Width, btn.Height, 6, installed ? t.accent_green : t.accent_blue);
                    draw_text_utf8(g, installed ? "Use Now" : "Install", fBold, btn, Color(255, 255, 255, 255), Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
                    st->hits.push_back({btn, installed ? "use_installed" : "download", i});
                }
                fy += 50.0f;
            }
        }
        g.ResetClip();

        // Bottom download bar & status
        float footY = (float)H - 68.0f;
        draw_text_utf8(g, st->status_line, fSmall, RectF(24, footY, (float)W - 150, 20), t.text_secondary, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentNear, true);

        if (st->downloading.load()) {
            float barW = (float)W - 150.0f;
            fill_round_rect(g, 24, footY + 24, barW, 12, 6, t.bg_surface_active);
            float pct = (st->dl_total > 0) ? std::min(1.0f, (float)st->dl_done / (float)st->dl_total) : 0.1f;
            fill_round_rect(g, 24, footY + 24, std::max(12.0f, barW * pct), 12, 6, t.accent_blue);
            char pbuf[128];
            std::snprintf(pbuf, sizeof(pbuf), "%.1f / %.1f MB (%.1f MB/s)",
                st->dl_done / (1024.0 * 1024.0), st->dl_total / (1024.0 * 1024.0), st->dl_mbps);
            draw_text_utf8(g, pbuf, fSmall, RectF(24, footY + 40, barW, 18), t.text_muted);

            RectF rCan((float)W - 110, footY + 14, 86, 30);
            fill_round_rect(g, rCan.X, rCan.Y, rCan.Width, rCan.Height, 6, t.accent_red);
            draw_text_utf8(g, "Cancel", fBold, rCan, Color(255, 255, 255, 255), Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
            st->hits.push_back({rCan, "cancel_dl", -1});
        }

        BitBlt(hdc, 0, 0, W, H, memDC, 0, 0, SRCCOPY);
        SelectObject(memDC, oldBmp);
        DeleteObject(bmp);
        DeleteDC(memDC);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_DESTROY: {
        if (st) {
            st->cancel_dl.store(true);
            if (st->edit_brush) DeleteObject(st->edit_brush);
            delete st;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        }
        return 0;
    }
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

inline void open_model_installer_window(
    HWND owner,
    const AppPaths& paths,
    const HardwareProfile& hw,
    Settings* settings,
    const Theme& theme,
    std::function<void(const std::string&, bool)> on_changed) {

    static bool reg = false;
    if (!reg) {
        WNDCLASSW wc{};
        wc.lpfnWndProc = ModelInstallerProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"HyperChatModelInstaller";
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.style = CS_HREDRAW | CS_VREDRAW;
        RegisterClassW(&wc);
        reg = true;
    }
    auto* st = new ModelInstallerState();
    st->paths = paths;
    st->hw = hw;
    st->settings = settings;
    st->theme = theme;
    st->on_changed = std::move(on_changed);

    RECT orc{}; GetWindowRect(owner, &orc);
    int w = 760, h = 560;
    int x = orc.left + ((orc.right - orc.left) - w) / 2;
    int y = orc.top + ((orc.bottom - orc.top) - h) / 2;
    HWND hw_win = CreateWindowExW(0, L"HyperChatModelInstaller", L"Hyper Chat - Easy Model Installer",
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN | WS_VISIBLE,
        x, y, w, h, owner, nullptr, GetModuleHandleW(nullptr), st);
    ShowWindow(hw_win, SW_SHOW);
}

} // namespace hc
