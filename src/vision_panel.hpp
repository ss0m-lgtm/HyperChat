#pragma once
#define NOMINMAX
#include <windows.h>
#include <gdiplus.h>
#include <shellapi.h>

#include "hyper_web.hpp"
#include "storage.hpp"
#include "ui_theme.hpp"
#include "vision_engine.hpp"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace hc {

namespace fs = std::filesystem;

// === Resizable Vision Model Installer Window (Curated + Hugging Face + External Folder) ===
struct VisionInstallerState {
    HWND hwnd = nullptr;
    HWND edit_search = nullptr;
    HBRUSH edit_brush = nullptr;

    AppPaths paths;
    HardwareProfile hw;
    Settings* settings = nullptr;
    Theme theme;
    std::function<void(const std::string& installed_path, const std::string& category)> on_changed;

    std::mutex mu;
    std::vector<VisionRepoPreset> repos;
    int selected_repo = -1;
    std::vector<VisionHfFile> files;
    std::string status_line = "Pick a curated Vision/Video repo, search Hugging Face, or add an existing folder.";
    bool loading_files = false;

    std::atomic<bool> downloading{false};
    std::atomic<bool> cancel_dl{false};
    uint64_t dl_done = 0;
    uint64_t dl_total = 0;
    double dl_mbps = 0.0;
    int scroll_repos = 0;
    int scroll_files = 0;

    struct Hit { RectF rc; std::string action; int index = -1; };
    std::vector<Hit> hits;
};

static constexpr UINT WM_VI_REFRESH = WM_APP + 62;

inline LRESULT CALLBACK VisionInstallerProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* st = reinterpret_cast<VisionInstallerState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
    case WM_CREATE: {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        st = reinterpret_cast<VisionInstallerState*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)st);
        st->hwnd = hwnd;
        apply_dark_titlebar(hwnd, st->theme.is_dark);
        st->edit_brush = CreateSolidBrush(st->theme.win_bg_edit);

        st->edit_search = CreateWindowExW(0, L"EDIT", L"",
            WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
            24, 58, 420, 26, hwnd, (HMENU)701, GetModuleHandleW(nullptr), nullptr);
        HFONT hf = CreateFontW(-14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
            OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
        SendMessageW(st->edit_search, WM_SETFONT, (WPARAM)hf, TRUE);
        SendMessageW(st->edit_search, 0x1501, TRUE, (LPARAM)L"Search Hugging Face (SDXL, FLUX, Wan2.1, T5, VAE)...");
        st->repos = curated_vision_repos();
        return 0;
    }
    case WM_GETMINMAXINFO: {
        auto* mmi = reinterpret_cast<MINMAXINFO*>(lp);
        mmi->ptMinTrackSize.x = 680;
        mmi->ptMinTrackSize.y = 460;
        return 0;
    }
    case WM_SIZE:
        if (st && st->edit_search) {
            int W = (int)LOWORD(lp);
            MoveWindow(st->edit_search, 24, 58, std::max(180, W - 310), 26, TRUE);
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_CTLCOLOREDIT:
        if (st) {
            SetTextColor((HDC)wp, st->theme.win_fg_edit);
            SetBkColor((HDC)wp, st->theme.win_bg_edit);
            return (LRESULT)st->edit_brush;
        }
        break;
    case WM_VI_REFRESH:
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_MOUSEWHEEL:
        if (st) {
            int delta = GET_WHEEL_DELTA_WPARAM(wp);
            POINT pt = {(short)LOWORD(lp), (short)HIWORD(lp)};
            ScreenToClient(hwnd, &pt);
            RECT rc{}; GetClientRect(hwnd, &rc);
            int splitX = 28 + (int)std::clamp((float)rc.right * 0.38f, 240.0f, 380.0f);
            if (pt.x < splitX) st->scroll_repos = std::max(0, st->scroll_repos - (delta > 0 ? 40 : -40));
            else st->scroll_files = std::max(0, st->scroll_files - (delta > 0 ? 40 : -40));
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_LBUTTONDOWN:
        if (st) {
            int mx = (short)LOWORD(lp), my = (short)HIWORD(lp);
            for (const auto& h : st->hits) {
                if (!pt_in_rect(mx, my, h.rc)) continue;
                if (h.action == "close") { DestroyWindow(hwnd); return 0; }
                if (h.action == "cancel_dl") { st->cancel_dl.store(true); return 0; }
                if (h.action == "add_folder") {
                    std::string dir = pick_folder_dialog(hwnd, L"Select Existing Models Folder (ComfyUI/A1111/etc.)");
                    if (!dir.empty() && st->settings) {
                        st->settings->vision_extra_models_dir = dir;
                        save_settings(st->paths, *st->settings);
                        {
                            std::lock_guard<std::mutex> lk(st->mu);
                            st->status_line = "Added external folder: " + dir;
                        }
                        if (st->on_changed) st->on_changed("", "");
                        InvalidateRect(hwnd, nullptr, FALSE);
                    }
                    return 0;
                }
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
                        st->repos = curated_vision_repos();
                        st->status_line = "Showing curated Vision & Video models.";
                        InvalidateRect(hwnd, nullptr, FALSE);
                    } else {
                        {
                            std::lock_guard<std::mutex> lk(st->mu);
                            st->status_line = "Searching Hugging Face for '" + q + "'...";
                        }
                        InvalidateRect(hwnd, nullptr, FALSE);
                        std::thread([st, q]() {
                            auto res = search_hf_vision_repos(q);
                            {
                                std::lock_guard<std::mutex> lk(st->mu);
                                st->repos = res;
                                st->selected_repo = -1;
                                st->files.clear();
                                st->scroll_repos = 0;
                                st->status_line = res.empty() ? "No Vision repos found." : ("Found " + std::to_string(res.size()) + " repos.");
                            }
                            PostMessageW(st->hwnd, WM_VI_REFRESH, 0, 0);
                        }).detach();
                    }
                    return 0;
                }
                if (h.action == "repo" && h.index >= 0) {
                    std::string rid;
                    {
                        std::lock_guard<std::mutex> lk(st->mu);
                        if (h.index >= (int)st->repos.size()) break;
                        st->selected_repo = h.index;
                        rid = st->repos[h.index].repo_id;
                        st->loading_files = true;
                        st->files.clear();
                        st->scroll_files = 0;
                        st->status_line = "Loading files from " + rid + "...";
                    }
                    InvalidateRect(hwnd, nullptr, FALSE);
                    std::thread([st, rid]() {
                        auto res = list_hf_vision_files(rid, st->hw);
                        {
                            std::lock_guard<std::mutex> lk(st->mu);
                            st->files = res;
                            st->loading_files = false;
                            st->status_line = res.empty() ? "No .gguf/.safetensors/.ckpt files found." : "Click Install to download into vision/models.";
                        }
                        PostMessageW(st->hwnd, WM_VI_REFRESH, 0, 0);
                    }).detach();
                    return 0;
                }
                if (h.action == "download" && h.index >= 0 && !st->downloading.load()) {
                    VisionHfFile vf;
                    {
                        std::lock_guard<std::mutex> lk(st->mu);
                        if (h.index >= (int)st->files.size()) break;
                        vf = st->files[h.index];
                        st->dl_done = 0;
                        st->dl_total = (uint64_t)(vf.size_mb * 1024.0 * 1024.0);
                        st->dl_mbps = 0.0;
                        st->status_line = "Downloading " + vf.filename + "...";
                    }
                    st->cancel_dl.store(false);
                    st->downloading.store(true);
                    InvalidateRect(hwnd, nullptr, FALSE);
                    std::thread([st, vf]() {
                        fs::path dest = st->paths.vision_models_dir / vf.target_subdir / vf.filename;
                        std::error_code ec;
                        fs::create_directories(dest.parent_path(), ec);
                        std::string err;
                        bool ok = http_download_file(vf.download_url, dest, st->cancel_dl,
                            [st](uint64_t d, uint64_t tot, double mbps) {
                                {
                                    std::lock_guard<std::mutex> lk(st->mu);
                                    st->dl_done = d;
                                    if (tot > 0) st->dl_total = tot;
                                    st->dl_mbps = mbps;
                                }
                                PostMessageW(st->hwnd, WM_VI_REFRESH, 0, 0);
                            }, err);
                        st->downloading.store(false);
                        {
                            std::lock_guard<std::mutex> lk(st->mu);
                            st->status_line = ok ? ("Installed " + vf.filename + "!") : ("Download failed: " + err);
                        }
                        if (ok && st->on_changed) st->on_changed(wide_to_utf8(dest.wstring()), vision_classify_file(dest));
                        PostMessageW(st->hwnd, WM_VI_REFRESH, 0, 0);
                    }).detach();
                    return 0;
                }
                if (h.action == "use_installed" && h.index >= 0) {
                    VisionHfFile vf;
                    {
                        std::lock_guard<std::mutex> lk(st->mu);
                        if (h.index < (int)st->files.size()) vf = st->files[h.index];
                    }
                    if (!vf.filename.empty() && st->on_changed) {
                        fs::path dest = st->paths.vision_models_dir / vf.target_subdir / vf.filename;
                        st->on_changed(wide_to_utf8(dest.wstring()), vision_classify_file(dest));
                        DestroyWindow(hwnd);
                    }
                    return 0;
                }
            }
        }
        return 0;
    case WM_PAINT:
        if (st) {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            RECT rc{}; GetClientRect(hwnd, &rc);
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

            Gdiplus::Font fTitle(L"Segoe UI", 12.5f, Gdiplus::FontStyleBold, Gdiplus::UnitPoint);
            Gdiplus::Font fBold(L"Segoe UI", 9.2f, Gdiplus::FontStyleBold, Gdiplus::UnitPoint);
            Gdiplus::Font fReg(L"Segoe UI", 9.0f, Gdiplus::FontStyleRegular, Gdiplus::UnitPoint);
            Gdiplus::Font fSmall(L"Segoe UI", 8.2f, Gdiplus::FontStyleRegular, Gdiplus::UnitPoint);
            st->hits.clear();

            draw_text_utf8(g, "Vision & Video Model Installer", fTitle, RectF(24, 12, 420, 26), t.text_primary);
            draw_text_utf8(g, "Detected PC: " + st->hw.summary(), fSmall, RectF(24, 34, (float)W - 90, 18), t.text_muted, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentNear, true);

            float searchW = std::max(180.0f, (float)W - 302.0f);
            stroke_round_rect(g, 20, 54, searchW, 34, 8, t.border);
            RectF rSearch((float)W - 274.0f, 54, 100, 34);
            fill_round_rect(g, rSearch.X, rSearch.Y, rSearch.Width, rSearch.Height, 8, t.accent_blue);
            draw_text_utf8(g, "Search HF", fBold, rSearch, Color(255, 255, 255, 255), Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
            st->hits.push_back({rSearch, "search", -1});

            RectF rFolder((float)W - 166.0f, 54, 146, 34);
            fill_round_rect(g, rFolder.X, rFolder.Y, rFolder.Width, rFolder.Height, 8, t.bg_surface_active);
            stroke_round_rect(g, rFolder.X, rFolder.Y, rFolder.Width, rFolder.Height, 8, t.border);
            draw_text_utf8(g, "Add Existing Folder", fSmall, rFolder, t.text_primary, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
            st->hits.push_back({rFolder, "add_folder", -1});

            float paneTop = 100.0f;
            float paneH = std::max(120.0f, (float)H - 176.0f);
            float leftW = std::clamp((float)W * 0.38f, 240.0f, 380.0f);
            float rightX = 20.0f + leftW + 16.0f;
            float rightW = std::max(200.0f, (float)W - rightX - 20.0f);

            fill_round_rect(g, 20, paneTop, leftW, paneH, 10, t.bg_sidebar);
            stroke_round_rect(g, 20, paneTop, leftW, paneH, 10, t.border);
            fill_round_rect(g, rightX, paneTop, rightW, paneH, 10, t.bg_sidebar);
            stroke_round_rect(g, rightX, paneTop, rightW, paneH, 10, t.border);

            std::lock_guard<std::mutex> lk(st->mu);
            g.SetClip(RectF(22, paneTop + 4, leftW - 4, paneH - 8));
            float ry = paneTop + 10.0f - (float)st->scroll_repos;
            for (int i = 0; i < (int)st->repos.size(); ++i) {
                RectF card(28, ry, leftW - 16, 48);
                bool sel = (i == st->selected_repo);
                if (card.Y + card.Height >= paneTop && card.Y <= paneTop + paneH) {
                    fill_round_rect(g, card.X, card.Y, card.Width, card.Height, 8, sel ? t.bg_surface_active : t.bg_surface);
                    if (sel) stroke_round_rect(g, card.X, card.Y, card.Width, card.Height, 8, t.accent_blue);
                    draw_text_utf8(g, "[" + st->repos[i].kind + "] " + st->repos[i].name, fBold,
                        RectF(card.X + 10, card.Y + 6, card.Width - 20, 18), t.text_primary, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentNear, true);
                    draw_text_utf8(g, st->repos[i].summary, fSmall,
                        RectF(card.X + 10, card.Y + 26, card.Width - 20, 16), t.text_muted, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentNear, true);
                    st->hits.push_back({card, "repo", i});
                }
                ry += 54.0f;
            }
            g.ResetClip();

            g.SetClip(RectF(rightX + 2, paneTop + 4, rightW - 4, paneH - 8));
            float fy = paneTop + 10.0f - (float)st->scroll_files;
            if (st->files.empty()) {
                draw_text_utf8(g, st->loading_files ? "Fetching files from Hugging Face..." : "Select a repo on the left to inspect downloadable weights.",
                    fReg, RectF(rightX + 16, paneTop + 20, rightW - 32, 48), t.text_muted);
            } else {
                for (int i = 0; i < (int)st->files.size(); ++i) {
                    const auto& vf = st->files[i];
                    RectF row(rightX + 10, fy, rightW - 20, 44);
                    if (row.Y + row.Height >= paneTop && row.Y <= paneTop + paneH) {
                        fill_round_rect(g, row.X, row.Y, row.Width, row.Height, 8, t.bg_surface);
                        draw_text_utf8(g, vf.filename, fBold, RectF(row.X + 10, row.Y + 5, row.Width - 120, 18),
                            t.text_primary, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentNear, true);
                        char sb[96];
                        if (vf.size_mb > 0.0) std::snprintf(sb, sizeof(sb), "%.0f MB · %s", vf.size_mb, vf.target_subdir.c_str());
                        else std::snprintf(sb, sizeof(sb), "%s", vf.target_subdir.c_str());
                        Color fc = vf.fit_level == 0 ? t.accent_green : (vf.fit_level == 1 ? t.accent_amber : t.accent_red);
                        draw_text_utf8(g, sb, fSmall, RectF(row.X + 10, row.Y + 24, row.Width - 120, 16), fc, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentNear, true);

                        bool installed = fs::exists(st->paths.vision_models_dir / vf.target_subdir / vf.filename);
                        RectF btn(row.X + row.Width - 94, row.Y + 8, 84, 28);
                        fill_round_rect(g, btn.X, btn.Y, btn.Width, btn.Height, 6, installed ? t.accent_green : t.accent_blue);
                        draw_text_utf8(g, installed ? "Use Now" : "Install", fBold, btn, Color(255, 255, 255, 255),
                            Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
                        st->hits.push_back({btn, installed ? "use_installed" : "download", i});
                    }
                    fy += 50.0f;
                }
            }
            g.ResetClip();

            float footY = (float)H - 66.0f;
            draw_text_utf8(g, st->status_line, fSmall, RectF(24, footY, (float)W - 140, 20), t.text_secondary, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentNear, true);
            if (st->downloading.load()) {
                float barW = (float)W - 140.0f;
                fill_round_rect(g, 24, footY + 24, barW, 12, 6, t.bg_surface_active);
                float pct = (st->dl_total > 0) ? std::min(1.0f, (float)st->dl_done / (float)st->dl_total) : 0.1f;
                fill_round_rect(g, 24, footY + 24, std::max(12.0f, barW * pct), 12, 6, t.accent_blue);
                char pb[128];
                std::snprintf(pb, sizeof(pb), "%.1f / %.1f MB (%.1f MB/s)",
                    st->dl_done / (1024.0 * 1024.0), st->dl_total / (1024.0 * 1024.0), st->dl_mbps);
                draw_text_utf8(g, pb, fSmall, RectF(24, footY + 40, barW, 18), t.text_muted);

                RectF rCan((float)W - 106, footY + 14, 86, 30);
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
        break;
    case WM_DESTROY:
        if (st) {
            st->cancel_dl.store(true);
            if (st->edit_brush) DeleteObject(st->edit_brush);
            delete st;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        }
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

inline void open_vision_installer_window(
    HWND owner,
    const AppPaths& paths,
    const HardwareProfile& hw,
    Settings* settings,
    const Theme& theme,
    std::function<void(const std::string&, const std::string&)> on_changed) {

    static bool reg = false;
    if (!reg) {
        WNDCLASSW wc{};
        wc.lpfnWndProc = VisionInstallerProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"HyperChatVisionInstaller";
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.style = CS_HREDRAW | CS_VREDRAW;
        RegisterClassW(&wc);
        reg = true;
    }
    auto* st = new VisionInstallerState();
    st->paths = paths;
    st->hw = hw;
    st->settings = settings;
    st->theme = theme;
    st->on_changed = std::move(on_changed);
    RECT orc{}; GetWindowRect(owner, &orc);
    int w = 820, h = 580;
    int x = orc.left + ((orc.right - orc.left) - w) / 2;
    int y = orc.top + ((orc.bottom - orc.top) - h) / 2;
    HWND hw_win = CreateWindowExW(0, L"HyperChatVisionInstaller", L"Hyper Chat - Vision & Video Model Installer",
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN | WS_VISIBLE,
        std::max(20, x), std::max(20, y), w, h, owner, nullptr, GetModuleHandleW(nullptr), st);
    ShowWindow(hw_win, SW_SHOW);
}

// === Embedded Vision Studio Controller (Image & Video Generation inside Main Window) ===
class VisionStudio {
public:
    HWND owner = nullptr;
    UINT update_msg = 0;

    HWND edit_prompt = nullptr;
    HWND edit_neg = nullptr;
    HWND edit_w = nullptr;
    HWND edit_h = nullptr;
    HWND edit_steps = nullptr;
    HWND edit_cfg = nullptr;
    HWND edit_seed = nullptr;
    HWND edit_frames = nullptr;
    HWND edit_fps = nullptr;
    HWND edit_flow = nullptr;
    HWND edit_strength = nullptr;
    HWND edit_threads = nullptr;
    HWND edit_batch = nullptr;
    HWND edit_guidance = nullptr;
    HWND edit_extra = nullptr;

    bool edits_created = false;
    bool components_expanded = false;
    bool neg_expanded = false;
    bool cli_preview_expanded = false;
    bool logs_open = false;
    int studio_tab = 0; // 0: Create, 1: Models, 2: Tune

    int scroll_y = 0;
    int max_scroll_y = 0;
    float left_pane_w = 390.0f;

    std::string sd_cli_exe;
    std::vector<VisionModelFile> models;
    std::vector<VisionOutputItem> gallery;
    int selected_output = -1;

    std::unique_ptr<Gdiplus::Bitmap> cached_bmp;
    std::string cached_bmp_path;

    VisionEngineRunner runner;
    std::atomic<bool> installing_engine{false};
    std::atomic<bool> cancel_engine_dl{false};
    std::mutex eng_mu;
    std::string eng_status;
    double eng_progress = 0.0;

    struct EditPlacement { HWND h; int x, y, w, hh; bool show; };
    std::vector<EditPlacement> placements;

    struct Hit { RectF rc; std::string id; int val = 0; std::string extra; };
    std::vector<Hit> hits;

    std::function<void()> on_before_generate;
    std::function<void(const std::string&)> on_toast;

    void init_controls(HWND parent, UINT msg_update, HFONT font, const AppPaths& paths, const Settings& s, const HardwareProfile& hw) {
        owner = parent;
        update_msg = msg_update;
        if (!edits_created) {
            auto mk = [&](int id, const std::string& val, bool multi) {
                DWORD st = WS_CHILD | ES_AUTOHSCROLL;
                if (multi) st = WS_CHILD | ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN | WS_VSCROLL;
                HWND h = CreateWindowExW(0, L"EDIT", utf8_to_wide(multi ? lf_to_crlf(val) : val).c_str(),
                    st, 0, 0, 100, 24, parent, (HMENU)(INT_PTR)id, GetModuleHandleW(nullptr), nullptr);
                SendMessageW(h, WM_SETFONT, (WPARAM)font, TRUE);
                return h;
            };
            edit_prompt   = mk(2101, "a cinematic sunset over a futuristic city, ultra detailed, dramatic lighting", true);
            edit_neg      = mk(2102, "blurry, low quality, distorted, watermark", true);
            edit_w        = mk(2103, std::to_string(s.vision_width), false);
            edit_h        = mk(2104, std::to_string(s.vision_height), false);
            edit_steps    = mk(2105, std::to_string(s.vision_steps), false);
            char cb[32]; std::snprintf(cb, sizeof(cb), "%.1f", s.vision_cfg_scale);
            edit_cfg      = mk(2106, cb, false);
            edit_seed     = mk(2107, std::to_string(s.vision_seed), false);
            edit_frames   = mk(2108, std::to_string(s.vision_video_frames), false);
            edit_fps      = mk(2109, std::to_string(s.vision_video_fps), false);
            char fb[32]; std::snprintf(fb, sizeof(fb), "%.1f", s.vision_flow_shift);
            edit_flow     = mk(2110, fb, false);
            char stb[32]; std::snprintf(stb, sizeof(stb), "%.2f", s.vision_strength);
            edit_strength = mk(2111, stb, false);
            edit_threads  = mk(2112, std::to_string(s.vision_threads), false);
            edit_batch    = mk(2113, std::to_string(s.vision_batch), false);
            char gb[32]; std::snprintf(gb, sizeof(gb), "%.1f", s.vision_guidance);
            edit_guidance = mk(2114, gb, false);
            edit_extra    = mk(2115, s.vision_extra_args, false);
            edits_created = true;
        }
        refresh_assets(paths, s, hw);
    }

    void update_font(HFONT font) {
        HWND all[] = {edit_prompt, edit_neg, edit_w, edit_h, edit_steps, edit_cfg, edit_seed,
                      edit_frames, edit_fps, edit_flow, edit_strength, edit_threads,
                      edit_batch, edit_guidance, edit_extra};
        for (HWND h : all) if (h) SendMessageW(h, WM_SETFONT, (WPARAM)font, TRUE);
    }

    void hide_edits() {
        HWND all[] = {edit_prompt, edit_neg, edit_w, edit_h, edit_steps, edit_cfg, edit_seed,
                      edit_frames, edit_fps, edit_flow, edit_strength, edit_threads,
                      edit_batch, edit_guidance, edit_extra};
        for (HWND h : all) if (h && IsWindowVisible(h)) ShowWindow(h, SW_HIDE);
    }

    bool owns_edit_id(int id) const { return id >= 2101 && id <= 2115; }

    void refresh_assets(const AppPaths& paths, const Settings& s, const HardwareProfile& hw) {
        sd_cli_exe = find_sd_cli_exe(paths, s);
        models = scan_vision_models(paths, s, hw);
        gallery = scan_vision_outputs(paths);
        if (selected_output >= (int)gallery.size()) selected_output = gallery.empty() ? -1 : 0;
        if (selected_output < 0 && !gallery.empty()) selected_output = 0;
    }

    static std::string get_edit_utf8(HWND h) {
        if (!h) return {};
        int len = GetWindowTextLengthW(h);
        if (len <= 0) return {};
        std::wstring w(len + 1, L'\0');
        GetWindowTextW(h, w.data(), len + 1);
        w.resize(len);
        return crlf_to_lf(wide_to_utf8(w));
    }

    void sync_edits_to_settings(Settings& s) {
        try { s.vision_width = std::clamp(std::stoi(get_edit_utf8(edit_w)), 128, 2048); } catch (...) {}
        try { s.vision_height = std::clamp(std::stoi(get_edit_utf8(edit_h)), 128, 2048); } catch (...) {}
        try { s.vision_steps = std::clamp(std::stoi(get_edit_utf8(edit_steps)), 1, 150); } catch (...) {}
        try { s.vision_cfg_scale = std::clamp(std::stod(get_edit_utf8(edit_cfg)), 0.5, 30.0); } catch (...) {}
        try { s.vision_seed = std::stoll(get_edit_utf8(edit_seed)); } catch (...) {}
        try { s.vision_video_frames = std::clamp(std::stoi(get_edit_utf8(edit_frames)), 5, 129); } catch (...) {}
        try { s.vision_video_fps = std::clamp(std::stoi(get_edit_utf8(edit_fps)), 1, 60); } catch (...) {}
        try { s.vision_flow_shift = std::clamp(std::stod(get_edit_utf8(edit_flow)), 0.0, 20.0); } catch (...) {}
        try { s.vision_strength = std::clamp(std::stod(get_edit_utf8(edit_strength)), 0.05, 1.0); } catch (...) {}
        try { s.vision_threads = std::clamp(std::stoi(get_edit_utf8(edit_threads)), 0, 128); } catch (...) {}
        try { s.vision_batch = std::clamp(std::stoi(get_edit_utf8(edit_batch)), 1, 8); } catch (...) {}
        try { s.vision_guidance = std::clamp(std::stod(get_edit_utf8(edit_guidance)), 0.0, 30.0); } catch (...) {}
        s.vision_extra_args = get_edit_utf8(edit_extra);
    }

    void sync_settings_to_edits(const Settings& s) {
        auto si = [](HWND h, int v) { if (h) SetWindowTextW(h, std::to_wstring(v).c_str()); };
        auto sd = [](HWND h, double v, const char* fmt) {
            if (!h) return;
            char b[32]; std::snprintf(b, sizeof(b), fmt, v);
            SetWindowTextW(h, utf8_to_wide(b).c_str());
        };
        si(edit_w, s.vision_width);
        si(edit_h, s.vision_height);
        si(edit_steps, s.vision_steps);
        sd(edit_cfg, s.vision_cfg_scale, "%.1f");
        if (edit_seed) SetWindowTextW(edit_seed, std::to_wstring(s.vision_seed).c_str());
        si(edit_frames, s.vision_video_frames);
        si(edit_fps, s.vision_video_fps);
        sd(edit_flow, s.vision_flow_shift, "%.1f");
        sd(edit_strength, s.vision_strength, "%.2f");
        si(edit_threads, s.vision_threads);
        si(edit_batch, s.vision_batch);
        sd(edit_guidance, s.vision_guidance, "%.1f");
        if (edit_extra) SetWindowTextW(edit_extra, utf8_to_wide(s.vision_extra_args).c_str());
    }

    void apply_recipe(Settings& s, const std::string& recipe) {
        s.vision_recipe = recipe;
        if (recipe == "sd15") {
            s.vision_mode = "image"; s.vision_width = 512; s.vision_height = 512;
            s.vision_steps = 20; s.vision_cfg_scale = 7.0; s.vision_sampler = "euler_a"; s.vision_scheduler = "discrete";
        } else if (recipe == "sdxl") {
            s.vision_mode = "image"; s.vision_width = 1024; s.vision_height = 1024;
            s.vision_steps = 20; s.vision_cfg_scale = 6.0; s.vision_sampler = "euler_a"; s.vision_scheduler = "karras";
        } else if (recipe == "flux") {
            s.vision_mode = "image"; s.vision_width = 1024; s.vision_height = 1024;
            s.vision_steps = 4; s.vision_cfg_scale = 1.0; s.vision_sampler = "euler"; s.vision_scheduler = "discrete";
        } else if (recipe == "wan") {
            s.vision_mode = "video"; s.vision_width = 832; s.vision_height = 480;
            s.vision_steps = 20; s.vision_cfg_scale = 6.0; s.vision_sampler = "euler"; s.vision_scheduler = "discrete";
            s.vision_video_frames = 33; s.vision_video_fps = 16; s.vision_flow_shift = 3.0;
        }
        sync_settings_to_edits(s);
    }

    void apply_layout() {
        HWND all[] = {edit_prompt, edit_neg, edit_w, edit_h, edit_steps, edit_cfg, edit_seed,
                      edit_frames, edit_fps, edit_flow, edit_strength, edit_threads,
                      edit_batch, edit_guidance, edit_extra};
        for (HWND h : all) {
            if (!h) continue;
            bool found = false;
            for (const auto& ep : placements) {
                if (ep.h == h && ep.show) {
                    found = true;
                    RECT cur{}; GetWindowRect(h, &cur);
                    POINT pt{cur.left, cur.top}; ScreenToClient(owner, &pt);
                    if (pt.x != ep.x || pt.y != ep.y || (cur.right - cur.left) != ep.w || (cur.bottom - cur.top) != ep.hh) {
                        MoveWindow(h, ep.x, ep.y, ep.w, ep.hh, TRUE);
                    }
                    if (!IsWindowVisible(h)) ShowWindow(h, SW_SHOW);
                    break;
                }
            }
            if (!found && IsWindowVisible(h)) ShowWindow(h, SW_HIDE);
        }
    }

    void ensure_cached_bitmap(const std::string& path) {
        if (cached_bmp_path == path && cached_bmp) return;
        cached_bmp.reset();
        cached_bmp_path = path;
        if (path.empty()) return;
        std::wstring wp = utf8_to_wide(path);
        auto* raw = Gdiplus::Bitmap::FromFile(wp.c_str(), FALSE);
        if (raw && raw->GetLastStatus() == Gdiplus::Ok) {
            cached_bmp.reset(raw);
        } else {
            delete raw;
        }
    }

    void handle_wheel(int mx, int my, int delta, float mainX) {
        if (mx >= (int)mainX && mx <= (int)(mainX + left_pane_w)) {
            scroll_y = std::max(0, std::min(max_scroll_y, scroll_y - (delta > 0 ? 48 : -48)));
            InvalidateRect(owner, nullptr, FALSE);
        }
    }

    void start_engine_install(const AppPaths& paths, Settings& s, const HardwareProfile& hw, bool use_vulkan) {
        if (installing_engine.exchange(true)) return;
        cancel_engine_dl.store(false);
        {
            std::lock_guard<std::mutex> lk(eng_mu);
            eng_status = "Starting download...";
            eng_progress = 0.0;
        }
        InvalidateRect(owner, nullptr, FALSE);
        std::thread([this, paths, &s, hw, use_vulkan]() {
            std::string out_exe, err;
            bool ok = download_sd_cpp_engine(paths, use_vulkan, cancel_engine_dl,
                [this](uint64_t d, uint64_t tot, double, const std::string& phase) {
                    {
                        std::lock_guard<std::mutex> lk(eng_mu);
                        eng_status = phase;
                        eng_progress = (tot > 0) ? (double)d / (double)tot : 0.0;
                    }
                    if (owner) PostMessageW(owner, update_msg, 0, 0);
                }, out_exe, err);
            installing_engine.store(false);
            if (ok) {
                sd_cli_exe = out_exe;
                s.vision_sd_cli_path = out_exe;
                save_settings(paths, s);
                if (on_toast) on_toast("Vision engine installed!");
            } else {
                std::lock_guard<std::mutex> lk(eng_mu);
                eng_status = "Install failed: " + err;
                if (on_toast) on_toast("Vision engine install failed.");
            }
            if (owner) PostMessageW(owner, update_msg, 0, 0);
        }).detach();
    }

    void paint(Graphics& g, float mainX, float mainW, float topY, float H,
               const Theme& t, const Settings& s, const AppPaths& paths, const HardwareProfile& hw, float fs) {
        hits.clear();
        placements.clear();

        Gdiplus::Font fH(L"Segoe UI", 11.5f * fs, Gdiplus::FontStyleBold, Gdiplus::UnitPoint);
        Gdiplus::Font fBold(L"Segoe UI", 9.0f * fs, Gdiplus::FontStyleBold, Gdiplus::UnitPoint);
        Gdiplus::Font fReg(L"Segoe UI", 8.8f * fs, Gdiplus::FontStyleRegular, Gdiplus::UnitPoint);
        Gdiplus::Font fSmall(L"Segoe UI", 8.0f * fs, Gdiplus::FontStyleRegular, Gdiplus::UnitPoint);
        Gdiplus::Font fMicro(L"Segoe UI", 7.3f * fs, Gdiplus::FontStyleBold, Gdiplus::UnitPoint);
        Gdiplus::Font fMono(L"Consolas", 8.0f * fs, Gdiplus::FontStyleRegular, Gdiplus::UnitPoint);

        auto sched = [&](HWND h, float bx, float by, float bw, float bh, float cTop, float cBot) {
            bool vis = (by >= cTop + 2.0f && by + bh <= cBot - 2.0f);
            placements.push_back({h, (int)bx + 8, (int)by + 5, std::max(20, (int)bw - 16), std::max(16, (int)bh - 10), vis});
        };
        auto draw_edit = [&](HWND h, float bx, float by, float bw, float bh, float cTop, float cBot) {
            fill_stroke_surface_rect(g, bx, by, bw, bh, 8, t.bg_surface, t.border, t);
            sched(h, bx, by, bw, bh, cTop, cBot);
        };
        auto pill_btn = [&](RectF r, const std::string& lbl, bool active, const std::string& id, int val = 0, const std::string& extra = "") {
            fill_stroke_surface_rect(g, r.X, r.Y, r.Width, r.Height, 7,
                active ? t.accent_blue : t.bg_surface,
                active ? t.accent_blue : t.border, t);
            draw_text_utf8(g, lbl, active ? fBold : fSmall, r,
                active ? Color(255, 255, 255, 255) : t.text_primary,
                Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter, true);
            hits.push_back({r, id, val, extra});
        };
        auto card_bg = [&](float x, float y, float w, float h) {
            fill_stroke_surface_rect(g, x, y, w, h, 10, t.bg_sidebar, t.border, t);
        };

        Pen div(t.border, 1.0f);

        // === TOP STUDIO HEADER BAR (48px) ===
        float hdrH = 48.0f;
        fill_surface_rect(g, mainX, topY, mainW, hdrH, 0, t.bg_sidebar, t);
        g.DrawLine(&div, mainX, topY + hdrH, mainX + mainW, topY + hdrH);

        // Left: Segmented Mode Switcher [ Image | Video ]
        float segX = mainX + 18.0f, segY = topY + 9.0f, segW = 196.0f, segH = 30.0f;
        fill_stroke_surface_rect(g, segX, segY, segW, segH, 8, t.bg_main, t.border, t);
        bool is_vid = (s.vision_mode == "video");
        fill_surface_rect(g, is_vid ? (segX + segW * 0.5f + 2) : (segX + 2), segY + 2, segW * 0.5f - 4, segH - 4, 6, t.accent_blue, t);
        draw_text_utf8(g, "Image", fBold, RectF(segX + 2, segY + 2, segW * 0.5f - 4, segH - 4),
            !is_vid ? Color(255, 255, 255, 255) : t.text_secondary, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
        draw_text_utf8(g, "Video", fBold, RectF(segX + segW * 0.5f + 2, segY + 2, segW * 0.5f - 4, segH - 4),
            is_vid ? Color(255, 255, 255, 255) : t.text_secondary, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
        hits.push_back({RectF(segX, segY, segW * 0.5f, segH), "v_mode_img", 0, ""});
        hits.push_back({RectF(segX + segW * 0.5f, segY, segW * 0.5f, segH), "v_mode_vid", 0, ""});

        // Advanced Mode toggle pill right beside Image|Video
        pill_btn(RectF(segX + segW + 10.0f, segY, 96.0f, segH),
            s.vision_advanced_mode ? "Advanced ●" : "Advanced", s.vision_advanced_mode, "v_toggle_adv");

        // Right: Compact Engine Status + Models + Logs
        float hx = mainX + mainW - 18.0f;
        hx -= 66.0f;
        pill_btn(RectF(hx, segY, 66, 30), logs_open ? "Logs ●" : "Logs", logs_open, "v_toggle_logs");
        hx -= 104.0f;
        pill_btn(RectF(hx, segY, 96, 30), "Get Models", false, "v_open_inst");

        if (installing_engine.load()) {
            std::string es; double ep = 0.0;
            { std::lock_guard<std::mutex> lk(eng_mu); es = eng_status; ep = eng_progress; }
            hx -= 178.0f;
            fill_stroke_surface_rect(g, hx, segY, 170, 30, 7, t.bg_surface, t.accent_blue, t);
            fill_round_rect(g, hx + 8, segY + 21, std::max(8.0f, 154.0f * (float)ep), 4, 2, t.accent_blue);
            draw_text_utf8(g, es, fMicro, RectF(hx + 8, segY + 3, 154, 16), t.text_primary, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentCenter, true);
        } else if (sd_cli_exe.empty()) {
            hx -= 120.0f;
            pill_btn(RectF(hx, segY, 112, 30), "Install Engine", true, "v_inst_vk");
            hx -= 94.0f;
            pill_btn(RectF(hx, segY, 86, 30), "CPU Build", false, "v_inst_cpu");
        } else {
            hx -= 136.0f;
            RectF rEng(hx, segY, 128, 30);
            fill_stroke_surface_rect(g, rEng.X, rEng.Y, rEng.Width, rEng.Height, 7, t.bg_surface, t.border, t);
            SolidBrush gdot(t.accent_green);
            g.FillEllipse(&gdot, rEng.X + 10.0f, rEng.Y + 11.0f, 8.0f, 8.0f);
            draw_text_utf8(g, "sd-cli Ready", fSmall, RectF(rEng.X + 24, rEng.Y, rEng.Width - 30, rEng.Height),
                t.accent_green, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentCenter, true);
            hits.push_back({rEng, "v_locate_exe", 0, ""});
        }

        // === BODY SPLIT ===
        float bodyY = topY + hdrH;
        left_pane_w = std::clamp(mainW * 0.36f, 320.0f, 410.0f);
        float rightX = mainX + left_pane_w + 1.0f;
        float rightW = std::max(260.0f, mainW - left_pane_w - 1.0f);
        g.DrawLine(&div, mainX + left_pane_w, bodyY, mainX + left_pane_w, H);

        // === LEFT STUDIO COLUMN: 3 Sub-Tabs + Scrollable Body + Sticky Footer ===
        float cx = mainX + 18.0f;
        float cw = left_pane_w - 36.0f;

        // Sub-tabs bar (Simple: Create | Models; Advanced: Create | Models | Advanced)
        float tabY = bodyY + 12.0f;
        float tabH = 30.0f;
        int n_tabs = s.vision_advanced_mode ? 3 : 2;
        if (!s.vision_advanced_mode && studio_tab > 1) studio_tab = 0;
        float tabW = (cw - (float)(n_tabs - 1) * 4.0f) / (float)n_tabs;
        static const char* stabs[] = {"Create", "Models", "Advanced"};
        for (int k = 0; k < n_tabs; ++k) {
            RectF tr(cx + k * (tabW + 4.0f), tabY, tabW, tabH);
            bool act = (studio_tab == k);
            if (act) fill_stroke_surface_rect(g, tr.X, tr.Y, tr.Width, tr.Height, 7, t.bg_surface_active, t.accent_blue, t);
            else fill_surface_rect(g, tr.X, tr.Y, tr.Width, tr.Height, 7, t.bg_surface, t);
            draw_text_utf8(g, stabs[k], act ? fBold : fSmall, tr, act ? t.accent_blue : t.text_secondary,
                Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
            hits.push_back({tr, "v_stab", k, ""});
        }

        float footerH = runner.running.load() ? 86.0f : 72.0f;
        float clipTop = tabY + tabH + 10.0f;
        float clipBot = H - footerH;
        float startY = clipTop + 4.0f;
        float y = startY - (float)scroll_y;

        auto toggle_row = [&](const std::string& lbl, bool on, const std::string& id) {
            draw_text_utf8(g, lbl, fSmall, RectF(cx + 2, y + 3, cw - 50, 20), t.text_primary, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentCenter, true);
            RectF tr(cx + cw - 42, y + 2, 40, 22);
            draw_toggle_switch(g, tr.X, tr.Y, on, t);
            hits.push_back({tr, id, 0, ""});
            y += 30.0f;
        };

        g.SetClip(RectF(mainX, clipTop, left_pane_w, std::max(40.0f, clipBot - clipTop)));

        if (studio_tab == 0) {
            // --- CREATE TAB (Clean, spacious, intuitive) ---
            draw_text_utf8(g, "Prompt", fBold, RectF(cx, y, cw, 18), t.text_primary); y += 22.0f;
            draw_edit(edit_prompt, cx, y, cw, 92, clipTop, clipBot); y += 100.0f;

            // Collapsible negative prompt
            RectF rNegTog(cx, y, cw, 22);
            draw_text_utf8(g, std::string(neg_expanded ? "▾  Negative prompt" : "+  Add negative prompt"),
                fSmall, rNegTog, t.text_muted, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentCenter);
            hits.push_back({rNegTog, "v_toggle_neg", 0, ""});
            y += 24.0f;
            if (neg_expanded) {
                draw_edit(edit_neg, cx, y, cw, 48, clipTop, clipBot); y += 56.0f;
            }
            y += 8.0f;

            // Active Model Card
            draw_text_utf8(g, "Model", fBold, RectF(cx, y, cw, 18), t.text_primary); y += 22.0f;
            card_bg(cx, y, cw, 68);
            std::string mname = s.vision_model.empty() ? "No model selected" : wide_to_utf8(fs::path(utf8_to_wide(s.vision_model)).filename().wstring());
            draw_text_utf8(g, mname, fBold, RectF(cx + 12, y + 10, cw - 24, 18),
                s.vision_model.empty() ? t.accent_amber : t.text_primary, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentNear, true);
            {
                float bw = (cw - 36.0f) / 3.0f;
                pill_btn(RectF(cx + 12, y + 34, bw, 25), "Switch", false, "v_cycle_model");
                pill_btn(RectF(cx + 18 + bw, y + 34, bw, 25), "Browse", false, "v_pick_model");
                pill_btn(RectF(cx + 24 + 2 * bw, y + 34, bw, 25), "Download", false, "v_open_inst");
            }
            y += 84.0f;

            // Quick Recipe Presets
            draw_text_utf8(g, "Preset", fBold, RectF(cx, y, cw, 18), t.text_primary); y += 22.0f;
            {
                const char* rids[] = {"sd15", "sdxl", "flux", "wan"};
                const char* rlbls[] = {"SD 1.5", "SDXL", "FLUX", "Wan Video"};
                float bw = (cw - 18.0f) / 4.0f;
                for (int k = 0; k < 4; ++k) {
                    pill_btn(RectF(cx + k * (bw + 6.0f), y, bw, 30), rlbls[k], s.vision_recipe == rids[k], "v_recipe", k, rids[k]);
                }
                y += 44.0f;
            }

            // Size / Aspect Ratio Presets
            draw_text_utf8(g, is_vid ? "Frame Size & Duration" : "Aspect Ratio & Size", fBold, RectF(cx, y, cw, 18), t.text_primary); y += 22.0f;
            if (is_vid) {
                struct Res { int w, h; const char* lbl; };
                static const Res vres[] = {{512, 320, "512×320"}, {832, 480, "16:9 HD"}, {480, 832, "9:16 Vert"}};
                float bw = (cw - 12.0f) / 3.0f;
                for (int k = 0; k < 3; ++k) {
                    pill_btn(RectF(cx + k * (bw + 6.0f), y, bw, 30), vres[k].lbl,
                        s.vision_width == vres[k].w && s.vision_height == vres[k].h,
                        "v_res", (vres[k].w << 16) | vres[k].h);
                }
                y += 38.0f;
                const int fvals[] = {17, 33, 49};
                const char* flbls[] = {"1s (17f)", "2s (33f)", "3s (49f)"};
                for (int k = 0; k < 3; ++k) {
                    pill_btn(RectF(cx + k * (bw + 6.0f), y, bw, 28), flbls[k], s.vision_video_frames == fvals[k], "v_frames", fvals[k]);
                }
                y += 40.0f;
            } else {
                struct Res { int w, h; const char* lbl; };
                static const Res ires[] = {{512, 512, "1:1 512"}, {1024, 1024, "1:1 1024"}, {768, 512, "3:2"}, {512, 768, "2:3"}};
                float bw = (cw - 18.0f) / 4.0f;
                for (int k = 0; k < 4; ++k) {
                    pill_btn(RectF(cx + k * (bw + 6.0f), y, bw, 30), ires[k].lbl,
                        s.vision_width == ires[k].w && s.vision_height == ires[k].h,
                        "v_res", (ires[k].w << 16) | ires[k].h);
                }
                y += 44.0f;
            }

            if (s.vision_advanced_mode) {
                draw_text_utf8(g, "Quick Advanced Controls", fBold, RectF(cx, y, cw, 18), t.accent_blue); y += 22.0f;
                float w4 = (cw - 18.0f) / 4.0f;
                draw_text_utf8(g, "Steps", fMicro, RectF(cx, y, w4, 14), t.text_muted);
                draw_text_utf8(g, "CFG", fMicro, RectF(cx + (w4 + 6), y, w4, 14), t.text_muted);
                draw_text_utf8(g, "Batch", fMicro, RectF(cx + 2 * (w4 + 6), y, w4, 14), t.text_muted);
                draw_text_utf8(g, "Seed", fMicro, RectF(cx + 3 * (w4 + 6), y, w4, 14), t.text_muted);
                y += 16.0f;
                draw_edit(edit_steps, cx, y, w4, 28, clipTop, clipBot);
                draw_edit(edit_cfg, cx + (w4 + 6), y, w4, 28, clipTop, clipBot);
                draw_edit(edit_batch, cx + 2 * (w4 + 6), y, w4, 28, clipTop, clipBot);
                draw_edit(edit_seed, cx + 3 * (w4 + 6), y, w4, 28, clipTop, clipBot);
                y += 36.0f;
                float hw2 = (cw - 6.0f) * 0.5f;
                pill_btn(RectF(cx, y, hw2, 26), "Sampler: " + s.vision_sampler, false, "v_cycle_sampler");
                pill_btn(RectF(cx + hw2 + 6, y, hw2, 26), "More in Advanced ->", false, "v_stab", 2);
                y += 36.0f;
            }

            if (is_offline_effective()) {
                fill_stroke_surface_rect(g, cx, y, cw, 32, 8, t.bg_surface, t.accent_amber, t);
                draw_text_utf8(g, "Offline mode — local models ready to generate.", fMicro, RectF(cx + 12, y, cw - 24, 32),
                    t.accent_amber, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentCenter, true);
                y += 40.0f;
            }
        }
        else if (studio_tab == 1) {
            // --- MODELS & COMPONENTS TAB ---
            auto comp_card = [&](const char* title, const std::string& val, const char* pick_id, const char* clr_id, const char* hint) {
                card_bg(cx, y, cw, 56);
                draw_text_utf8(g, title, fBold, RectF(cx + 12, y + 7, cw - 108, 18), t.text_primary);
                std::string fn = val.empty() ? hint : wide_to_utf8(fs::path(utf8_to_wide(val)).filename().wstring());
                draw_text_utf8(g, fn, fMicro, RectF(cx + 12, y + 28, cw - 108, 18),
                    val.empty() ? t.text_muted : t.accent_blue, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentCenter, true);
                pill_btn(RectF(cx + cw - 90, y + 15, 50, 26), "Pick", false, pick_id);
                if (!val.empty()) pill_btn(RectF(cx + cw - 34, y + 15, 24, 26), "×", false, clr_id);
                y += 64.0f;
            };
            comp_card("Main Model", s.vision_model, "v_pick_model", "v_clr_model", "Required (.safetensors / .gguf)");
            comp_card("VAE", s.vision_vae, "v_pick_vae", "v_clr_vae", "Auto / optional");
            comp_card("CLIP-L Encoder", s.vision_clip_l, "v_pick_clipl", "v_clr_clipl", "Needed for FLUX");
            comp_card("T5-XXL Encoder", s.vision_t5xxl, "v_pick_t5", "v_clr_t5", "Needed for FLUX / Wan");
            comp_card("LoRA Folder", s.vision_lora_dir, "v_pick_lora", "v_clr_lora", "Optional directory");
            comp_card("Init Image (img2img)", s.vision_init_image, "v_pick_init", "v_clr_init", "Optional starting image");
            if (!s.vision_init_image.empty()) {
                draw_text_utf8(g, "Denoising Strength (0.05 – 1.0)", fSmall, RectF(cx, y + 4, cw - 92, 22), t.text_muted);
                draw_edit(edit_strength, cx + cw - 84, y, 84, 28, clipTop, clipBot);
                y += 38.0f;
            }
            comp_card("External Models Folder", s.vision_extra_models_dir, "v_pick_extdir", "v_clr_extdir", "ComfyUI / A1111 folder");
            pill_btn(RectF(cx, y, cw, 32), "+ Download Models from Hugging Face", true, "v_open_inst");
            y += 42.0f;
        }
        else {
            // --- TUNE TAB (Sampling, Dimensions, VRAM & CLI) ---
            draw_text_utf8(g, "Sampling", fBold, RectF(cx, y, cw, 18), t.text_primary); y += 22.0f;
            {
                float w3 = (cw - 48.0f) / 3.0f;
                draw_text_utf8(g, "Steps", fMicro, RectF(cx, y, w3, 14), t.text_muted);
                draw_text_utf8(g, "CFG", fMicro, RectF(cx + w3 + 6, y, w3, 14), t.text_muted);
                draw_text_utf8(g, "Seed (-1=rand)", fMicro, RectF(cx + 2 * (w3 + 6), y, w3, 14), t.text_muted);
                y += 16.0f;
                draw_edit(edit_steps, cx, y, w3, 28, clipTop, clipBot);
                draw_edit(edit_cfg, cx + w3 + 6, y, w3, 28, clipTop, clipBot);
                draw_edit(edit_seed, cx + 2 * (w3 + 6), y, w3, 28, clipTop, clipBot);
                pill_btn(RectF(cx + cw - 30, y, 30, 28), "↻", false, "v_rand_seed");
                y += 36.0f;

                float hw2 = (cw - 6.0f) * 0.5f;
                pill_btn(RectF(cx, y, hw2, 26), "Sampler: " + s.vision_sampler, false, "v_cycle_sampler");
                pill_btn(RectF(cx + hw2 + 6, y, hw2, 26), "Sched: " + s.vision_scheduler, false, "v_cycle_sched");
                y += 34.0f;

                // Batch, Distilled Guidance (FLUX), CLIP Skip, RNG Type
                float w2 = (cw - 8.0f) * 0.5f;
                draw_text_utf8(g, "Batch Count (1-8)", fMicro, RectF(cx, y, w2, 14), t.text_muted);
                draw_text_utf8(g, "Distilled Guidance (FLUX)", fMicro, RectF(cx + w2 + 8, y, w2, 14), t.text_muted);
                y += 16.0f;
                draw_edit(edit_batch, cx, y, w2, 28, clipTop, clipBot);
                draw_edit(edit_guidance, cx + w2 + 8, y, w2, 28, clipTop, clipBot);
                y += 36.0f;

                draw_text_utf8(g, "CLIP Skip", fMicro, RectF(cx, y, w2, 14), t.text_muted);
                draw_text_utf8(g, "RNG Type", fMicro, RectF(cx + w2 + 8, y, w2, 14), t.text_muted);
                y += 16.0f;
                {
                    const int cs_vals[] = {-1, 1, 2};
                    const char* cs_lbls[] = {"Auto", "1", "2"};
                    float cbw = (w2 - 8.0f) / 3.0f;
                    for (int k = 0; k < 3; ++k) {
                        pill_btn(RectF(cx + k * (cbw + 4.0f), y, cbw, 26), cs_lbls[k], s.vision_clip_skip == cs_vals[k], "v_clip_skip", cs_vals[k]);
                    }
                    float rbw = (w2 - 4.0f) * 0.5f;
                    pill_btn(RectF(cx + w2 + 8, y, rbw, 26), "CUDA", s.vision_rng != "std_default", "v_rng", 0, "cuda");
                    pill_btn(RectF(cx + w2 + 8 + rbw + 4, y, rbw, 26), "Std", s.vision_rng == "std_default", "v_rng", 1, "std_default");
                }
                y += 38.0f;
            }

            draw_text_utf8(g, "Exact Dimensions", fBold, RectF(cx, y, cw, 18), t.text_primary); y += 22.0f;
            {
                float hw2 = (cw - 8.0f) * 0.5f;
                draw_text_utf8(g, "Width", fMicro, RectF(cx, y, hw2, 14), t.text_muted);
                draw_text_utf8(g, "Height", fMicro, RectF(cx + hw2 + 8, y, hw2, 14), t.text_muted);
                y += 16.0f;
                draw_edit(edit_w, cx, y, hw2, 28, clipTop, clipBot);
                draw_edit(edit_h, cx + hw2 + 8, y, hw2, 28, clipTop, clipBot);
                y += 38.0f;
            }

            if (is_vid) {
                draw_text_utf8(g, "Video Parameters", fBold, RectF(cx, y, cw, 18), t.text_primary); y += 22.0f;
                float w3 = (cw - 12.0f) / 3.0f;
                draw_text_utf8(g, "Frames", fMicro, RectF(cx, y, w3, 14), t.text_muted);
                draw_text_utf8(g, "FPS", fMicro, RectF(cx + w3 + 6, y, w3, 14), t.text_muted);
                draw_text_utf8(g, "Flow Shift", fMicro, RectF(cx + 2 * (w3 + 6), y, w3, 14), t.text_muted);
                y += 16.0f;
                draw_edit(edit_frames, cx, y, w3, 28, clipTop, clipBot);
                draw_edit(edit_fps, cx + w3 + 6, y, w3, 28, clipTop, clipBot);
                draw_edit(edit_flow, cx + 2 * (w3 + 6), y, w3, 28, clipTop, clipBot);
                y += 36.0f;
                const char* fmts[] = {"avi", "webp", "webm"};
                for (int k = 0; k < 3; ++k) {
                    pill_btn(RectF(cx + k * (w3 + 6), y, w3, 24), fmts[k], s.vision_video_format == fmts[k], "v_vfmt", k, fmts[k]);
                }
                y += 36.0f;
            }

            draw_text_utf8(g, "Memory & Hardware", fBold, RectF(cx, y, cw, 18), t.accent_blue); y += 22.0f;
            toggle_row("Offload weights to CPU", s.vision_offload_cpu, "v_t_offload");
            toggle_row("CLIP / T5 encoder on CPU", s.vision_clip_on_cpu, "v_t_clipcpu");
            toggle_row("VAE Tiling (saves VRAM)", s.vision_vae_tiling, "v_t_vaetile");
            toggle_row("VAE on CPU", s.vision_vae_on_cpu, "v_t_vaecpu");
            toggle_row("Flash Attention", s.vision_flash_attn, "v_t_fa");
            toggle_row("Auto-pause LLM when generating", s.vision_auto_pause_llm, "v_t_pause");

            draw_text_utf8(g, "Weight Quant & Threads", fMicro, RectF(cx, y, cw, 14), t.text_muted); y += 18.0f;
            {
                const char* wtypes[] = {"auto", "f16", "q8_0", "q4_0", "q4_k"};
                float bw = (cw - 78.0f - 16.0f) / 5.0f;
                for (int k = 0; k < 5; ++k) {
                    pill_btn(RectF(cx + k * (bw + 4.0f), y, bw, 26), wtypes[k], s.vision_weight_type == wtypes[k], "v_wtype", k, wtypes[k]);
                }
                draw_edit(edit_threads, cx + cw - 70, y, 70, 26, clipTop, clipBot);
                y += 38.0f;
            }

            draw_text_utf8(g, "Extra sd-cli Flags (optional)", fMicro, RectF(cx, y, cw, 14), t.text_muted); y += 18.0f;
            draw_edit(edit_extra, cx, y, cw, 28, clipTop, clipBot); y += 36.0f;

            RectF rCliTog(cx, y, cw, 22);
            draw_text_utf8(g, std::string(cli_preview_expanded ? "▾  Hide CLI command" : "▸  Show CLI command"),
                fMicro, rCliTog, t.text_muted, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentCenter);
            hits.push_back({rCliTog, "v_toggle_cli", 0, ""});
            y += 24.0f;
            if (cli_preview_expanded) {
                std::string preview_cmd = build_sd_cli_preview(sd_cli_exe, s, get_edit_utf8(edit_prompt), get_edit_utf8(edit_neg), "out");
                fill_stroke_surface_rect(g, cx, y, cw, 56, 8, t.bg_code, t.border, t);
                draw_text_utf8(g, preview_cmd, fMono, RectF(cx + 8, y + 6, cw - 16, 44), t.accent_green);
                y += 64.0f;
            }
        }

        float totalH = (y + (float)scroll_y) - startY + 20.0f;
        max_scroll_y = std::max(0, (int)(totalH - (clipBot - clipTop)));
        scroll_y = std::max(0, std::min(max_scroll_y, scroll_y));
        g.ResetClip();

        // === STICKY FOOTER GENERATE BAR ===
        float fy = H - footerH;
        g.DrawLine(&div, mainX, fy, mainX + left_pane_w, fy);
        fill_surface_rect(g, mainX, fy + 1, left_pane_w, footerH - 1, 0, t.bg_sidebar, t);
        if (runner.running.load()) {
            RectF rCan(cx, fy + 12, cw, 36);
            fill_surface_rect(g, rCan.X, rCan.Y, rCan.Width, rCan.Height, 8, t.accent_red, t);
            draw_text_utf8(g, "Cancel Generation", fBold, rCan, Color(255, 255, 255, 255), Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
            hits.push_back({rCan, "v_cancel_gen", 0, ""});
            float p = (float)runner.progress.load();
            fill_round_rect(g, cx, fy + 54, cw, 7, 3.5f, t.bg_surface_active);
            fill_round_rect(g, cx, fy + 54, std::max(8.0f, cw * p), 7, 3.5f, t.accent_blue);
            draw_text_utf8(g, runner.get_status(), fMicro, RectF(cx, fy + 64, cw, 16), t.text_muted, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter, true);
        } else {
            RectF rGen(cx, fy + 14, cw, 40);
            fill_surface_rect(g, rGen.X, rGen.Y, rGen.Width, rGen.Height, 9, t.accent_blue, t);
            draw_text_utf8(g, is_vid ? "Generate Video" : "Generate Image", fBold, rGen,
                Color(255, 255, 255, 255), Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
            hits.push_back({rGen, "v_generate", 0, ""});
        }

        // === RIGHT PREVIEW CANVAS STAGE ===
        float rx = rightX + 20.0f;
        float rw = rightW - 40.0f;
        float barY = bodyY + 12.0f;
        bool has_sel = (selected_output >= 0 && selected_output < (int)gallery.size());
        float actionBarH = has_sel ? 38.0f : 0.0f;
        if (has_sel) {
            const auto& cur = gallery[selected_output];
            float ax = rx;
            auto ab = [&](const char* lbl, const char* id, float w, bool acc = false) {
                if (ax + w > rx + rw) return;
                pill_btn(RectF(ax, barY, w, 28), lbl, acc, id);
                ax += w + 6.0f;
            };
            ab("Hyper Web", "v_open_hw", 92, true);
            ab("Save", "v_save_out", 58);
            if (!cur.is_video) ab("Use Init", "v_use_init", 68);
            ab("Folder", "v_open_dir", 60);
            ab("Delete", "v_del_out", 60);
        }

        float galleryH = gallery.empty() ? 0.0f : 84.0f;
        float logH = logs_open ? 132.0f : 0.0f;
        float stageY = barY + actionBarH;
        float stageH = std::max(140.0f, H - stageY - galleryH - logH - 22.0f);

        fill_stroke_surface_rect(g, rx, stageY, rw, stageH, 12, t.bg_sidebar, t.border, t);

        if (has_sel) {
            const auto& cur = gallery[selected_output];
            if (cur.is_video) {
                draw_icon(g, "film", rx + rw * 0.5f - 28, stageY + stageH * 0.5f - 62, 56, t.accent_blue);
                draw_text_utf8(g, cur.filename, fBold, RectF(rx + 20, stageY + stageH * 0.5f + 2, rw - 40, 22),
                    t.text_primary, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter, true);
                char vb[128];
                std::snprintf(vb, sizeof(vb), "%.2f MB  ·  %dx%d  ·  %.1fs", cur.size_bytes / (1024.0 * 1024.0), cur.width, cur.height, cur.elapsed_sec);
                draw_text_utf8(g, vb, fSmall, RectF(rx + 20, stageY + stageH * 0.5f + 26, rw - 40, 18),
                    t.text_muted, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
                pill_btn(RectF(rx + rw * 0.5f - 84, stageY + stageH * 0.5f + 54, 168, 34), "▶ Play in Hyper Web", true, "v_open_hw");
            } else {
                ensure_cached_bitmap(cur.full_path);
                if (cached_bmp && cached_bmp->GetWidth() > 0 && cached_bmp->GetHeight() > 0) {
                    float iw = (float)cached_bmp->GetWidth();
                    float ih = (float)cached_bmp->GetHeight();
                    float pad = 18.0f;
                    float scale = std::min((rw - pad * 2) / iw, (stageH - pad * 2 - 22.0f) / ih);
                    float dw = iw * scale, dh = ih * scale;
                    float dx = rx + (rw - dw) * 0.5f;
                    float dy = stageY + (stageH - 22.0f - dh) * 0.5f;
                    g.DrawImage(cached_bmp.get(), dx, dy, dw, dh);
                    char ib[160];
                    std::snprintf(ib, sizeof(ib), "%dx%d  ·  %.1fs  ·  %s",
                        (int)iw, (int)ih, cur.elapsed_sec, cur.filename.c_str());
                    draw_text_utf8(g, ib, fMicro, RectF(rx + 12, stageY + stageH - 22, rw - 24, 18),
                        t.text_muted, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter, true);
                } else {
                    draw_text_utf8(g, "Unable to decode preview image.", fSmall, RectF(rx, stageY, rw, stageH),
                        t.text_muted, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
                }
            }
        } else {
            draw_icon(g, is_vid ? "film" : "vision", rx + rw * 0.5f - 24, stageY + stageH * 0.5f - 54, 48, t.text_muted);
            draw_text_utf8(g, is_vid ? "Create your first video" : "Create your first image", fH,
                RectF(rx + 20, stageY + stageH * 0.5f + 2, rw - 40, 26),
                t.text_primary, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
            draw_text_utf8(g, "Write a prompt on the left and click Generate.", fSmall,
                RectF(rx + 20, stageY + stageH * 0.5f + 30, rw - 40, 22),
                t.text_muted, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
        }

        float nextY = stageY + stageH + 10.0f;
        if (logs_open) {
            fill_stroke_surface_rect(g, rx, nextY, rw, logH - 10.0f, 8, t.bg_code, t.border, t);
            auto ls = runner.get_logs_snapshot();
            std::string txt;
            size_t st_i = ls.size() > 7 ? ls.size() - 7 : 0;
            for (size_t i = st_i; i < ls.size(); ++i) txt += ls[i] + "\n";
            if (txt.empty()) txt = "(No logs yet)";
            draw_text_utf8(g, txt, fMono, RectF(rx + 10, nextY + 6, rw - 20, logH - 22.0f), t.text_secondary);
            nextY += logH;
        }

        if (!gallery.empty()) {
            draw_text_utf8(g, "Recent", fMicro, RectF(rx, nextY, rw, 14), t.text_muted);
            nextY += 16.0f;
            float gx = rx;
            for (int i = 0; i < (int)gallery.size() && gx + 92.0f <= rx + rw; ++i) {
                bool sel = (i == selected_output);
                RectF card(gx, nextY, 88, 58);
                fill_stroke_surface_rect(g, card.X, card.Y, card.Width, card.Height, 7,
                    sel ? t.bg_surface_active : t.bg_surface,
                    sel ? t.accent_blue : t.border, t, sel ? 1.8f : 1.0f);
                draw_icon(g, gallery[i].is_video ? "film" : "vision", card.X + 34, card.Y + 8, 20, sel ? t.accent_blue : t.text_secondary);
                draw_text_utf8(g, gallery[i].filename, fMicro, RectF(card.X + 4, card.Y + 33, card.Width - 8, 18),
                    t.text_primary, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter, true);
                hits.push_back({card, "v_sel_out", i, ""});
                gx += 94.0f;
            }
        }

        apply_layout();
    }

    bool handle_click(int mx, int my, Settings& s, const AppPaths& paths, const HardwareProfile& hw, const Theme& t) {
        for (int i = (int)hits.size() - 1; i >= 0; --i) {
            const auto& h = hits[i];
            if (!pt_in_rect(mx, my, h.rc)) continue;

            if (h.id == "v_inst_vk") { start_engine_install(paths, s, hw, true); return true; }
            if (h.id == "v_inst_cpu") { start_engine_install(paths, s, hw, false); return true; }
            if (h.id == "v_locate_exe") {
                std::string fp = pick_open_file_dialog(owner, L"Executable (*.exe)\0*.exe\0All Files (*.*)\0*.*\0");
                if (!fp.empty()) {
                    s.vision_sd_cli_path = fp;
                    sd_cli_exe = fp;
                    save_settings(paths, s);
                    if (on_toast) on_toast("Updated sd-cli.exe path.");
                    InvalidateRect(owner, nullptr, FALSE);
                }
                return true;
            }
            if (h.id == "v_mode_img") { s.vision_mode = "image"; save_settings(paths, s); InvalidateRect(owner, nullptr, FALSE); return true; }
            if (h.id == "v_mode_vid") { s.vision_mode = "video"; save_settings(paths, s); InvalidateRect(owner, nullptr, FALSE); return true; }
            if (h.id == "v_toggle_adv") {
                sync_edits_to_settings(s);
                s.vision_advanced_mode = !s.vision_advanced_mode;
                if (!s.vision_advanced_mode && studio_tab > 1) studio_tab = 0;
                if (s.vision_advanced_mode) studio_tab = 2;
                scroll_y = 0;
                save_settings(paths, s);
                InvalidateRect(owner, nullptr, FALSE);
                return true;
            }
            if (h.id == "v_clip_skip") { s.vision_clip_skip = h.val; save_settings(paths, s); InvalidateRect(owner, nullptr, FALSE); return true; }
            if (h.id == "v_rng")       { s.vision_rng = h.extra; save_settings(paths, s); InvalidateRect(owner, nullptr, FALSE); return true; }
            if (h.id == "v_recipe") { sync_edits_to_settings(s); apply_recipe(s, h.extra); save_settings(paths, s); InvalidateRect(owner, nullptr, FALSE); return true; }
            if (h.id == "v_stab") { sync_edits_to_settings(s); studio_tab = h.val; scroll_y = 0; InvalidateRect(owner, nullptr, FALSE); return true; }
            if (h.id == "v_toggle_neg") { neg_expanded = !neg_expanded; InvalidateRect(owner, nullptr, FALSE); return true; }
            if (h.id == "v_toggle_cli") { cli_preview_expanded = !cli_preview_expanded; InvalidateRect(owner, nullptr, FALSE); return true; }
            if (h.id == "v_clr_model") { s.vision_model.clear(); save_settings(paths, s); InvalidateRect(owner, nullptr, FALSE); return true; }
            if (h.id == "v_clr_extdir") { s.vision_extra_models_dir.clear(); save_settings(paths, s); refresh_assets(paths, s, hw); InvalidateRect(owner, nullptr, FALSE); return true; }
            if (h.id == "v_toggle_comp") { components_expanded = !components_expanded; InvalidateRect(owner, nullptr, FALSE); return true; }
            if (h.id == "v_toggle_logs") { logs_open = !logs_open; InvalidateRect(owner, nullptr, FALSE); return true; }
            if (h.id == "v_cycle_model") {
                refresh_assets(paths, s, hw);
                std::vector<std::string> main_models;
                for (const auto& m : models) {
                    if (m.category == "checkpoint" || m.category == "diffusion") main_models.push_back(m.full_path);
                }
                if (!main_models.empty()) {
                    auto it = std::find(main_models.begin(), main_models.end(), s.vision_model);
                    size_t idx = (it == main_models.end()) ? 0 : (((size_t)(it - main_models.begin()) + 1) % main_models.size());
                    s.vision_model = main_models[idx];
                    save_settings(paths, s);
                    InvalidateRect(owner, nullptr, FALSE);
                } else {
                    if (on_toast) on_toast("No models found yet. Click Download or Browse File.");
                }
                return true;
            }
            if (h.id == "v_pick_model") {
                std::string fp = pick_open_file_dialog(owner, L"Model Weights (*.safetensors;*.gguf;*.ckpt)\0*.safetensors;*.gguf;*.ckpt\0All Files (*.*)\0*.*\0");
                if (!fp.empty()) { s.vision_model = fp; save_settings(paths, s); InvalidateRect(owner, nullptr, FALSE); }
                return true;
            }
            if (h.id == "v_pick_extdir") {
                std::string d = pick_folder_dialog(owner, L"Select External Vision Models Folder");
                if (!d.empty()) { s.vision_extra_models_dir = d; save_settings(paths, s); refresh_assets(paths, s, hw); InvalidateRect(owner, nullptr, FALSE); }
                return true;
            }
            if (h.id == "v_open_inst") {
                open_vision_installer_window(owner, paths, hw, &s, t, [this, paths, &s, hw](const std::string& p, const std::string& cat) {
                    if (!p.empty()) {
                        if (cat == "vae") s.vision_vae = p;
                        else if (cat == "text_encoder") {
                            std::string low = p; std::transform(low.begin(), low.end(), low.begin(), [](unsigned char c) { return (char)std::tolower(c); });
                            if (low.find("clip_l") != std::string::npos) s.vision_clip_l = p;
                            else s.vision_t5xxl = p;
                        } else if (cat != "lora") {
                            s.vision_model = p;
                        }
                        save_settings(paths, s);
                    }
                    refresh_assets(paths, s, hw);
                    if (owner) PostMessageW(owner, update_msg, 0, 0);
                });
                return true;
            }
            auto pick_w = [&](std::string& dst, const wchar_t* flt) {
                std::string fp = pick_open_file_dialog(owner, flt);
                if (!fp.empty()) { dst = fp; save_settings(paths, s); InvalidateRect(owner, nullptr, FALSE); }
            };
            if (h.id == "v_pick_vae")   { pick_w(s.vision_vae, L"VAE (*.safetensors;*.gguf;*.ckpt)\0*.safetensors;*.gguf;*.ckpt\0All (*.*)\0*.*\0"); return true; }
            if (h.id == "v_clr_vae")    { s.vision_vae.clear(); save_settings(paths, s); InvalidateRect(owner, nullptr, FALSE); return true; }
            if (h.id == "v_pick_clipl") { pick_w(s.vision_clip_l, L"CLIP (*.safetensors;*.gguf)\0*.safetensors;*.gguf\0All (*.*)\0*.*\0"); return true; }
            if (h.id == "v_clr_clipl")  { s.vision_clip_l.clear(); save_settings(paths, s); InvalidateRect(owner, nullptr, FALSE); return true; }
            if (h.id == "v_pick_t5")    { pick_w(s.vision_t5xxl, L"T5 (*.safetensors;*.gguf)\0*.safetensors;*.gguf\0All (*.*)\0*.*\0"); return true; }
            if (h.id == "v_clr_t5")     { s.vision_t5xxl.clear(); save_settings(paths, s); InvalidateRect(owner, nullptr, FALSE); return true; }
            if (h.id == "v_pick_lora")  { std::string d = pick_folder_dialog(owner, L"Select LoRA Folder"); if (!d.empty()) { s.vision_lora_dir = d; save_settings(paths, s); InvalidateRect(owner, nullptr, FALSE); } return true; }
            if (h.id == "v_clr_lora")   { s.vision_lora_dir.clear(); save_settings(paths, s); InvalidateRect(owner, nullptr, FALSE); return true; }
            if (h.id == "v_pick_init")  { pick_w(s.vision_init_image, L"Images (*.png;*.jpg;*.jpeg;*.webp)\0*.png;*.jpg;*.jpeg;*.webp\0All (*.*)\0*.*\0"); return true; }
            if (h.id == "v_clr_init")   { s.vision_init_image.clear(); save_settings(paths, s); InvalidateRect(owner, nullptr, FALSE); return true; }

            if (h.id == "v_res") {
                s.vision_width = (h.val >> 16) & 0xFFFF;
                s.vision_height = h.val & 0xFFFF;
                sync_settings_to_edits(s); save_settings(paths, s); InvalidateRect(owner, nullptr, FALSE); return true;
            }
            if (h.id == "v_frames") { s.vision_video_frames = h.val; sync_settings_to_edits(s); save_settings(paths, s); InvalidateRect(owner, nullptr, FALSE); return true; }
            if (h.id == "v_vfmt")   { s.vision_video_format = h.extra; save_settings(paths, s); InvalidateRect(owner, nullptr, FALSE); return true; }
            if (h.id == "v_rand_seed") { s.vision_seed = -1; sync_settings_to_edits(s); save_settings(paths, s); InvalidateRect(owner, nullptr, FALSE); return true; }
            if (h.id == "v_cycle_sampler") {
                static const char* samps[] = {"euler_a", "euler", "heun", "dpm2", "dpm++2s_a", "dpm++2m", "lcm"};
                int idx = 0; for (int k = 0; k < 7; ++k) if (s.vision_sampler == samps[k]) idx = k;
                s.vision_sampler = samps[(idx + 1) % 7];
                save_settings(paths, s); InvalidateRect(owner, nullptr, FALSE); return true;
            }
            if (h.id == "v_cycle_sched") {
                static const char* schs[] = {"discrete", "karras", "exponential", "ays", "gits"};
                int idx = 0; for (int k = 0; k < 5; ++k) if (s.vision_scheduler == schs[k]) idx = k;
                s.vision_scheduler = schs[(idx + 1) % 5];
                save_settings(paths, s); InvalidateRect(owner, nullptr, FALSE); return true;
            }
            if (h.id == "v_t_offload") { s.vision_offload_cpu = !s.vision_offload_cpu; save_settings(paths, s); InvalidateRect(owner, nullptr, FALSE); return true; }
            if (h.id == "v_t_clipcpu") { s.vision_clip_on_cpu = !s.vision_clip_on_cpu; save_settings(paths, s); InvalidateRect(owner, nullptr, FALSE); return true; }
            if (h.id == "v_t_vaetile") { s.vision_vae_tiling = !s.vision_vae_tiling; save_settings(paths, s); InvalidateRect(owner, nullptr, FALSE); return true; }
            if (h.id == "v_t_vaecpu")  { s.vision_vae_on_cpu = !s.vision_vae_on_cpu; save_settings(paths, s); InvalidateRect(owner, nullptr, FALSE); return true; }
            if (h.id == "v_t_fa")      { s.vision_flash_attn = !s.vision_flash_attn; save_settings(paths, s); InvalidateRect(owner, nullptr, FALSE); return true; }
            if (h.id == "v_t_pause")   { s.vision_auto_pause_llm = !s.vision_auto_pause_llm; save_settings(paths, s); InvalidateRect(owner, nullptr, FALSE); return true; }
            if (h.id == "v_wtype")     { s.vision_weight_type = h.extra; save_settings(paths, s); InvalidateRect(owner, nullptr, FALSE); return true; }

            if (h.id == "v_cancel_gen") { runner.cancel(); InvalidateRect(owner, nullptr, FALSE); return true; }
            if (h.id == "v_generate") {
                sync_edits_to_settings(s);
                save_settings(paths, s);
                if (sd_cli_exe.empty()) { if (on_toast) on_toast("Install sd-cli.exe engine first."); return true; }
                if (s.vision_model.empty()) { if (on_toast) on_toast("Select or download a model first."); return true; }
                if (s.vision_auto_pause_llm && on_before_generate) on_before_generate();
                runner.run_async(sd_cli_exe, s, hw, paths, get_edit_utf8(edit_prompt), get_edit_utf8(edit_neg),
                    [this]() { if (owner) PostMessageW(owner, update_msg, 0, 0); },
                    [this, paths, s, hw](bool ok, const std::string& out_path, const std::string& msg) {
                        if (ok) {
                            refresh_assets(paths, s, hw);
                            for (int k = 0; k < (int)gallery.size(); ++k) {
                                if (gallery[k].full_path == out_path) { selected_output = k; break; }
                            }
                        }
                        if (on_toast) on_toast(msg);
                        if (owner) PostMessageW(owner, update_msg, 0, 0);
                    });
                InvalidateRect(owner, nullptr, FALSE);
                return true;
            }
            if (h.id == "v_sel_out") { selected_output = h.val; InvalidateRect(owner, nullptr, FALSE); return true; }
            if (h.id == "v_open_hw" && selected_output >= 0 && selected_output < (int)gallery.size()) {
                open_hyper_web_file(owner, paths, t, fs::path(utf8_to_wide(gallery[selected_output].full_path)));
                return true;
            }
            if (h.id == "v_save_out" && selected_output >= 0 && selected_output < (int)gallery.size()) {
                const auto& cur = gallery[selected_output];
                std::string dest = pick_save_file_dialog(owner, cur.filename);
                if (!dest.empty()) {
                    std::error_code ec;
                    fs::copy_file(fs::path(utf8_to_wide(cur.full_path)), fs::path(utf8_to_wide(dest)), fs::copy_options::overwrite_existing, ec);
                    if (on_toast) on_toast(ec ? "Failed to save file." : "Saved output!");
                }
                return true;
            }
            if (h.id == "v_open_dir") {
                ShellExecuteW(owner, L"open", paths.vision_outputs_dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                return true;
            }
            if (h.id == "v_use_init" && selected_output >= 0 && selected_output < (int)gallery.size()) {
                s.vision_init_image = gallery[selected_output].full_path;
                components_expanded = true;
                save_settings(paths, s);
                if (on_toast) on_toast("Set as Init Image (img2img).");
                InvalidateRect(owner, nullptr, FALSE);
                return true;
            }
            if (h.id == "v_del_out" && selected_output >= 0 && selected_output < (int)gallery.size()) {
                std::error_code ec;
                fs::path p(utf8_to_wide(gallery[selected_output].full_path));
                fs::remove(p, ec);
                fs::remove(fs::path(p.wstring() + L".json"), ec);
                cached_bmp.reset();
                cached_bmp_path.clear();
                refresh_assets(paths, s, hw);
                InvalidateRect(owner, nullptr, FALSE);
                return true;
            }
        }
        return false;
    }

    void shutdown() {
        cancel_engine_dl.store(true);
        runner.cancel();
        cached_bmp.reset();
        cached_bmp_path.clear();
    }
};

} // namespace hc
