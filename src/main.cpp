#define NOMINMAX
#include <windows.h>
#include <gdiplus.h>
#include <shellapi.h>

#include "agent_runtime.hpp"
#include "compare_panel.hpp"
#include "engine_manager.hpp"
#include "git_worktree.hpp"
#include "http_client.hpp"
#include "hw_detect.hpp"
#include "hyper_web.hpp"
#include "json.hpp"
#include "markdown_render.hpp"
#include "model_installer.hpp"
#include "settings_window.hpp"
#include "storage.hpp"
#include "ui_theme.hpp"
#include "vision_panel.hpp"
#include "voice_engine.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_set>
#include <vector>

namespace hc {

static constexpr UINT WM_HC_STREAM_UPDATE = WM_APP + 10;
static constexpr UINT WM_HC_STREAM_DONE   = WM_APP + 11;
static constexpr UINT WM_HC_ENGINE_STATUS = WM_APP + 12;
static constexpr UINT WM_HC_REVIEW_PROMPT = WM_APP + 13;
static constexpr UINT WM_HC_TITLE_READY   = WM_APP + 14;
static constexpr UINT WM_HC_COMPACT_DONE  = WM_APP + 15;
static constexpr UINT WM_HC_VISION_UPDATE = WM_APP + 16;
static constexpr UINT WM_HC_COMPARE_UPDATE = WM_APP + 17;
static constexpr UINT WM_HC_VOICE_TRANSCRIBED = WM_APP + 55;
static constexpr UINT WM_HC_TTS_STATE     = WM_APP + 56;
static constexpr UINT WM_HC_TRAY_NOTIFY   = WM_APP + 57;

enum class MainView { Chat, Vision, Compare };
enum class PopoverKind { None, PlusMenu, ContextInfo, ModelPicker, ReasoningEffort, SearchModal, SkillAutocomplete, WorkspacePicker, ComputerUseMode };

struct HitBox {
    RectF rc;
    std::string kind;
    int idx = -1;
    std::string extra;
};

struct CodeBlockPart {
    bool is_code = false;
    std::string lang;
    std::string text;
};

inline std::vector<CodeBlockPart> split_markdown_blocks(const std::string& md) {
    std::vector<CodeBlockPart> parts;
    size_t pos = 0;
    while (pos < md.size()) {
        size_t fence = md.find("```", pos);
        if (fence == std::string::npos) {
            std::string tail = md.substr(pos);
            if (!tail.empty()) parts.push_back({false, "", tail});
            break;
        }
        if (fence > pos) {
            parts.push_back({false, "", md.substr(pos, fence - pos)});
        }
        size_t nl = md.find('\n', fence + 3);
        if (nl == std::string::npos) {
            parts.push_back({true, "", md.substr(fence + 3)});
            break;
        }
        std::string lang = md.substr(fence + 3, nl - (fence + 3));
        while (!lang.empty() && (lang.back() == '\r' || lang.back() == ' ')) lang.pop_back();
        size_t close = md.find("```", nl + 1);
        if (close == std::string::npos) {
            parts.push_back({true, lang, md.substr(nl + 1)});
            break;
        }
        parts.push_back({true, lang, md.substr(nl + 1, close - (nl + 1))});
        pos = close + 3;
        if (pos < md.size() && md[pos] == '\r') ++pos;
        if (pos < md.size() && md[pos] == '\n') ++pos;
    }
    if (parts.empty()) parts.push_back({false, "", md});
    return parts;
}

inline std::string lang_to_ext(std::string lang, const std::string& code) {
    std::transform(lang.begin(), lang.end(), lang.begin(), [](unsigned char c) { return (char)std::tolower(c); });
    if (lang == "html" || lang == "htm") return ".html";
    if (lang == "svg") return ".svg";
    if (lang == "py" || lang == "python") return ".py";
    if (lang == "js" || lang == "javascript") return ".js";
    if (lang == "ts" || lang == "typescript") return ".ts";
    if (lang == "jsx") return ".jsx";
    if (lang == "tsx") return ".tsx";
    if (lang == "css") return ".css";
    if (lang == "cpp" || lang == "c++" || lang == "cxx") return ".cpp";
    if (lang == "c") return ".c";
    if (lang == "h" || lang == "hpp") return ".hpp";
    if (lang == "cs" || lang == "csharp") return ".cs";
    if (lang == "json") return ".json";
    if (lang == "md" || lang == "markdown") return ".md";
    if (lang == "bat" || lang == "cmd") return ".bat";
    if (lang == "ps1" || lang == "powershell") return ".ps1";
    if (lang == "sh" || lang == "bash") return ".sh";
    if (lang == "sql") return ".sql";
    if (lang == "xml") return ".xml";
    if (lang == "yaml" || lang == "yml") return ".yaml";
    if (lang == "rs" || lang == "rust") return ".rs";
    if (lang == "go") return ".go";
    if (lang == "java") return ".java";
    // Auto-detect HTML/SVG if fence had no language tag
    std::string head = code.substr(0, 200);
    std::transform(head.begin(), head.end(), head.begin(), [](unsigned char c) { return (char)std::tolower(c); });
    if (head.find("<!doctype html") != std::string::npos || head.find("<html") != std::string::npos) return ".html";
    if (head.find("<svg") != std::string::npos) return ".svg";
    return ".txt";
}

// Lightweight native Win32 Code Preview window (0% GPU!) for any non-HTML code file
struct CodePreviewState {
    std::string title;
    std::string lang;
    std::string code;
    AppPaths paths;
    Theme theme;
    HWND edit = nullptr;
    HBRUSH br = nullptr;
    RectF rCopy, rSave, rOpenExt;
};

inline LRESULT CALLBACK CodePreviewProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* st = reinterpret_cast<CodePreviewState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
    case WM_CREATE: {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        st = reinterpret_cast<CodePreviewState*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)st);
        apply_dark_titlebar(hwnd, st->theme.is_dark);
        st->br = CreateSolidBrush(st->theme.win_bg_edit);
        RECT rc; GetClientRect(hwnd, &rc);
        st->edit = CreateWindowExW(0, L"EDIT", utf8_to_wide(lf_to_crlf(st->code)).c_str(),
            WS_CHILD | WS_VISIBLE | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | ES_AUTOHSCROLL | WS_VSCROLL | WS_HSCROLL,
            16, 52, rc.right - 32, rc.bottom - 68, hwnd, (HMENU)401, GetModuleHandleW(nullptr), nullptr);
        HFONT hf = CreateFontW(-14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
            OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, FIXED_PITCH, L"Consolas");
        SendMessageW(st->edit, WM_SETFONT, (WPARAM)hf, TRUE);
        return 0;
    }
    case WM_GETMINMAXINFO: {
        auto* mmi = reinterpret_cast<MINMAXINFO*>(lp);
        mmi->ptMinTrackSize.x = 480;
        mmi->ptMinTrackSize.y = 320;
        return 0;
    }
    case WM_SIZE:
        if (st && st->edit) {
            RECT rc; GetClientRect(hwnd, &rc);
            MoveWindow(st->edit, 16, 52, std::max(100, (int)rc.right - 32), std::max(80, (int)rc.bottom - 68), TRUE);
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLOREDIT:
        if (st) {
            SetTextColor((HDC)wp, st->theme.win_fg_edit);
            SetBkColor((HDC)wp, st->theme.win_bg_edit);
            return (LRESULT)st->br;
        }
        break;
    case WM_KEYDOWN:
        if (wp == VK_ESCAPE) { DestroyWindow(hwnd); return 0; }
        break;
    case WM_LBUTTONDOWN:
        if (st) {
            int mx = (short)LOWORD(lp), my = (short)HIWORD(lp);
            if (pt_in_rect(mx, my, st->rCopy)) { set_clipboard_utf8(hwnd, st->code); return 0; }
            if (pt_in_rect(mx, my, st->rSave)) {
                std::string ext = lang_to_ext(st->lang, st->code);
                std::string dest = pick_save_file_dialog(hwnd, "code" + ext);
                if (!dest.empty()) write_text_file(fs::path(utf8_to_wide(dest)), st->code);
                return 0;
            }
            if (pt_in_rect(mx, my, st->rOpenExt)) {
                std::string ext = lang_to_ext(st->lang, st->code);
                fs::path p = st->paths.data_dir / "previews" / ("preview_" + make_id().substr(0, 6) + ext);
                write_text_file(p, st->code);
                ShellExecuteW(hwnd, L"open", p.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                return 0;
            }
        }
        break;
    case WM_PAINT:
        if (st) {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            RECT rc; GetClientRect(hwnd, &rc);
            Graphics g(hdc);
            g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
            g.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);
            SolidBrush bg(st->theme.bg_popover);
            g.FillRectangle(&bg, 0, 0, rc.right, rc.bottom);
            Gdiplus::Font fH(L"Segoe UI", 11.0f, Gdiplus::FontStyleBold, Gdiplus::UnitPoint);
            Gdiplus::Font fB(L"Segoe UI", 8.8f, Gdiplus::FontStyleBold, Gdiplus::UnitPoint);
            draw_text_utf8(g, st->title, fH, RectF(18, 12, 300, 26), st->theme.text_primary);
            float rx = (float)rc.right - 16.0f;
            st->rSave    = RectF(rx - 86, 10, 86, 28); rx -= 94;
            st->rOpenExt = RectF(rx - 118, 10, 118, 28); rx -= 126;
            st->rCopy    = RectF(rx - 74, 10, 74, 28);
            fill_round_rect(g, st->rCopy.X, st->rCopy.Y, st->rCopy.Width, st->rCopy.Height, 6, st->theme.bg_surface_active);
            draw_text_utf8(g, "Copy", fB, st->rCopy, st->theme.text_primary, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
            fill_round_rect(g, st->rOpenExt.X, st->rOpenExt.Y, st->rOpenExt.Width, st->rOpenExt.Height, 6, st->theme.bg_surface_active);
            draw_text_utf8(g, "Open External", fB, st->rOpenExt, st->theme.text_primary, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
            fill_round_rect(g, st->rSave.X, st->rSave.Y, st->rSave.Width, st->rSave.Height, 6, st->theme.accent_blue);
            draw_text_utf8(g, "Save File", fB, st->rSave, Color(255, 255, 255, 255), Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
            stroke_round_rect(g, 14, 48, (float)rc.right - 28, (float)rc.bottom - 62, 8, st->theme.border);
            EndPaint(hwnd, &ps);
            return 0;
        }
        break;
    case WM_DESTROY:
        if (st) {
            if (st->br) DeleteObject(st->br);
            delete st;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        }
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

inline void open_code_preview_window(HWND owner, const AppPaths& paths, const Theme& theme,
                                     const std::string& lang, const std::string& code) {
    static bool reg = false;
    if (!reg) {
        WNDCLASSW wc{};
        wc.lpfnWndProc = CodePreviewProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"HyperChatCodePreview";
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.style = CS_HREDRAW | CS_VREDRAW;
        RegisterClassW(&wc);
        reg = true;
    }
    auto* st = new CodePreviewState();
    st->lang = lang;
    st->code = code;
    st->paths = paths;
    st->theme = theme;
    st->title = "Code Preview (" + (lang.empty() ? "text" : lang) + ")";
    RECT orc{}; GetWindowRect(owner, &orc);
    int w = 780, h = 560;
    int x = orc.left + ((orc.right - orc.left) - w) / 2;
    int y = orc.top + ((orc.bottom - orc.top) - h) / 2;
    HWND hw = CreateWindowExW(0, L"HyperChatCodePreview", utf8_to_wide("Hyper Chat - " + st->title).c_str(),
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN | WS_VISIBLE, x, y, w, h, owner, nullptr, GetModuleHandleW(nullptr), st);
    ShowWindow(hw, SW_SHOW);
}

// Simple reusable modal text-prompt dialog (for System Message & Edit Message)
struct TextPromptState {
    std::string title;
    std::string subtitle;
    std::string initial;
    std::string ok_label;
    Theme theme;
    HWND edit = nullptr;
    HBRUSH br = nullptr;
    bool accepted = false;
    std::string result;
    RectF rOk, rCancel;
};

inline LRESULT CALLBACK TextPromptProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* st = reinterpret_cast<TextPromptState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
    case WM_CREATE: {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        st = reinterpret_cast<TextPromptState*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)st);
        apply_dark_titlebar(hwnd, st->theme.is_dark);
        st->br = CreateSolidBrush(st->theme.win_bg_edit);
        st->edit = CreateWindowExW(0, L"EDIT", utf8_to_wide(lf_to_crlf(st->initial)).c_str(),
            WS_CHILD | WS_VISIBLE | ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN | WS_VSCROLL,
            24, 66, 512, 180, hwnd, (HMENU)301, GetModuleHandleW(nullptr), nullptr);
        HFONT hf = CreateFontW(-14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
            OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
        SendMessageW(st->edit, WM_SETFONT, (WPARAM)hf, TRUE);
        SetFocus(st->edit);
        return 0;
    }
    case WM_GETMINMAXINFO: {
        auto* mmi = reinterpret_cast<MINMAXINFO*>(lp);
        mmi->ptMinTrackSize.x = 420;
        mmi->ptMinTrackSize.y = 260;
        return 0;
    }
    case WM_SIZE:
        if (st && st->edit) {
            RECT rc; GetClientRect(hwnd, &rc);
            MoveWindow(st->edit, 24, 66, std::max(200, (int)rc.right - 48), std::max(80, (int)rc.bottom - 126), TRUE);
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_CTLCOLOREDIT:
        if (st) {
            SetTextColor((HDC)wp, st->theme.win_fg_edit);
            SetBkColor((HDC)wp, st->theme.win_bg_edit);
            return (LRESULT)st->br;
        }
        break;
    case WM_KEYDOWN:
        if (wp == VK_ESCAPE) { DestroyWindow(hwnd); return 0; }
        break;
    case WM_LBUTTONDOWN:
        if (st) {
            int mx = (short)LOWORD(lp), my = (short)HIWORD(lp);
            if (pt_in_rect(mx, my, st->rOk)) {
                int len = GetWindowTextLengthW(st->edit);
                std::wstring w(len + 1, L'\0');
                GetWindowTextW(st->edit, w.data(), len + 1);
                w.resize(len);
                st->result = crlf_to_lf(wide_to_utf8(w));
                st->accepted = true;
                DestroyWindow(hwnd);
                return 0;
            }
            if (pt_in_rect(mx, my, st->rCancel)) {
                DestroyWindow(hwnd);
                return 0;
            }
        }
        break;
    case WM_PAINT:
        if (st) {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            RECT rc; GetClientRect(hwnd, &rc);
            Graphics g(hdc);
            g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
            g.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);
            SolidBrush bg(st->theme.bg_popover);
            g.FillRectangle(&bg, 0, 0, rc.right, rc.bottom);
            Gdiplus::Font fH(L"Segoe UI", 11.5f, Gdiplus::FontStyleBold, Gdiplus::UnitPoint);
            Gdiplus::Font fS(L"Segoe UI", 8.5f, Gdiplus::FontStyleRegular, Gdiplus::UnitPoint);
            Gdiplus::Font fB(L"Segoe UI", 9.5f, Gdiplus::FontStyleBold, Gdiplus::UnitPoint);
            draw_text_utf8(g, st->title, fH, RectF(22, 14, (float)rc.right - 44, 26), st->theme.text_primary, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentNear, true);
            draw_text_utf8(g, st->subtitle, fS, RectF(22, 40, (float)rc.right - 44, 18), st->theme.text_muted, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentNear, true);
            stroke_round_rect(g, 20, 62, (float)rc.right - 40, std::max(88.0f, (float)rc.bottom - 118.0f), 8, st->theme.border);
            st->rCancel = RectF((float)rc.right - 220, (float)rc.bottom - 48, 92, 32);
            st->rOk     = RectF((float)rc.right - 118, (float)rc.bottom - 48, 98, 32);
            fill_round_rect(g, st->rCancel.X, st->rCancel.Y, st->rCancel.Width, st->rCancel.Height, 8, st->theme.bg_surface_active);
            draw_text_utf8(g, "Cancel", fB, st->rCancel, st->theme.text_primary, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
            fill_round_rect(g, st->rOk.X, st->rOk.Y, st->rOk.Width, st->rOk.Height, 8, st->theme.accent_blue);
            draw_text_utf8(g, st->ok_label, fB, st->rOk, Color(255, 255, 255, 255), Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
            EndPaint(hwnd, &ps);
            return 0;
        }
        break;
    case WM_DESTROY:
        if (st && st->br) { DeleteObject(st->br); st->br = nullptr; }
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

inline bool run_text_prompt_modal(
    HWND owner, const Theme& theme,
    const std::string& title, const std::string& subtitle,
    const std::string& initial, const std::string& ok_label,
    std::string& out_text) {

    static bool reg = false;
    if (!reg) {
        WNDCLASSW wc{};
        wc.lpfnWndProc = TextPromptProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"HyperChatTextPrompt";
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.style = CS_HREDRAW | CS_VREDRAW;
        RegisterClassW(&wc);
        reg = true;
    }
    TextPromptState st;
    st.title = title; st.subtitle = subtitle; st.initial = initial;
    st.ok_label = ok_label; st.theme = theme;
    RECT orc{}; GetWindowRect(owner, &orc);
    int w = 576, h = 340;
    int x = orc.left + ((orc.right - orc.left) - w) / 2;
    int y = orc.top + ((orc.bottom - orc.top) - h) / 2;
    EnableWindow(owner, FALSE);
    HWND dlg = CreateWindowExW(0, L"HyperChatTextPrompt", utf8_to_wide(title).c_str(),
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN | WS_VISIBLE, x, y, w, h, owner, nullptr, GetModuleHandleW(nullptr), &st);
    MSG m;
    while (IsWindow(dlg) && GetMessageW(&m, nullptr, 0, 0)) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    EnableWindow(owner, TRUE);
    SetForegroundWindow(owner);
    if (st.accepted) { out_text = st.result; return true; }
    return false;
}

class HyperChatApp {
public:
    HWND hwnd = nullptr;
    HWND edit_composer = nullptr;
    HWND edit_search_modal = nullptr;
    WNDPROC orig_composer_proc = nullptr;
    WNDPROC orig_search_proc = nullptr;
    HBRUSH edit_brush = nullptr;
    HFONT ui_font = nullptr;
    std::unique_ptr<Gdiplus::Font> gf_hero, gf_sub, gf_bold, gf_reg, gf_small, gf_micro, gf_code;

    struct CachedMsgLayout {
        uint64_t hash = 0;
        std::vector<CodeBlockPart> parts;
        std::vector<MdLayout> md_layouts;
        std::vector<float> part_heights;
        float user_bw = 110.0f;
        float total_h = 0.0f;
    };
    std::unordered_map<std::string, CachedMsgLayout> msg_layout_cache;

    static uint64_t fnv1a_str(uint64_t h, const std::string& s) {
        for (unsigned char c : s) { h ^= c; h *= 1099511628211ULL; }
        h ^= 0xFF; h *= 1099511628211ULL;
        return h;
    }
    static uint64_t fnv1a_i64(uint64_t h, int64_t v) {
        h ^= (uint64_t)v; h *= 1099511628211ULL;
        return h;
    }

    AppPaths paths;
    HardwareProfile hw;
    Settings settings;
    Theme theme;
    LlamaEngineManager engine;
    ReviewGate review_gate;

    std::vector<ModelInfo> installed_models;
    std::vector<Conversation> conversations;
    std::vector<std::string> open_tab_ids;
    int active_conv_idx = 0;

    std::vector<Attachment> pending_attachments;
    bool sidebar_visible = true;
    MainView active_view = MainView::Chat;
    VisionStudio vision_studio;
    ComparePanel compare_panel;
    PopoverKind popover = PopoverKind::None;
    std::string search_modal_query;
    int search_modal_sel = 0;
    std::string skill_prefix;
    std::vector<std::string> skill_matches;
    std::vector<std::string> skill_descs;
    int skill_sel = 0;
    size_t skill_tok_start = 0;
    size_t skill_tok_end = 0;

    float scroll_y = 0.0f;
    float target_scroll_y = 0.0f;
    float max_scroll_y = 0.0f;
    float sidebar_anim_w = 236.0f;
    float popover_anim = 1.0f;
    float pulse_phase = 0.0f;
    bool anim_timer_on = false;
    int anim_timer_ms = 0;
    LARGE_INTEGER qpc_freq{};
    LARGE_INTEGER last_anim_qpc{};
    RECT pulse_dirty_rc{0, 0, 0, 0};
    bool tracking_mouse_leave = false;
    int hover_hit_idx = -1;
    std::string hover_kind;
    int hover_idx = -1;
    std::vector<HitBox> hits;

    static constexpr UINT_PTR TIMER_ANIM = 1;
    static constexpr UINT_PTR TIMER_IDLE_REAP = 2;

    struct ActiveChatJob {
        std::string conv_id;
        std::string slot_id; // "" = Main engine, else PoolSlot.id
        std::string model_file;
        std::atomic<bool> running{true};
        std::atomic<bool> cancel{false};
    };

    struct QueuedMessage {
        std::string id;
        std::string raw_text;
        std::vector<Attachment> attachments;
    };

    struct FinishedJobEvent {
        std::string conv_id;
        bool cancelled = false;
        std::string notify_title;
        std::string notify_body;
    };

    std::mutex state_mu;
    mutable std::mutex jobs_mu;
    std::unordered_map<std::string, std::shared_ptr<ActiveChatJob>> active_jobs;
    std::unordered_map<std::string, std::vector<QueuedMessage>> queued_messages;
    std::unordered_map<std::string, QueuedMessage> immediate_send_pending;
    std::vector<FinishedJobEvent> finished_job_events;
    std::string selected_chat_slot_id; // "" = Main engine, or a ready PoolSlot.id
    std::atomic<bool> engine_loading{false};
    std::atomic<bool> engine_error{false};

    bool is_conv_streaming(const std::string& cid) const {
        std::lock_guard<std::mutex> lk(jobs_mu);
        auto it = active_jobs.find(cid);
        return it != active_jobs.end() && it->second && it->second->running.load();
    }
    bool is_active_conv_streaming() {
        return is_conv_streaming(active_conv().id);
    }
    bool any_chat_job_running() const {
        std::lock_guard<std::mutex> lk(jobs_mu);
        for (const auto& kv : active_jobs) if (kv.second && kv.second->running.load()) return true;
        return false;
    }
    int active_job_count() const {
        int n = 0;
        {
            std::lock_guard<std::mutex> lk(jobs_mu);
            for (const auto& kv : active_jobs) if (kv.second && kv.second->running.load()) ++n;
        }
        if (compare_panel.running.load()) ++n;
        return n;
    }
    float loading_angle = 0.0f;
    std::string engine_status = "Initializing engine...";
    std::string toast_text;
    ULONGLONG toast_until = 0;
    bool tray_icon_added = false;
    std::string last_notified_review_sig;
    bool last_compare_running = false;
    bool swallow_enter_char = false;
    int last_composer_lines = 1;

    // Backbuffer cached to avoid reallocating DIB every paint
    HDC back_dc = nullptr;
    HBITMAP back_bmp = nullptr;
    int back_w = 0, back_h = 0;

    // Layout anchors computed each frame for child edits & popovers
    RectF composer_rect;
    RectF btn_plus_rect;
    RectF btn_fmt_rect;
    RectF btn_mic_rect;
    RectF btn_ws_rect;
    RectF btn_ctx_rect;
    RectF btn_cu_rect;
    RectF btn_model_rect;
    RectF btn_reason_rect;
    RectF btn_send_rect;
    float right_controls_left_x = 0.0f;

    // Sub-Agent (Swarm) Chat Inspector state
    std::string inspect_swarm_msg_id;
    int inspect_swarm_idx = -1;
    float swarm_scroll_y = 0.0f;
    float swarm_max_scroll_y = 0.0f;
    bool swarm_reason_expanded = true;

    bool is_inspecting_swarm() const {
        return active_view == MainView::Chat && !inspect_swarm_msg_id.empty() && inspect_swarm_idx >= 0;
    }
    void close_swarm_inspector() {
        inspect_swarm_msg_id.clear();
        inspect_swarm_idx = -1;
        swarm_scroll_y = 0.0f;
        swarm_max_scroll_y = 0.0f;
    }

    static const char* pick_welcome_greeting(const std::string& conv_id) {
        static const char* const kGreetings[] = {
            "Hello there",
            "What are we building?",
            "Ready when you are",
            "Local, fast, offline-ready",
            "Drop a prompt or a file",
            "What's on the bench today?",
            "Zero cloud. All yours.",
            "Got something to ship?",
            "Let's break something and fix it",
            "New slate. What's next?",
            "Ask away",
            "Warming up the VRAM",
            "What's the problem to solve?",
            "Pick a task, let's roll"
        };
        constexpr size_t N = sizeof(kGreetings) / sizeof(kGreetings[0]);
        uint64_t h = fnv1a_str(14695981039346656037ULL, conv_id);
        return kGreetings[h % N];
    }

    static std::string short_cu_label(const std::string& mode) {
        if (mode == "turbo") return "CU: Turbo";
        if (mode == "request_review") return "CU: Review";
        if (mode == "closed_turbo") return "CU: Closed";
        return "CU: Closed Rev";
    }

    bool format_bar_open = false;
    bool format_preview_on = false;

    // Collapsible code blocks (closed by default!)
    std::unordered_set<std::string> expanded_code_blocks;
    static std::string code_block_key(const std::string& msg_id, int part_idx) {
        return msg_id + "#" + std::to_string(part_idx);
    }
    static int count_lines_in_text(const std::string& txt) {
        if (txt.empty()) return 0;
        int n = 1 + (int)std::count(txt.begin(), txt.end(), '\n');
        if (!txt.empty() && txt.back() == '\n') --n;
        return std::max(1, n);
    }

    // Native Voice STT (whisper.cpp) & TTS (Windows SAPI / Piper)
    VoiceRecorder voice_recorder;
    VoiceTtsPlayer tts_player;
    std::atomic<bool> transcribing_voice{false};
    std::mutex voice_mu;
    std::string voice_transcribed_text;
    std::string voice_error_text;

    // Git Worktree workspace cache
    std::vector<GitWorktreeInfo> cached_worktrees;
    std::string cached_git_branch;
    bool cached_is_git = false;

    void refresh_workspace_git_info() {
        cached_worktrees = list_git_worktrees(settings.workspace_dir);
        cached_is_git = !cached_worktrees.empty();
        cached_git_branch = cached_is_git ? detect_git_branch(settings.workspace_dir) : "";
    }

    static std::string build_work_summary(const ChatMessage& m) {
        int n_swarms = (int)m.swarm_results.size();
        int n_web = 0, n_other = 0;
        bool any_running = false;
        for (const auto& sw : m.swarm_results) {
            if (sw.status == "running") any_running = true;
            for (const auto& wtc : sw.tool_calls) {
                if (wtc.status == "running") any_running = true;
                if (wtc.name == "web_search" || wtc.name == "fetch_url") ++n_web;
                else ++n_other;
            }
        }
        for (const auto& tc : m.tool_calls) {
            if (tc.status == "running") any_running = true;
            if (tc.name == "web_search" || tc.name == "fetch_url") ++n_web;
            else if (tc.name != "spawn_subagent" && tc.name != "spawn_swarm") ++n_other;
        }
        std::vector<std::string> parts;
        if (n_swarms > 0) parts.push_back(std::to_string(n_swarms) + (n_swarms == 1 ? " agent swarmed" : " agents swarmed"));
        if (n_web > 0)    parts.push_back(std::to_string(n_web) + (n_web == 1 ? " web search" : " web searches"));
        if (n_other > 0)  parts.push_back(std::to_string(n_other) + (n_other == 1 ? " tool" : " tools"));

        std::string head = m.reasoning.empty() ? "Work process" : "Reasoning";
        if (!parts.empty()) {
            head += "  ·  ";
            for (size_t i = 0; i < parts.size(); ++i) {
                if (i > 0) head += ", ";
                head += parts[i];
            }
        }
        if (any_running) head += " (working...)";
        return head;
    }

    void wrap_composer_selection(const std::string& prefix, const std::string& suffix, const std::string& placeholder) {
        if (!edit_composer) return;
        DWORD s0 = 0, s1 = 0;
        SendMessageW(edit_composer, EM_GETSEL, (WPARAM)&s0, (LPARAM)&s1);
        int len = GetWindowTextLengthW(edit_composer);
        std::wstring full(len + 1, L'\0');
        if (len > 0) GetWindowTextW(edit_composer, full.data(), len + 1);
        full.resize(len);

        std::wstring wpre = utf8_to_wide(prefix);
        std::wstring wsuf = utf8_to_wide(suffix);
        std::wstring wph  = utf8_to_wide(placeholder);
        std::wstring sel  = (s1 > s0 && s1 <= (DWORD)full.size()) ? full.substr(s0, s1 - s0) : L"";
        std::wstring rep  = wpre + (sel.empty() ? wph : sel) + wsuf;
        SendMessageW(edit_composer, EM_REPLACESEL, TRUE, (LPARAM)rep.c_str());
        if (sel.empty()) {
            DWORD ns0 = s0 + (DWORD)wpre.size();
            DWORD ns1 = ns0 + (DWORD)wph.size();
            SendMessageW(edit_composer, EM_SETSEL, ns0, ns1);
        } else {
            DWORD nend = s0 + (DWORD)rep.size();
            SendMessageW(edit_composer, EM_SETSEL, nend, nend);
        }
        SetFocus(edit_composer);
        InvalidateRect(hwnd, nullptr, FALSE);
    }

    void prefix_composer_line(const std::string& prefix) {
        if (!edit_composer) return;
        DWORD s0 = 0, s1 = 0;
        SendMessageW(edit_composer, EM_GETSEL, (WPARAM)&s0, (LPARAM)&s1);
        int len = GetWindowTextLengthW(edit_composer);
        std::wstring full(len + 1, L'\0');
        if (len > 0) GetWindowTextW(edit_composer, full.data(), len + 1);
        full.resize(len);
        size_t ls = s0;
        while (ls > 0 && full[ls - 1] != L'\n') --ls;
        std::wstring wpre = utf8_to_wide(prefix);
        full.insert(ls, wpre);
        SetWindowTextW(edit_composer, full.c_str());
        DWORD npos = s0 + (DWORD)wpre.size();
        SendMessageW(edit_composer, EM_SETSEL, npos, npos);
        SetFocus(edit_composer);
        InvalidateRect(hwnd, nullptr, FALSE);
    }

    void init_state() {
        paths = AppPaths::resolve();
        hw = detect_hardware();
        settings = load_settings(paths, hw);
        g_force_offline_mode.store(settings.offline_mode);
        refresh_workspace_git_info();
        theme = Theme::make(settings.theme, settings.accent_color, settings.appear_rounded_aa, settings.appear_rich_surfaces);
        installed_models = scan_models(paths.models_dir, hw);
        if (!installed_models.empty()) {
            bool found = false;
            for (const auto& m : installed_models) if (m.filename == settings.target_model) found = true;
            if (!found) settings.target_model = installed_models[0].filename;
        }
        conversations = load_all_conversations(paths);
        if (conversations.empty()) {
            Conversation c;
            c.id = make_id();
            c.title = "New chat";
            c.created_at = c.updated_at = now_unix();
            conversations.push_back(std::move(c));
        }
        active_conv_idx = 0;
        open_tab_ids = {conversations[0].id};
    }

    Conversation& active_conv() {
        if (conversations.empty()) {
            Conversation c; c.id = make_id(); c.title = "New chat"; c.created_at = c.updated_at = now_unix();
            conversations.push_back(std::move(c));
            active_conv_idx = 0;
        }
        if (active_conv_idx < 0 || active_conv_idx >= (int)conversations.size()) active_conv_idx = 0;
        return conversations[active_conv_idx];
    }

    void show_toast(const std::string& msg) {
        toast_text = msg;
        toast_until = GetTickCount64() + 3000;
        InvalidateRect(hwnd, nullptr, FALSE);
    }

    bool is_main_window_focused() const {
        return hwnd && GetForegroundWindow() == hwnd && !IsIconic(hwnd) && IsWindowVisible(hwnd);
    }

    bool is_watching_chat(const std::string& cid) {
        if (!is_main_window_focused() || active_view != MainView::Chat) return false;
        std::lock_guard<std::mutex> lk(state_mu);
        return active_conv().id == cid;
    }

    void send_windows_notification(const std::string& title, const std::string& body, bool is_warning = false) {
        if (!hwnd) return;
        NOTIFYICONDATAW nid{};
        nid.cbSize = sizeof(nid);
        nid.hWnd = hwnd;
        nid.uID = 101;
        if (!tray_icon_added) {
            nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
            nid.uCallbackMessage = WM_HC_TRAY_NOTIFY;
            nid.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
            wcsncpy_s(nid.szTip, L"Hyper Chat", _TRUNCATE);
            if (Shell_NotifyIconW(NIM_ADD, &nid)) {
                tray_icon_added = true;
            } else {
                return;
            }
        }
        NOTIFYICONDATAW info{};
        info.cbSize = sizeof(info);
        info.hWnd = hwnd;
        info.uID = 101;
        info.uFlags = NIF_INFO;
        info.dwInfoFlags = is_warning ? NIIF_WARNING : NIIF_INFO;
        std::wstring wt = utf8_to_wide(title);
        std::wstring wb = utf8_to_wide(body);
        wcsncpy_s(info.szInfoTitle, wt.c_str(), _TRUNCATE);
        wcsncpy_s(info.szInfo, wb.c_str(), _TRUNCATE);
        Shell_NotifyIconW(NIM_MODIFY, &info);

        if (GetForegroundWindow() != hwnd) {
            FLASHWINFO fw{};
            fw.cbSize = sizeof(fw);
            fw.hwnd = hwnd;
            fw.dwFlags = FLASHW_TRAY | FLASHW_TIMERNOFG;
            fw.uCount = 3;
            fw.dwTimeout = 0;
            FlashWindowEx(&fw);
        }
    }

    void cleanup_tray_icon() {
        if (!tray_icon_added || !hwnd) return;
        NOTIFYICONDATAW nid{};
        nid.cbSize = sizeof(nid);
        nid.hWnd = hwnd;
        nid.uID = 101;
        Shell_NotifyIconW(NIM_DELETE, &nid);
        tray_icon_added = false;
    }

    void maybe_notify_pending_review() {
        bool pending = false;
        std::string who, headline, tool, desc;
        {
            std::lock_guard<std::mutex> rlk(review_gate.mu);
            pending = review_gate.pending;
            who = review_gate.requester;
            headline = review_gate.headline;
            tool = review_gate.tool_name;
            desc = review_gate.summary;
        }
        if (!pending) {
            last_notified_review_sig.clear();
            return;
        }
        if (!settings.notify_on_permission) return;
        std::string sig = who + "|" + tool + "|" + headline + "|" + desc;
        if (sig == last_notified_review_sig) return;
        last_notified_review_sig = sig;
        if (is_main_window_focused() && active_view == MainView::Chat) return;
        std::string title = "Hyper Chat - Permission Required";
        std::string body = !headline.empty() ? headline : (who + " wants to run " + tool);
        if (!desc.empty() && body.size() + desc.size() < 220) body += "\n" + desc;
        send_windows_notification(title, body, true);
    }

    void recreate_ui_font() {
        if (ui_font) DeleteObject(ui_font);
        int h = (int)std::round(-15.0 * settings.ui_font_scale);
        ui_font = CreateFontW(h, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
            OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            settings.appear_rounded_aa ? CLEARTYPE_QUALITY : NONANTIALIASED_QUALITY,
            DEFAULT_PITCH, L"Segoe UI");
        float fs = (float)settings.ui_font_scale;
        gf_hero  = std::make_unique<Gdiplus::Font>(L"Segoe UI", 22.0f * fs, Gdiplus::FontStyleBold, Gdiplus::UnitPoint);
        gf_sub   = std::make_unique<Gdiplus::Font>(L"Segoe UI", 11.0f * fs, Gdiplus::FontStyleRegular, Gdiplus::UnitPoint);
        gf_bold  = std::make_unique<Gdiplus::Font>(L"Segoe UI", 9.6f * fs, Gdiplus::FontStyleBold, Gdiplus::UnitPoint);
        gf_reg   = std::make_unique<Gdiplus::Font>(L"Segoe UI", 9.6f * fs, Gdiplus::FontStyleRegular, Gdiplus::UnitPoint);
        gf_small = std::make_unique<Gdiplus::Font>(L"Segoe UI", 8.4f * fs, Gdiplus::FontStyleRegular, Gdiplus::UnitPoint);
        gf_micro = std::make_unique<Gdiplus::Font>(L"Segoe UI", 7.6f * fs, Gdiplus::FontStyleBold, Gdiplus::UnitPoint);
        gf_code  = std::make_unique<Gdiplus::Font>(L"Consolas", 9.0f * fs, Gdiplus::FontStyleRegular, Gdiplus::UnitPoint);
        msg_layout_cache.clear();
        if (edit_composer) SendMessageW(edit_composer, WM_SETFONT, (WPARAM)ui_font, TRUE);
        if (edit_search_modal) SendMessageW(edit_search_modal, WM_SETFONT, (WPARAM)ui_font, TRUE);
        if (vision_studio.edits_created) vision_studio.update_font(ui_font);
        if (compare_panel.controls_created) compare_panel.update_font(ui_font);
    }

    void ensure_anim_timer() {
        if (!hwnd) return;
        int want_ms = 0;
        if (!settings.is_hyper_mode()) {
            bool motion = false;
            if (settings.anim_smooth_scroll && std::abs(target_scroll_y - scroll_y) > 0.8f) motion = true;
            if (settings.anim_transitions && popover != PopoverKind::None && popover_anim < 0.995f) motion = true;
            float sb_target = sidebar_visible ? 236.0f : 0.0f;
            if (settings.anim_sidebar_pulse && std::abs(sb_target - sidebar_anim_w) > 0.5f) motion = true;
            if (motion) want_ms = 15;
            else if (settings.anim_sidebar_pulse && (any_chat_job_running() || compare_panel.running.load() || engine_loading.load())) want_ms = 80; // Low-CPU pulse/spinner (~12 FPS)
        }
        if (want_ms != anim_timer_ms) {
            if (want_ms > 0) {
                if (qpc_freq.QuadPart == 0) QueryPerformanceFrequency(&qpc_freq);
                if (anim_timer_ms == 0) QueryPerformanceCounter(&last_anim_qpc);
                SetTimer(hwnd, TIMER_ANIM, (UINT)want_ms, nullptr);
                anim_timer_on = true;
            } else {
                KillTimer(hwnd, TIMER_ANIM);
                anim_timer_on = false;
            }
            anim_timer_ms = want_ms;
        }
    }

    void on_anim_tick() {
        if (settings.is_hyper_mode()) {
            scroll_y = target_scroll_y;
            sidebar_anim_w = sidebar_visible ? 236.0f : 0.0f;
            popover_anim = 1.0f;
            ensure_anim_timer();
            return;
        }
        if (qpc_freq.QuadPart == 0) QueryPerformanceFrequency(&qpc_freq);
        LARGE_INTEGER now{};
        QueryPerformanceCounter(&now);
        float dt = (last_anim_qpc.QuadPart > 0)
            ? (float)((double)(now.QuadPart - last_anim_qpc.QuadPart) / (double)qpc_freq.QuadPart)
            : 0.016f;
        last_anim_qpc = now;
        dt = std::clamp(dt, 0.004f, 0.050f);

        bool full_dirty = false;
        if (settings.anim_smooth_scroll) {
            float diff = target_scroll_y - scroll_y;
            if (std::abs(diff) <= 0.8f) {
                if (scroll_y != target_scroll_y) { scroll_y = target_scroll_y; full_dirty = true; }
            } else {
                float a = 1.0f - std::exp(-18.0f * dt);
                scroll_y += diff * a;
                full_dirty = true;
            }
        } else {
            if (scroll_y != target_scroll_y) { scroll_y = target_scroll_y; full_dirty = true; }
        }
        if (settings.anim_transitions && popover != PopoverKind::None && popover_anim < 1.0f) {
            popover_anim = std::min(1.0f, popover_anim + dt * 7.5f);
            full_dirty = true;
        } else {
            popover_anim = 1.0f;
        }
        float sb_target = sidebar_visible ? 236.0f : 0.0f;
        bool pulse_only = false;
        if (settings.anim_sidebar_pulse) {
            float sdiff = sb_target - sidebar_anim_w;
            if (std::abs(sdiff) <= 0.5f) {
                if (sidebar_anim_w != sb_target) { sidebar_anim_w = sb_target; full_dirty = true; }
            } else {
                float sa = 1.0f - std::exp(-20.0f * dt);
                sidebar_anim_w += sdiff * sa;
                full_dirty = true;
            }
            if (is_active_conv_streaming()) {
                pulse_phase += dt * 7.0f;
                if (!full_dirty) pulse_only = true;
            }
            if (engine_loading.load()) {
                loading_angle = std::fmod(loading_angle + dt * 340.0f, 360.0f);
                full_dirty = true;
            }
        } else {
            if (sidebar_anim_w != sb_target) { sidebar_anim_w = sb_target; full_dirty = true; }
        }
        ensure_anim_timer();
        if (full_dirty) {
            InvalidateRect(hwnd, nullptr, FALSE);
        } else if (pulse_only && pulse_dirty_rc.right > pulse_dirty_rc.left) {
            InvalidateRect(hwnd, &pulse_dirty_rc, FALSE);
        }
    }

    void set_popover(PopoverKind pk) {
        popover = pk;
        if (pk != PopoverKind::None && settings.anim_transitions) {
            popover_anim = 0.0f;
            ensure_anim_timer();
        } else {
            popover_anim = 1.0f;
        }
    }

    void toggle_sidebar() {
        sidebar_visible = !sidebar_visible;
        if (settings.anim_sidebar_pulse) ensure_anim_timer();
        else sidebar_anim_w = sidebar_visible ? 236.0f : 0.0f;
        InvalidateRect(hwnd, nullptr, FALSE);
    }

    void scroll_to_bottom(bool instant = false) {
        target_scroll_y = 999999.0f;
        if (instant || !settings.anim_smooth_scroll) scroll_y = 999999.0f;
        else ensure_anim_timer();
    }

    bool is_hovered(const std::string& kind, int idx = 0) const {
        return settings.anim_hover && hover_kind == kind && hover_idx == idx;
    }

    void refresh_models() {
        installed_models = scan_models(paths.models_dir, hw);
        InvalidateRect(hwnd, nullptr, FALSE);
    }

    ModelInfo current_model_info() const {
        for (const auto& m : installed_models) {
            if (m.filename == settings.target_model) return m;
        }
        ModelInfo fallback;
        fallback.filename = settings.target_model;
        fallback.family = settings.target_model.empty() ? "No model" : settings.target_model;
        fallback.size_badge = "";
        return fallback;
    }

    int calc_context_tokens() {
        const auto& c = active_conv();
        std::string sys = c.system_message.empty() ? settings.system_message : c.system_message;
        int total = estimate_tokens(sys);
        int last_server_prompt = 0;
        for (const auto& m : c.messages) {
            if (m.stats.tokens > 0 && m.role == "assistant") total += m.stats.tokens;
            else total += estimate_tokens(m.content);
            for (const auto& a : m.attachments) total += estimate_tokens(a.content);
            if (m.role == "user" && m.stats.tokens > 0) last_server_prompt = m.stats.tokens;
        }
        for (const auto& a : pending_attachments) total += estimate_tokens(a.content);
        return std::max(total, last_server_prompt);
    }

    void boot_engine_async(bool force_restart) {
        if (settings.target_model.empty()) {
            engine_loading.store(false);
            engine_error.store(false);
            {
                std::lock_guard<std::mutex> lk(state_mu);
                engine_status = "No model installed - click No model to download";
            }
            ensure_anim_timer();
            InvalidateRect(hwnd, nullptr, FALSE);
            return;
        }
        engine_loading.store(true);
        engine_error.store(false);
        {
            std::lock_guard<std::mutex> lk(state_mu);
            engine_status = "Loading " + current_model_info().family + " " + current_model_info().size_badge + "...";
        }
        ensure_anim_timer();
        InvalidateRect(hwnd, nullptr, FALSE);
        Settings s_copy = settings;
        AppPaths p_copy = paths;
        HardwareProfile hw_copy = hw;
        std::thread([this, s_copy, p_copy, hw_copy, force_restart]() {
            std::string msg;
            bool ok = engine.ensure_main_running(p_copy, s_copy, hw_copy, force_restart, msg);
            engine_loading.store(false);
            engine_error.store(!ok);
            {
                std::lock_guard<std::mutex> lk(state_mu);
                engine_status = ok ? msg : ("Engine offline: " + msg);
            }
            if (hwnd) PostMessageW(hwnd, WM_HC_ENGINE_STATUS, ok ? 1 : 0, 0);
        }).detach();
    }

    void cancel_conv_generation(const std::string& cid) {
        std::shared_ptr<ActiveChatJob> job;
        {
            std::lock_guard<std::mutex> lk(jobs_mu);
            auto it = active_jobs.find(cid);
            if (it != active_jobs.end()) job = it->second;
        }
        if (job) {
            job->cancel.store(true);
            review_gate.resolve(false);
            abort_streams_for(job->cancel);
            show_toast("Stopping...");
            InvalidateRect(hwnd, nullptr, FALSE);
        }
    }

    void cancel_active_generation() {
        cancel_conv_generation(active_conv().id);
    }

    void cancel_all_generations() {
        std::vector<std::shared_ptr<ActiveChatJob>> snap;
        {
            std::lock_guard<std::mutex> lk(jobs_mu);
            for (auto& kv : active_jobs) if (kv.second) snap.push_back(kv.second);
        }
        for (auto& j : snap) j->cancel.store(true);
        compare_panel.shutdown();
        review_gate.resolve(false);
        abort_all_active_streams();
    }

    void start_new_chat() {
        active_view = MainView::Chat;
        close_swarm_inspector();
        vision_studio.hide_edits();
        compare_panel.hide_edits();
        Conversation c;
        c.id = make_id();
        c.title = "New chat";
        c.created_at = c.updated_at = now_unix();
        conversations.insert(conversations.begin(), std::move(c));
        active_conv_idx = 0;
        if (std::find(open_tab_ids.begin(), open_tab_ids.end(), conversations[0].id) == open_tab_ids.end()) {
            open_tab_ids.push_back(conversations[0].id);
        }
        pending_attachments.clear();
        scroll_y = 0.0f;
        target_scroll_y = 0.0f;
        set_popover(PopoverKind::None);
        SetWindowTextW(edit_composer, L"");
        SetFocus(edit_composer);
        InvalidateRect(hwnd, nullptr, FALSE);
    }

    void select_conversation_by_id(const std::string& id) {
        for (int i = 0; i < (int)conversations.size(); ++i) {
            if (conversations[i].id == id) {
                active_view = MainView::Chat;
                close_swarm_inspector();
                vision_studio.hide_edits();
                compare_panel.hide_edits();
                msg_layout_cache.clear();
                active_conv_idx = i;
                if (std::find(open_tab_ids.begin(), open_tab_ids.end(), id) == open_tab_ids.end()) {
                    open_tab_ids.push_back(id);
                }
                scroll_to_bottom(true);
                set_popover(PopoverKind::None);
                ShowWindow(edit_search_modal, SW_HIDE);
                InvalidateRect(hwnd, nullptr, FALSE);
                return;
            }
        }
    }

    void attach_file_from_path(const std::string& path_str) {
        fs::path p(utf8_to_wide(path_str));
        std::error_code ec;
        if (!fs::exists(p, ec) || !fs::is_regular_file(p, ec)) return;
        uint64_t sz = fs::file_size(p, ec);
        std::string img_mime = guess_image_mime(p);
        if (!img_mime.empty()) {
            if (sz > 10ULL * 1024ULL * 1024ULL) {
                show_toast("Image > 10 MB skipped: " + p.filename().string());
                return;
            }
            Attachment a;
            a.name = p.filename().string();
            a.path = wide_to_utf8(p.wstring());
            a.size_bytes = sz;
            a.is_image = true;
            a.mime_type = img_mime;
            pending_attachments.push_back(std::move(a));
            std::string mm = LlamaEngineManager::resolve_mmproj_for_model(paths, settings, settings.target_model);
            show_toast(mm.empty()
                ? ("Attached image " + p.filename().string() + " (add mmproj for VLM)")
                : ("Attached image " + p.filename().string() + " [VLM ready]"));
            return;
        }
        if (sz > 512ULL * 1024ULL) {
            show_toast("File > 512 KB skipped: " + p.filename().string());
            return;
        }
        Attachment a;
        a.name = p.filename().string();
        a.path = wide_to_utf8(p.wstring());
        a.size_bytes = sz;
        a.content = read_text_file(p);
        pending_attachments.push_back(std::move(a));
        show_toast("Attached " + p.filename().string());
    }

    std::string get_composer_text() const {
        if (!edit_composer) return {};
        int len = GetWindowTextLengthW(edit_composer);
        if (len <= 0) return {};
        std::wstring w(len + 1, L'\0');
        GetWindowTextW(edit_composer, w.data(), len + 1);
        w.resize(len);
        return wide_to_utf8(w);
    }

    void insert_selected_skill(const std::string& chosen) {
        if (!edit_composer || chosen.empty()) return;
        int len = GetWindowTextLengthW(edit_composer);
        std::wstring full(len + 1, L'\0');
        if (len > 0) GetWindowTextW(edit_composer, full.data(), len + 1);
        full.resize(len);
        size_t s0 = std::min(skill_tok_start, full.size());
        size_t s1 = std::min(skill_tok_end, full.size());
        if (s1 < s0) s1 = s0;
        std::wstring repl = utf8_to_wide("/" + chosen + " ");
        std::wstring out = full.substr(0, s0) + repl + full.substr(s1);
        SetWindowTextW(edit_composer, out.c_str());
        DWORD caret = (DWORD)(s0 + repl.size());
        SendMessageW(edit_composer, EM_SETSEL, caret, caret);
        popover = PopoverKind::None;
        SetFocus(edit_composer);
        InvalidateRect(hwnd, nullptr, FALSE);
    }

    void check_skill_autocomplete() {
        if (!edit_composer) return;
        int len = GetWindowTextLengthW(edit_composer);
        std::wstring wtxt(len + 1, L'\0');
        if (len > 0) GetWindowTextW(edit_composer, wtxt.data(), len + 1);
        wtxt.resize(len);

        DWORD sel0 = 0, sel1 = 0;
        SendMessageW(edit_composer, EM_GETSEL, (WPARAM)&sel0, (LPARAM)&sel1);
        size_t caret = std::min<size_t>(sel1, wtxt.size());

        // Find the whitespace-delimited token right at the caret (works at start OR anywhere in the prompt!)
        size_t tok_start = caret;
        while (tok_start > 0 && wtxt[tok_start - 1] != L' ' && wtxt[tok_start - 1] != L'\t' &&
               wtxt[tok_start - 1] != L'\r' && wtxt[tok_start - 1] != L'\n') {
            --tok_start;
        }
        size_t tok_end = caret;
        while (tok_end < wtxt.size() && wtxt[tok_end] != L' ' && wtxt[tok_end] != L'\t' &&
               wtxt[tok_end] != L'\r' && wtxt[tok_end] != L'\n') {
            ++tok_end;
        }

        if (tok_start < tok_end && wtxt[tok_start] == L'/') {
            std::string pref = wide_to_utf8(wtxt.substr(tok_start + 1, caret - (tok_start + 1)));
            std::transform(pref.begin(), pref.end(), pref.begin(), [](unsigned char c) { return (char)std::tolower(c); });
            bool show_all = (pref.empty() || pref == "skill" || pref == "skills");
            auto all = list_skill_names(paths.skills_dir);
            skill_matches.clear();
            skill_descs.clear();
            for (const auto& s : all) {
                std::string low = s;
                std::transform(low.begin(), low.end(), low.begin(), [](unsigned char c) { return (char)std::tolower(c); });
                if (show_all || low.find(pref) != std::string::npos) {
                    skill_matches.push_back(s);
                    skill_descs.push_back(peek_skill_summary(paths.skills_dir, s));
                }
            }
            skill_prefix = pref;
            skill_tok_start = tok_start;
            skill_tok_end = tok_end;
            if (skill_sel >= (int)skill_matches.size()) skill_sel = 0;
            if (!settings.skills_enabled || !skill_matches.empty()) {
                popover = PopoverKind::SkillAutocomplete;
                InvalidateRect(hwnd, nullptr, FALSE);
                return;
            }
        }
        if (popover == PopoverKind::SkillAutocomplete) {
            popover = PopoverKind::None;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
    }

    void submit_message_to_conv(const std::string& conv_id, const std::string& raw, std::vector<Attachment> atts) {
        if (raw.empty() && atts.empty()) return;
        std::string sk_name, sk_content, cleaned;
        bool used_skill = extract_slash_skill(paths.skills_dir, settings.skills_enabled, raw, sk_name, sk_content, cleaned);

        ChatMessage um;
        um.id = make_id();
        um.role = "user";
        um.content = used_skill ? cleaned : raw;
        um.active_skill = sk_name;
        um.attachments = std::move(atts);
        um.timestamp = now_unix();
        um.stats.tokens = estimate_tokens(um.content);

        bool is_first = false;
        bool found = false;
        {
            std::lock_guard<std::mutex> lk(state_mu);
            for (auto& c : conversations) {
                if (c.id == conv_id) {
                    is_first = c.messages.empty();
                    if (is_first && !um.content.empty()) {
                        std::string first_line = um.content;
                        size_t nl = first_line.find('\n');
                        if (nl != std::string::npos) first_line = first_line.substr(0, nl);
                        if (first_line.size() > 48) first_line = first_line.substr(0, 48) + "...";
                        c.title = first_line;
                    }
                    c.messages.push_back(std::move(um));
                    save_conversation(paths, c);
                    found = true;
                    break;
                }
            }
        }
        if (found) start_assistant_generation_for_conv(conv_id, sk_content, is_first);
    }

    void submit_user_message(bool from_enter_key = false) {
        std::string raw = get_composer_text();
        while (!raw.empty() && (raw.back() == '\r' || raw.back() == '\n' || raw.back() == ' ')) raw.pop_back();
        bool has_input = !raw.empty() || !pending_attachments.empty();

        if (is_active_conv_streaming()) {
            if (has_input) {
                QueuedMessage qm;
                qm.id = make_id();
                qm.raw_text = raw;
                qm.attachments = std::move(pending_attachments);
                pending_attachments.clear();
                queued_messages[active_conv().id].push_back(std::move(qm));
                popover = PopoverKind::None;
                SetWindowTextW(edit_composer, L"");
                show_toast("Queued (" + std::to_string(queued_messages[active_conv().id].size()) + ") - will send when done");
                InvalidateRect(hwnd, nullptr, FALSE);
                return;
            }
            if (!from_enter_key) cancel_active_generation();
            return;
        }
        if (!has_input) return;

        popover = PopoverKind::None;
        SetWindowTextW(edit_composer, L"");
        auto atts = std::move(pending_attachments);
        pending_attachments.clear();
        submit_message_to_conv(active_conv().id, raw, std::move(atts));
    }

    void start_assistant_generation(const std::string& on_demand_skill_text = "", bool trigger_llm_title = false) {
        start_assistant_generation_for_conv(active_conv().id, on_demand_skill_text, trigger_llm_title);
    }

    void start_assistant_generation_for_conv(const std::string& target_conv_id, const std::string& on_demand_skill_text = "", bool trigger_llm_title = false) {
        if (is_conv_streaming(target_conv_id)) return;
        Conversation* cptr = nullptr;
        for (auto& cv : conversations) if (cv.id == target_conv_id) { cptr = &cv; break; }
        if (!cptr) return;
        auto& c = *cptr;

        // Resolve target engine port (Main Engine OR selected Pool Slot!)
        std::string chosen_slot = selected_chat_slot_id;
        int target_port = settings.server_port;
        std::string target_model_file = settings.target_model;
        std::string model_badge_label;
        if (!chosen_slot.empty()) {
            PoolSlot ps;
            if (engine.get_slot_info(chosen_slot, ps) && ps.status == "ready") {
                target_port = ps.port;
                target_model_file = ps.model_file;
                model_badge_label = ps.label;
            } else {
                selected_chat_slot_id.clear();
                chosen_slot.clear();
            }
        }
        if (model_badge_label.empty()) {
            auto mi = current_model_info();
            model_badge_label = mi.family + (mi.size_badge.empty() ? "" : (" " + mi.size_badge));
        }

        auto job = std::make_shared<ActiveChatJob>();
        job->conv_id = c.id;
        job->slot_id = chosen_slot;
        job->model_file = target_model_file;
        {
            std::lock_guard<std::mutex> lk(jobs_mu);
            active_jobs[c.id] = job;
        }

        ChatMessage am;
        am.id = make_id();
        am.role = "assistant";
        am.timestamp = now_unix();
        am.stats.model = model_badge_label;
        am.reasoning_expanded = settings.show_work_in_progress;
        c.messages.push_back(std::move(am));
        size_t assistant_idx = c.messages.size() - 1;
        std::string conv_id = c.id;
        if (!settings.disable_auto_scroll) scroll_to_bottom();
        if (settings.anim_sidebar_pulse) ensure_anim_timer();
        InvalidateRect(hwnd, nullptr, FALSE);

        // Snapshot everything for worker thread (applying any per-model preset!)
        Settings s_copy = effective_settings_for_model(settings, target_model_file);
        AppPaths p_copy = paths;
        HardwareProfile hw_copy = hw;
        auto models_copy = installed_models;
        std::string conv_sys = c.system_message.empty() ? s_copy.system_message : c.system_message;
        std::vector<ChatMessage> history_snapshot(c.messages.begin(), c.messages.begin() + assistant_idx);

        std::thread([this, job, target_port, target_model_file, model_badge_label, conv_id, assistant_idx, s_copy, p_copy, hw_copy, models_copy, conv_sys, history_snapshot, on_demand_skill_text, trigger_llm_title]() mutable {
            auto& cancel_flag = job->cancel;
            std::string full_sys = conv_sys;
            if (!on_demand_skill_text.empty()) {
                full_sys += "\n\n[ACTIVE ON-DEMAND SKILL]\n" + on_demand_skill_text;
            }
            full_sys += build_hyper_context_instructions(s_copy.hyper_context);
            full_sys += build_agent_tool_instructions(s_copy, models_copy, &p_copy, false);

            // Build OpenAI message array (supports multimodal VLM image_url + Hyper Context pruning)
            Json api_msgs = Json::array();
            if (!full_sys.empty()) {
                Json sm = Json::object(); sm["role"] = "system"; sm["content"] = full_sys;
                api_msgs.push_back(std::move(sm));
            }
            for (size_t hi = 0; hi < history_snapshot.size(); ++hi) {
                const auto& m = history_snapshot[hi];
                bool is_old_turn = (s_copy.hyper_context && hi + 4 < history_snapshot.size());
                Json jm = Json::object();
                jm["role"] = m.role;
                std::string txt = m.content;
                if (is_old_turn && txt.size() > 500) {
                    txt = txt.substr(0, 480) + "\n...[trimmed by Hyper Context]";
                }
                std::vector<Attachment> img_atts;
                if (m.role == "user" && !m.attachments.empty()) {
                    std::ostringstream oss;
                    for (const auto& a : m.attachments) {
                        if (a.is_image) {
                            img_atts.push_back(a);
                        } else {
                            std::string ac = (is_old_turn && a.content.size() > 400)
                                ? (a.content.substr(0, 380) + "\n...[trimmed]") : a.content;
                            oss << "### Attached file: " << a.name << "\n```\n" << ac << "\n```\n\n";
                        }
                    }
                    oss << txt;
                    txt = oss.str();
                }
                if (txt.empty() && img_atts.empty() && m.role == "assistant") {
                    if (!m.tool_calls.empty()) {
                        std::ostringstream toss;
                        toss << "[Completed tool calls: ";
                        for (size_t ti = 0; ti < m.tool_calls.size(); ++ti) {
                            if (ti) toss << ", ";
                            toss << m.tool_calls[ti].name << " (" << m.tool_calls[ti].status << ")";
                        }
                        toss << "]";
                        txt = toss.str();
                    } else if (!m.reasoning.empty()) {
                        txt = "[Previous turn ended during reasoning before answering.]";
                    } else {
                        continue; // Skip truly empty orphan turns instead of poisoning history with "(no response)"
                    }
                }
                if (!img_atts.empty()) {
                    Json parts = Json::array();
                    if (!txt.empty()) {
                        Json tp = Json::object(); tp["type"] = "text"; tp["text"] = txt;
                        parts.push_back(std::move(tp));
                    }
                    for (const auto& ia : img_atts) {
                        std::string raw_bytes = read_text_file(fs::path(utf8_to_wide(ia.path)));
                        if (raw_bytes.empty()) continue;
                        std::string mime = ia.mime_type.empty() ? "image/png" : ia.mime_type;
                        Json ip = Json::object();
                        ip["type"] = "image_url";
                        Json iu = Json::object();
                        iu["url"] = "data:" + mime + ";base64," + base64_encode(raw_bytes);
                        ip["image_url"] = std::move(iu);
                        parts.push_back(std::move(ip));
                    }
                    jm["content"] = std::move(parts);
                } else {
                    if (txt.empty()) txt = "...";
                    jm["content"] = txt;
                }
                api_msgs.push_back(std::move(jm));
            }

            // Agent loop (up to 6 tool turns normally; 10 when Code Pager enabled; 1 turn otherwise)
            int max_turns = (s_copy.computer_use_enabled || s_copy.swarming_enabled || s_copy.web_access_enabled || s_copy.skills_enabled)
                ? (s_copy.code_pager_enabled ? 10 : 6) : 1;
            std::string acc_reasoning, acc_content;
            std::vector<ToolCallEvent> acc_tools;
            std::vector<SwarmWorkerResult> acc_swarm;
            std::vector<std::pair<size_t, std::string>> tool_mask_entries;
            MessageStats final_stats;
            final_stats.model = model_badge_label;
            ULONGLONG t_start = GetTickCount64();
            bool force_no_think_next = false;
            std::string last_finish_reason;
            int eff_ctx = engine.current_active_ctx(p_copy, s_copy, hw_copy);

            for (int turn = 0; turn < max_turns && !cancel_flag.load(); ++turn) {
                if (tool_mask_entries.size() >= 2 &&
                    ((s_copy.code_pager_enabled && s_copy.code_pager_auto_mask) || eff_ctx <= 4096)) {
                    for (size_t mi = 0; mi + 1 < tool_mask_entries.size(); ++mi) {
                        size_t idx_m = tool_mask_entries[mi].first;
                        if (idx_m < api_msgs.aval.size()) {
                            api_msgs.aval[idx_m]["content"] = tool_mask_entries[mi].second;
                        }
                    }
                }
                fit_messages_to_ctx(api_msgs, eff_ctx, (eff_ctx <= 4096) ? 768 : 1024);
                last_finish_reason.clear();
                Json payload = Json::object();
                payload["messages"] = api_msgs;
                payload["stream"] = true;
                Json so = Json::object(); so["include_usage"] = true;
                payload["stream_options"] = std::move(so);
                payload["temperature"] = s_copy.temperature;
                payload["top_p"] = s_copy.top_p;
                payload["top_k"] = s_copy.top_k;
                payload["min_p"] = s_copy.min_p;
                payload["repeat_penalty"] = s_copy.repeat_penalty;
                if (s_copy.presence_penalty != 0.0) payload["presence_penalty"] = s_copy.presence_penalty;
                if (s_copy.frequency_penalty != 0.0) payload["frequency_penalty"] = s_copy.frequency_penalty;
                if (s_copy.seed >= 0) payload["seed"] = (double)s_copy.seed;
                if (s_copy.max_tokens > 0) payload["max_tokens"] = s_copy.max_tokens;

                int rbudget = 2048;
                if (force_no_think_next || s_copy.reasoning_effort == "off") rbudget = 0;
                else if (s_copy.reasoning_effort == "low") rbudget = 512;
                else if (s_copy.reasoning_effort == "medium") rbudget = 2048;
                else if (s_copy.reasoning_effort == "high") rbudget = 8192;
                else if (s_copy.reasoning_effort == "max") rbudget = -1;
                force_no_think_next = false;

                Json ckw = Json::object();
                ckw["enable_thinking"] = (rbudget != 0);
                payload["chat_template_kwargs"] = std::move(ckw);
                payload["reasoning_budget_tokens"] = rbudget;

                std::string turn_content;
                std::string turn_reasoning;
                std::string base_acc_reasoning = acc_reasoning;
                std::string base_acc_content = acc_content;
                ULONGLONG last_post = 0;
                int chunks = 0;

                http_stream_sse(
                    engine.base_url(target_port) + "/v1/chat/completions",
                    payload.dump(),
                    cancel_flag,
                    [&](const StreamChunk& sc) {
                        if (!sc.error.empty()) {
                            turn_content += "\n\n**Error:** " + sc.error;
                        }
                        if (!sc.reasoning_delta.empty()) {
                            turn_reasoning += sc.reasoning_delta;
                            ++chunks;
                        }
                        if (!sc.content_delta.empty()) {
                            turn_content += sc.content_delta;
                            ++chunks;
                        }
                        if (!sc.finish_reason.empty()) {
                            last_finish_reason = sc.finish_reason;
                        }
                        if (sc.timings.is_object()) {
                            final_stats.tokens = sc.timings.at("predicted_n").as_int(final_stats.tokens);
                            final_stats.tps = sc.timings.at("predicted_per_second").as_double(final_stats.tps);
                            final_stats.prompt_tokens = sc.timings.at("prompt_n").as_int(final_stats.prompt_tokens);
                            final_stats.prompt_tps = sc.timings.at("prompt_per_second").as_double(final_stats.prompt_tps);
                            final_stats.draft_accepted = sc.timings.at("draft_n_accepted").as_int(0);
                            final_stats.draft_total = sc.timings.at("draft_n").as_int(0);
                        }
                        ULONGLONG now = GetTickCount64();
                        ULONGLONG paint_gap = s_copy.is_hyper_mode() ? 140 : 55;
                        if (sc.done || now - last_post >= paint_gap) {
                            last_post = now;
                            std::string inline_th, vis_turn;
                            extract_inline_think(turn_content, inline_th, vis_turn);
                            std::string live_r = base_acc_reasoning + turn_reasoning;
                            if (!inline_th.empty()) {
                                if (!live_r.empty()) live_r += "\n";
                                live_r += inline_th;
                            }
                            std::string live_c = base_acc_content + vis_turn;
                            std::lock_guard<std::mutex> lk(state_mu);
                            for (auto& conv : conversations) {
                                if (conv.id == conv_id && assistant_idx < conv.messages.size()) {
                                    conv.messages[assistant_idx].reasoning = live_r;
                                    conv.messages[assistant_idx].content = strip_xml_tool_calls(live_c);
                                    conv.messages[assistant_idx].tool_calls = acc_tools;
                                    conv.messages[assistant_idx].swarm_results = acc_swarm;
                                }
                            }
                            if (hwnd) PostMessageW(hwnd, WM_HC_STREAM_UPDATE, 0, 0);
                        }
                    });

                // Separate any inline <think>...</think> emitted inside content
                std::string inline_th, clean_turn_content;
                extract_inline_think(turn_content, inline_th, clean_turn_content);
                acc_reasoning = base_acc_reasoning + turn_reasoning;
                if (!inline_th.empty()) {
                    if (!acc_reasoning.empty()) acc_reasoning += "\n";
                    acc_reasoning += inline_th;
                }
                acc_content = base_acc_content + clean_turn_content;

                // Check for <tool_call> blocks (JSON, lenient Windows-path JSON, or Qwen3.5 <function=...> XML!)
                auto calls = extract_xml_tool_calls(clean_turn_content);
                if (calls.empty() && !cancel_flag.load()) {
                    // If model stopped right after reasoning with empty visible content AND no parsed tool call,
                    // retry INSIDE the agent loop (with thinking disabled) so any emitted <tool_call> ACTUALLY EXECUTES!
                    if (strip_xml_tool_calls(clean_turn_content).empty() && turn + 1 < max_turns &&
                        (s_copy.computer_use_enabled || s_copy.swarming_enabled || s_copy.web_access_enabled)) {
                        std::string retry_nudge =
                            "\n\n[Continue immediately from your reasoning: if you need to use a tool, output the exact <tool_call>{\"name\":\"...\",\"arguments\":{...}}</tool_call> now; otherwise write your direct answer to the user. Do not return an empty reply.]";
                        if (!api_msgs.aval.empty() && api_msgs.aval.back().at("role").as_str() == "user") {
                            api_msgs.aval.back()["content"] = api_msgs.aval.back().at("content").as_str() + retry_nudge;
                        }
                        force_no_think_next = true;
                        continue;
                    }
                    break;
                }
                if (cancel_flag.load()) break;

                // Append assistant turn to api_msgs and run tools/swarms
                Json asst_m = Json::object();
                asst_m["role"] = "assistant";
                asst_m["content"] = clean_turn_content;
                api_msgs.push_back(std::move(asst_m));

                std::ostringstream tool_results_msg;
                std::ostringstream mask_summary_ss;
                std::vector<SwarmTaskSpec> swarm_batch;
                std::vector<ParsedToolCall> regular_calls;

                auto parse_swarm_spec = [&](const Json& ag) -> SwarmTaskSpec {
                    SwarmTaskSpec sp;
                    sp.name = ag.at("name").as_str();
                    sp.role = ag.at("role").as_str("Sub-Agent");
                    sp.model = ag.at("model").as_str();
                    sp.tier = ag.at("tier").as_str();
                    sp.skill = ag.at("skill").as_str();
                    sp.task = ag.at("task").as_str();
                    if (ag.at("depends_on").is_array()) {
                        for (const auto& d : ag.at("depends_on").aval) {
                            std::string ds = d.as_str();
                            if (!ds.empty()) sp.depends_on.push_back(std::move(ds));
                        }
                    }
                    if (ag.at("owned_files").is_array()) {
                        for (const auto& f : ag.at("owned_files").aval) {
                            std::string fs_str = f.as_str();
                            if (!fs_str.empty()) sp.owned_files.push_back(std::move(fs_str));
                        }
                    }
                    return sp;
                };

                for (const auto& tc : calls) {
                    if (tc.name == "spawn_subagent") {
                        swarm_batch.push_back(parse_swarm_spec(tc.args));
                    } else if (tc.name == "spawn_swarm" && tc.args.at("agents").is_array()) {
                        for (const auto& ag : tc.args.at("agents").aval) {
                            swarm_batch.push_back(parse_swarm_spec(ag));
                        }
                    } else {
                        regular_calls.push_back(tc);
                    }
                }

                // 1. Run regular tools (Web Search, Fetch URL, Computer Use)
                for (const auto& tc : regular_calls) {
                    if (cancel_flag.load()) break;
                    ToolCallEvent ev;
                    ev.id = tc.id; ev.name = tc.name; ev.arguments = tc.raw_args; ev.status = "running";
                    acc_tools.push_back(ev);
                    size_t tidx = acc_tools.size() - 1;
                    {
                        std::lock_guard<std::mutex> lk(state_mu);
                        for (auto& conv : conversations) {
                            if (conv.id == conv_id && assistant_idx < conv.messages.size()) {
                                conv.messages[assistant_idx].tool_calls = acc_tools;
                                conv.messages[assistant_idx].swarm_results = acc_swarm;
                            }
                        }
                    }
                    if (hwnd) PostMessageW(hwnd, WM_HC_STREAM_UPDATE, 0, 0);

                    std::string status_out;
                    std::string out = execute_tool_call(
                        tc, s_copy, p_copy, hw_copy, engine, review_gate, cancel_flag,
                        [&]() {
                            std::lock_guard<std::mutex> lk(state_mu);
                            for (auto& conv : conversations) {
                                if (conv.id == conv_id && assistant_idx < conv.messages.size()) {
                                    conv.messages[assistant_idx].tool_calls = acc_tools;
                                    conv.messages[assistant_idx].swarm_results = acc_swarm;
                                }
                            }
                            if (hwnd) PostMessageW(hwnd, WM_HC_REVIEW_PROMPT, 0, 0);
                        },
                        acc_swarm, status_out);

                    acc_tools[tidx].status = status_out;
                    acc_tools[tidx].output = out;
                    {
                        std::lock_guard<std::mutex> lk(state_mu);
                        for (auto& conv : conversations) {
                            if (conv.id == conv_id && assistant_idx < conv.messages.size()) {
                                conv.messages[assistant_idx].tool_calls = acc_tools;
                            }
                        }
                    }
                    if (hwnd) PostMessageW(hwnd, WM_HC_STREAM_UPDATE, 0, 0);
                    tool_results_msg << "<tool_response name=\"" << tc.name << "\">\n" << out << "\n</tool_response>\n";
                    if (mask_summary_ss.tellp() > 0) mask_summary_ss << "\n";
                    mask_summary_ss << make_masked_tool_receipt(tc.name, tc.args, status_out, out);
                }

                // 2. Run ALL Swarm sub-agents in parallel batch (with full tools, skills & attributed approval modals!)
                if (!swarm_batch.empty() && !cancel_flag.load()) {
                    std::mutex sw_mu;
                    auto push_swarm_ui = [&]() {
                        std::vector<SwarmWorkerResult> snap;
                        { std::lock_guard<std::mutex> slk(sw_mu); snap = acc_swarm; }
                        {
                            std::lock_guard<std::mutex> lk(state_mu);
                            for (auto& conv : conversations) {
                                if (conv.id == conv_id && assistant_idx < conv.messages.size()) {
                                    conv.messages[assistant_idx].swarm_results = snap;
                                }
                            }
                        }
                        if (hwnd) PostMessageW(hwnd, WM_HC_STREAM_UPDATE, 0, 0);
                    };
                    auto push_swarm_review = [&]() {
                        push_swarm_ui();
                        if (hwnd) PostMessageW(hwnd, WM_HC_REVIEW_PROMPT, 0, 0);
                    };
                    auto batch_outs = execute_swarm_batch(
                        swarm_batch, s_copy, p_copy, hw_copy, models_copy, engine, review_gate, cancel_flag,
                        sw_mu, acc_swarm, push_swarm_ui, push_swarm_review);
                    for (size_t bi = 0; bi < batch_outs.size(); ++bi) {
                        tool_results_msg << "<tool_response name=\"spawn_subagent\">\n" << batch_outs[bi] << "\n</tool_response>\n";
                        if (mask_summary_ss.tellp() > 0) mask_summary_ss << "\n";
                        Json sa_args = Json::object();
                        sa_args["name"] = swarm_batch[bi].name;
                        mask_summary_ss << make_masked_tool_receipt("spawn_subagent", sa_args, "done", batch_outs[bi]);
                    }
                }

                tool_results_msg << "\n[SYSTEM NOTE: All requested tool calls and sub-agents above have FINISHED completely. "
                                 << "Do NOT say you are waiting for them. Review their complete outputs, fix any issues or combine parts, "
                                 << "and now write your complete final answer for the user.]";

                Json tr_m = Json::object();
                tr_m["role"] = "user";
                tr_m["content"] = tool_results_msg.str();
                api_msgs.push_back(std::move(tr_m));
                tool_mask_entries.push_back({api_msgs.aval.size() - 1, mask_summary_ss.str()});
                acc_content = strip_xml_tool_calls(acc_content);
                if (!acc_content.empty()) acc_content += "\n\n";
            }

            // Safety net: if model finished (after tool refusal/error, swarm, OR reasoning-only stop) with empty visible answer,
            // run one clean plain-text non-thinking synthesis pass WITHOUT creating invalid back-to-back user roles!
            if (strip_xml_tool_calls(acc_content).empty() && !cancel_flag.load()) {
                std::string nudge = (!acc_tools.empty() || !acc_swarm.empty())
                    ? "\n\n[Respond directly in plain text to the user now based on the completed/denied tool or swarm results above. Do NOT output <tool_call> tags and do NOT emit an empty reply.]"
                    : "\n\n[Respond directly in plain text to the user now with your final answer. Do NOT output <tool_call> tags and do NOT emit an empty reply.]";
                if (!api_msgs.aval.empty() && api_msgs.aval.back().at("role").as_str() == "user") {
                    api_msgs.aval.back()["content"] = api_msgs.aval.back().at("content").as_str() + nudge;
                } else {
                    Json fin_u = Json::object();
                    fin_u["role"] = "user";
                    fin_u["content"] = nudge;
                    api_msgs.push_back(std::move(fin_u));
                }

                fit_messages_to_ctx(api_msgs, eff_ctx, (eff_ctx <= 4096) ? 768 : 1024);
                last_finish_reason.clear();
                Json payload = Json::object();
                payload["messages"] = api_msgs;
                payload["stream"] = true;
                payload["temperature"] = s_copy.temperature;
                if (s_copy.max_tokens > 0) payload["max_tokens"] = s_copy.max_tokens;
                Json ckw = Json::object();
                ckw["enable_thinking"] = false;
                payload["chat_template_kwargs"] = std::move(ckw);
                payload["reasoning_budget_tokens"] = 0;

                std::string synth_raw;
                ULONGLONG last_post = 0;
                http_stream_sse(
                    engine.base_url(target_port) + "/v1/chat/completions",
                    payload.dump(),
                    cancel_flag,
                    [&](const StreamChunk& sc) {
                        if (!sc.error.empty() && synth_raw.empty()) synth_raw += "**Error:** " + sc.error;
                        if (!sc.content_delta.empty()) synth_raw += sc.content_delta;
                        if (!sc.finish_reason.empty()) last_finish_reason = sc.finish_reason;
                        if (sc.timings.is_object()) {
                            final_stats.tokens = sc.timings.at("predicted_n").as_int(final_stats.tokens);
                            final_stats.tps = sc.timings.at("predicted_per_second").as_double(final_stats.tps);
                        }
                        ULONGLONG now = GetTickCount64();
                        if (sc.done || now - last_post >= (ULONGLONG)(s_copy.is_hyper_mode() ? 140 : 55)) {
                            last_post = now;
                            std::string ith, ivis;
                            extract_inline_think(synth_raw, ith, ivis);
                            std::lock_guard<std::mutex> lk(state_mu);
                            for (auto& conv : conversations) {
                                if (conv.id == conv_id && assistant_idx < conv.messages.size()) {
                                    conv.messages[assistant_idx].content = strip_xml_tool_calls(acc_content + ivis);
                                }
                            }
                            if (hwnd) PostMessageW(hwnd, WM_HC_STREAM_UPDATE, 0, 0);
                        }
                    });
                std::string ith, ivis;
                extract_inline_think(synth_raw, ith, ivis);
                if (!ith.empty()) {
                    if (!acc_reasoning.empty()) acc_reasoning += "\n";
                    acc_reasoning += ith;
                }
                acc_content += ivis;
            }

            // Last-resort guarantee: never save an empty blank reply that confuses future turns!
            std::string final_visible = strip_xml_tool_calls(acc_content);
            if (last_finish_reason == "length" && !cancel_flag.load() &&
                final_visible.find("Reached active context limit") == std::string::npos) {
                acc_content += "\n\n*(Reached active context limit - click Continue or Compact conversation.)*";
                final_visible = strip_xml_tool_calls(acc_content);
            }
            if (final_visible.empty() && !cancel_flag.load()) {
                if (!acc_tools.empty()) {
                    std::ostringstream fb;
                    fb << "Finished running " << acc_tools.size() << (acc_tools.size() == 1 ? " tool:\n" : " tools:\n");
                    for (const auto& tc : acc_tools) {
                        fb << "- **" << tc.name << "** (" << tc.status << ")";
                        if (!tc.output.empty()) fb << ": " << tc.output.substr(0, 220);
                        fb << "\n";
                    }
                    final_visible = fb.str();
                } else {
                    final_visible = "The model stopped before writing a final answer (try switching Reasoning to **Off** or **Medium**, or click **Regen**).";
                }
                acc_content = final_visible;
            }

            final_stats.elapsed = std::max(0.05, (GetTickCount64() - t_start) / 1000.0);
            if (final_stats.tokens == 0) final_stats.tokens = estimate_tokens(acc_content + acc_reasoning);
            if (final_stats.tps <= 0.0 && final_stats.tokens > 0) final_stats.tps = final_stats.tokens / final_stats.elapsed;

            std::string done_title, done_body;
            {
                std::lock_guard<std::mutex> lk(state_mu);
                for (auto& conv : conversations) {
                    if (conv.id == conv_id && assistant_idx < conv.messages.size()) {
                        auto& m = conv.messages[assistant_idx];
                        m.reasoning = acc_reasoning;
                        m.content = strip_xml_tool_calls(acc_content);
                        m.tool_calls = acc_tools;
                        m.swarm_results = acc_swarm;
                        m.stats = final_stats;
                        // Respect "Show work in progress" -> fold reasoning once finished unless user overrode
                        if (s_copy.show_work_in_progress && !m.reasoning_user_override) {
                            m.reasoning_expanded = false;
                        }
                        if (assistant_idx > 0 && conv.messages[assistant_idx - 1].role == "user") {
                            if (final_stats.prompt_tokens > 0) conv.messages[assistant_idx - 1].stats.tokens = final_stats.prompt_tokens;
                            if (final_stats.prompt_tps > 0) conv.messages[assistant_idx - 1].stats.tps = final_stats.prompt_tps;
                        }
                        // Rolling averages for Context popover (Screenshot 4)
                        int n = conv.speed_samples;
                        if (final_stats.prompt_tps > 0) conv.avg_prefill_tps = (conv.avg_prefill_tps * n + final_stats.prompt_tps) / (n + 1);
                        if (final_stats.tps > 0) conv.avg_decode_tps = (conv.avg_decode_tps * n + final_stats.tps) / (n + 1);
                        conv.speed_samples = n + 1;
                        save_conversation(p_copy, conv);
                        if (!cancel_flag.load()) {
                            char nb[192];
                            std::snprintf(nb, sizeof(nb), "%s (%d tokens, %.1f tok/s)",
                                conv.title.substr(0, 64).c_str(), final_stats.tokens, final_stats.tps);
                            done_title = "Hyper Chat - Agent Finished";
                            done_body = nb;
                        }
                    }
                }
            }

            bool was_cancelled = cancel_flag.load();
            job->running.store(false);
            {
                std::lock_guard<std::mutex> lk(jobs_mu);
                auto it = active_jobs.find(conv_id);
                if (it != active_jobs.end() && it->second == job) active_jobs.erase(it);
            }
            {
                std::lock_guard<std::mutex> lk(state_mu);
                finished_job_events.push_back({conv_id, was_cancelled, done_title, done_body});
            }
            if (hwnd) PostMessageW(hwnd, WM_HC_STREAM_DONE, was_cancelled ? 1 : 0, 0);

            // Optional LLM title generation (exact feature from Screenshot 9!)
            if (trigger_llm_title && s_copy.generate_title_with_llm && !was_cancelled && !history_snapshot.empty()) {
                std::string tp = s_copy.title_prompt;
                auto rep = [](std::string& str, const std::string& from, const std::string& to) {
                    size_t p = str.find(from);
                    if (p != std::string::npos) str.replace(p, from.size(), to);
                };
                rep(tp, "{{USER}}", history_snapshot[0].content.substr(0, 300));
                rep(tp, "{{ASSISTANT}}", strip_xml_tool_calls(acc_content).substr(0, 300));
                Json req = Json::object();
                Json ms = Json::array();
                Json um = Json::object(); um["role"] = "user"; um["content"] = tp;
                ms.push_back(std::move(um));
                req["messages"] = std::move(ms);
                req["max_tokens"] = 24;
                req["temperature"] = 0.2;
                req["stream"] = false;
                Json ckw = Json::object(); ckw["enable_thinking"] = false;
                req["chat_template_kwargs"] = std::move(ckw);
                req["reasoning_budget_tokens"] = 0;
                auto resp = http_request("POST", engine.base_url(target_port) + "/v1/chat/completions", req.dump(), 20000);
                Json rj;
                if (resp.status == 200 && Json::parse(resp.body, rj)) {
                    const auto& ch = rj.at("choices");
                    if (ch.is_array() && !ch.aval.empty()) {
                        std::string title = ch.aval[0].at("message").at("content").as_str();
                        while (!title.empty() && (title.front() == '"' || title.front() == ' ' || title.front() == '\n')) title.erase(title.begin());
                        while (!title.empty() && (title.back() == '"' || title.back() == ' ' || title.back() == '\n' || title.back() == '\r')) title.pop_back();
                        if (!title.empty()) {
                            std::lock_guard<std::mutex> lk(state_mu);
                            for (auto& conv : conversations) {
                                if (conv.id == conv_id) {
                                    conv.title = title.substr(0, 64);
                                    save_conversation(p_copy, conv);
                                    break;
                                }
                            }
                            if (hwnd) PostMessageW(hwnd, WM_HC_TITLE_READY, 0, 0);
                        }
                    }
                }
            }
        }).detach();
    }

    // "Compact conversation" feature from Screenshot 4!
    void compact_active_conversation() {
        auto& c = active_conv();
        if (c.messages.size() < 2 || is_conv_streaming(c.id)) {
            show_toast("Nothing to compact yet.");
            return;
        }
        popover = PopoverKind::None;
        show_toast("Compacting conversation...");
        std::string conv_id = c.id;
        auto msgs = c.messages;
        Settings s_copy = settings;
        AppPaths p_copy = paths;
        std::thread([this, conv_id, msgs, s_copy, p_copy]() {
            std::ostringstream oss;
            oss << "Summarize this conversation into a crisp, high-signal handoff preserving all key code decisions, file paths, and next steps:\n\n";
            for (const auto& m : msgs) {
                oss << (m.role == "user" ? "User: " : "Assistant: ") << m.content.substr(0, 1200) << "\n\n";
            }
            Json req = Json::object();
            Json am = Json::array();
            Json um = Json::object(); um["role"] = "user"; um["content"] = oss.str();
            am.push_back(std::move(um));
            req["messages"] = std::move(am);
            req["max_tokens"] = 512;
            req["temperature"] = 0.2;
            req["stream"] = false;
            Json ckw = Json::object(); ckw["enable_thinking"] = false;
            req["chat_template_kwargs"] = std::move(ckw);
            req["reasoning_budget_tokens"] = 0;

            auto resp = http_request("POST", engine.base_url(s_copy.server_port) + "/v1/chat/completions", req.dump(), 60000);
            Json rj;
            if (resp.status == 200 && Json::parse(resp.body, rj)) {
                const auto& ch = rj.at("choices");
                if (ch.is_array() && !ch.aval.empty()) {
                    std::string summary = ch.aval[0].at("message").at("content").as_str();
                    if (!summary.empty()) {
                        std::lock_guard<std::mutex> lk(state_mu);
                        for (auto& conv : conversations) {
                            if (conv.id == conv_id) {
                                conv.messages.clear();
                                ChatMessage m;
                                m.id = make_id();
                                m.role = "assistant";
                                m.content = "**Compacted Conversation Summary:**\n\n" + summary;
                                m.timestamp = now_unix();
                                m.stats.tokens = estimate_tokens(m.content);
                                conv.messages.push_back(std::move(m));
                                save_conversation(p_copy, conv);
                                break;
                            }
                        }
                        if (hwnd) PostMessageW(hwnd, WM_HC_COMPACT_DONE, 1, 0);
                        return;
                    }
                }
            }
            if (hwnd) PostMessageW(hwnd, WM_HC_COMPACT_DONE, 0, 0);
        }).detach();
    }

    void open_installer() {
        popover = PopoverKind::None;
        open_model_installer_window(hwnd, paths, hw, &settings, theme,
            [this](const std::string& fname, bool switch_now) {
                refresh_models();
                if (switch_now && !fname.empty()) {
                    settings.target_model = fname;
                    save_settings(paths, settings);
                    boot_engine_async(true);
                }
            });
    }

    void open_settings() {
        popover = PopoverKind::None;
        open_settings_window(
            hwnd, settings, paths, hw, &engine,
            [this](const Settings& ns, bool restart_eng) {
                bool model_changed = (ns.target_model != settings.target_model ||
                                      ns.ctx_size != settings.ctx_size ||
                                      ns.server_port != settings.server_port ||
                                      ns.ngram_spec_enabled != settings.ngram_spec_enabled ||
                                      ns.auto_optimize_hw != settings.auto_optimize_hw ||
                                      ns.low_ram_no_cram != settings.low_ram_no_cram ||
                                      ns.engine_sleep_idle != settings.engine_sleep_idle ||
                                      ns.hyper_engine_experimental != settings.hyper_engine_experimental ||
                                      ns.hyper_engine_path != settings.hyper_engine_path ||
                                      ns.engine_backend != settings.engine_backend ||
                                      ns.offload_device != settings.offload_device ||
                                      ns.gpu_layers != settings.gpu_layers ||
                                      ns.kv_offload_gpu != settings.kv_offload_gpu ||
                                      ns.op_offload_gpu != settings.op_offload_gpu ||
                                      ns.fit_vram != settings.fit_vram ||
                                      ns.cpu_moe_layers != settings.cpu_moe_layers ||
                                      ns.override_tensor != settings.override_tensor ||
                                      ns.kv_cache_type != settings.kv_cache_type ||
                                      ns.load_mode != settings.load_mode ||
                                      ns.cache_ram_mb != settings.cache_ram_mb ||
                                      ns.cpu_threads != settings.cpu_threads ||
                                      ns.cpu_threads_batch != settings.cpu_threads_batch ||
                                      ns.batch_size != settings.batch_size ||
                                      ns.ubatch_size != settings.ubatch_size ||
                                      ns.flash_attn != settings.flash_attn ||
                                      ns.cpu_priority != settings.cpu_priority ||
                                      ns.cpu_poll != settings.cpu_poll ||
                                      ns.spec_type != settings.spec_type ||
                                      ns.vk_allow_graphics_queue != settings.vk_allow_graphics_queue ||
                                      ns.vk_avoid_8bit_vectors != settings.vk_avoid_8bit_vectors ||
                                      ns.vk_async_transfer != settings.vk_async_transfer ||
                                      ns.vk_disable_multi_add != settings.vk_disable_multi_add ||
                                      ns.extra_server_args != settings.extra_server_args);
                bool was_hyper = settings.is_hyper_mode();
                settings = ns;
                g_force_offline_mode.store(settings.offline_mode);
                refresh_offline_status_now();
                refresh_workspace_git_info();
                save_settings(paths, settings);
                theme = Theme::make(settings.theme, settings.accent_color, settings.appear_rounded_aa, settings.appear_rich_surfaces);
                apply_dark_titlebar(hwnd, theme.is_dark);
                recreate_ui_font();
                if (edit_brush) DeleteObject(edit_brush);
                edit_brush = CreateSolidBrush(theme.win_bg_edit);
                if (settings.is_hyper_mode()) {
                    scroll_y = target_scroll_y;
                    sidebar_anim_w = sidebar_visible ? 236.0f : 0.0f;
                    popover_anim = 1.0f;
                    hover_kind.clear();
                    hover_idx = -1;
                    trim_app_memory();
                    if (!was_hyper) show_toast("Hyper Mode Enabled (0 timers, fast GDI, lean RAM)");
                }
                ensure_anim_timer();
                InvalidateRect(hwnd, nullptr, FALSE);
                if (restart_eng || model_changed) boot_engine_async(true);
            },
            [this]() {
                for (const auto& c : conversations) delete_conversation_file(paths, c.id);
                conversations.clear();
                open_tab_ids.clear();
                start_new_chat();
            },
            [this]() { open_installer(); });
    }

    void layout_child_controls(int W, int H) {
        if (!edit_composer) return;
        if (active_view == MainView::Vision || active_view == MainView::Compare || is_inspecting_swarm()) {
            if (IsWindowVisible(edit_composer)) ShowWindow(edit_composer, SW_HIDE);
            if (active_view != MainView::Vision) vision_studio.hide_edits();
            if (active_view != MainView::Compare) compare_panel.hide_edits();
            if (edit_search_modal) {
                if (popover == PopoverKind::SearchModal) {
                    int mw = std::min(540, W - 80);
                    int mx = (W - mw) / 2;
                    int my = std::max(80, H / 5);
                    MoveWindow(edit_search_modal, mx + 18, my + 16, mw - 64, 24, TRUE);
                    ShowWindow(edit_search_modal, SW_SHOW);
                } else {
                    ShowWindow(edit_search_modal, SW_HIDE);
                }
            }
            return;
        }
        vision_studio.hide_edits();
        compare_panel.hide_edits();
        if (!IsWindowVisible(edit_composer)) ShowWindow(edit_composer, SW_SHOW);
        // Composer EDIT sits cleanly inside the rounded composer pill (after '+', 'Aa', and Mic buttons)
        int cx = (int)composer_rect.X + 112;
        int cy = (int)composer_rect.Y + 12;
        float right_bound = (right_controls_left_x > composer_rect.X + 160.0f) ? right_controls_left_x : btn_ctx_rect.X;
        int cw = std::max(80, (int)(right_bound - composer_rect.X - 122));
        int ch = std::max(24, (int)composer_rect.Height - 24);
        RECT cur{}; GetWindowRect(edit_composer, &cur);
        POINT pt = {cur.left, cur.top}; ScreenToClient(hwnd, &pt);
        if (pt.x != cx || pt.y != cy || (cur.right - cur.left) != cw || (cur.bottom - cur.top) != ch) {
            MoveWindow(edit_composer, cx, cy, cw, ch, TRUE);
        }
        int total_lines = (int)SendMessageW(edit_composer, EM_GETLINECOUNT, 0, 0);
        ShowScrollBar(edit_composer, SB_VERT, total_lines > 8);

        if (edit_search_modal) {
            if (popover == PopoverKind::SearchModal) {
                int mw = std::min(540, W - 80);
                int mx = (W - mw) / 2;
                int my = std::max(80, H / 5);
                MoveWindow(edit_search_modal, mx + 18, my + 16, mw - 64, 24, TRUE);
                ShowWindow(edit_search_modal, SW_SHOW);
            } else {
                ShowWindow(edit_search_modal, SW_HIDE);
            }
        }
    }

    void paint(HDC hdc, int W, int H, const RECT& dirty_rc) {
        if (W <= 0 || H <= 0) return;
        if (!back_dc || back_w != W || back_h != H) {
            if (back_bmp) DeleteObject(back_bmp);
            if (back_dc) DeleteDC(back_dc);
            back_dc = CreateCompatibleDC(hdc);
            back_bmp = CreateCompatibleBitmap(hdc, W, H);
            SelectObject(back_dc, back_bmp);
            back_w = W; back_h = H;
        }
        if (!gf_reg) recreate_ui_font();

        const Theme& t = theme;
        const bool is_hyper = settings.is_hyper_mode();
        const float fs = (float)settings.ui_font_scale;
        fast_fill_rect_gdi(back_dc, 0, 0, W, H, RGB(t.bg_main.GetR(), t.bg_main.GetG(), t.bg_main.GetB()));

        Graphics g(back_dc);
        apply_render_quality(g, theme.rounded_aa);

        const Gdiplus::Font& fHero  = *gf_hero;
        const Gdiplus::Font& fSub   = *gf_sub;
        const Gdiplus::Font& fBold  = *gf_bold;
        const Gdiplus::Font& fReg   = *gf_reg;
        const Gdiplus::Font& fSmall = *gf_small;
        const Gdiplus::Font& fMicro = *gf_micro;
        const Gdiplus::Font& fCode  = *gf_code;

        hits.clear();

        auto blit_dirty = [&]() {
            int bx = std::max(0, (int)dirty_rc.left);
            int by = std::max(0, (int)dirty_rc.top);
            int br = std::min(W, (int)dirty_rc.right);
            int bb = std::min(H, (int)dirty_rc.bottom);
            if (br <= bx || bb <= by) { bx = 0; by = 0; br = W; bb = H; }
            BitBlt(hdc, bx, by, br - bx, bb - by, back_dc, bx, by, SRCCOPY);
        };

        // === 1. LEFT SIDEBAR (Exact 1:1 Match + Smooth Glide when enabled) ===
        float sbW = settings.anim_sidebar_pulse ? sidebar_anim_w : (sidebar_visible ? 236.0f : 0.0f);
        if (sbW > 2.0f) {
            fast_fill_rect_gdi(back_dc, 0, 0, (int)sbW, H, RGB(t.bg_sidebar.GetR(), t.bg_sidebar.GetG(), t.bg_sidebar.GetB()));
            g.SetClip(RectF(0, 0, sbW + 1.0f, (float)H));
            Pen sbDiv(t.border, 1.0f);
            g.DrawLine(&sbDiv, sbW, 0.0f, sbW, (float)H);

            // Top lightning brand mark (click to toggle sidebar)
            RectF rLogo(12, 12, 34, 30);
            if (is_hovered("toggle_sidebar", 0)) fill_surface_rect(g, rLogo.X, rLogo.Y, rLogo.Width, rLogo.Height, 6, t.bg_surface_hover, t);
            draw_lightning_logo(g, 16, 15, 22, is_hyper ? t.accent_green : t.text_primary);
            draw_text_utf8(g, "Hyper Chat", fBold, RectF(42, 16, 150, 22), t.text_primary);
            hits.push_back({rLogo, "toggle_sidebar", 0, ""});

            auto draw_sb_nav = [&](float y, const std::string& ico, const std::string& lbl, const std::string& kind, bool active = false) {
                RectF r(10, y, sbW - 20, 32);
                if (active) {
                    fill_surface_rect(g, r.X, r.Y, r.Width, r.Height, 8, t.bg_surface_active, t);
                    stroke_surface_rect(g, r.X, r.Y, r.Width, r.Height, 8, t.accent_blue, t);
                } else if (is_hovered(kind, 0)) {
                    fill_surface_rect(g, r.X, r.Y, r.Width, r.Height, 8, t.bg_surface_hover, t);
                }
                draw_icon(g, ico, r.X + 10, r.Y + 8, 16, active ? t.accent_blue : t.text_primary);
                draw_text_utf8(g, lbl, fBold, RectF(r.X + 34, r.Y, r.Width - 40, r.Height),
                    active ? t.accent_blue : t.text_primary, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentCenter);
                hits.push_back({r, kind, 0, ""});
            };
            draw_sb_nav(52,  "plus",    "New",       "nav_new");
            draw_sb_nav(88,  "search",  "Search",    "nav_search");
            draw_sb_nav(124, "vision",  "Vision",    "nav_vision", active_view == MainView::Vision);
            {
                int ps_cnt = (int)engine.list_pool_slots().size();
                std::string cmp_lbl = (ps_cnt > 0) ? ("Compare (" + std::to_string(ps_cnt) + ")") : "Compare";
                draw_sb_nav(160, "compare", cmp_lbl, "nav_compare", active_view == MainView::Compare);
            }
            {
                int hw_open = hyper_web_open_count().load();
                std::string hw_lbl = (hw_open > 0) ? ("Hyper Web (" + std::to_string(hw_open) + ")") : "Hyper Web";
                draw_sb_nav(196, "globe", hw_lbl, "nav_hyperweb", hw_open > 0);
            }
            draw_sb_nav(232, "gear",    "Settings",  "nav_settings");

            draw_text_utf8(g, "Recent conversations", fSmall, RectF(18, 276, sbW - 30, 18), t.text_secondary);

            // Recent conversations list
            float cy = 300.0f;
            float maxY = (float)H - 66.0f;
            for (int i = 0; i < (int)conversations.size() && cy + 32 < maxY; ++i) {
                bool is_act = (i == active_conv_idx && active_view == MainView::Chat);
                bool is_run = is_conv_streaming(conversations[i].id);
                RectF rr(10, cy, sbW - 20, 32);
                if (is_act) {
                    fill_surface_rect(g, rr.X, rr.Y, rr.Width, rr.Height, 8, t.bg_surface_active, t);
                    stroke_surface_rect(g, rr.X, rr.Y, rr.Width, rr.Height, 8, t.border, t);
                } else if (is_hovered("select_conv", i)) {
                    fill_surface_rect(g, rr.X, rr.Y, rr.Width, rr.Height, 8, t.bg_surface_hover, t);
                }
                float txt_x = rr.X + 10.0f;
                if (is_run) {
                    SolidBrush rb(t.accent_green);
                    g.FillEllipse(&rb, rr.X + 8.0f, rr.Y + 12.0f, 7.0f, 7.0f);
                    txt_x += 12.0f;
                }
                draw_text_utf8(g, conversations[i].title, is_act ? fReg : fSmall,
                    RectF(txt_x, rr.Y, (rr.X + rr.Width - 26.0f) - txt_x, rr.Height),
                    is_act ? t.text_primary : t.text_secondary,
                    Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentCenter, true);
                hits.push_back({RectF(rr.X, rr.Y, rr.Width - 26, rr.Height), "select_conv", i, conversations[i].id});

                // Subtle delete button on right of conversation item
                RectF rDel(rr.X + rr.Width - 24, rr.Y + 4, 22, 24);
                draw_text_utf8(g, "×", fSmall, rDel, is_hovered("del_conv", i) ? t.accent_red : t.text_muted,
                    Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
                hits.push_back({rDel, "del_conv", i, conversations[i].id});
                cy += 36.0f;
            }

            // Clean minimal sidebar footer: Workspace/Worktree switcher + subtle Offline/Hyper badge
            Pen fDiv(t.border, 1.0f);
            g.DrawLine(&fDiv, 12.0f, (float)H - 64.0f, sbW - 12.0f, (float)H - 64.0f);
            btn_ws_rect = RectF(10, (float)H - 56, sbW - 20, 26);
            if (popover == PopoverKind::WorkspacePicker || is_hovered("btn_ws", 0)) {
                fill_stroke_surface_rect(g, btn_ws_rect.X, btn_ws_rect.Y, btn_ws_rect.Width, btn_ws_rect.Height, 7, t.bg_surface_active, t.border, t);
            } else {
                fill_surface_rect(g, btn_ws_rect.X, btn_ws_rect.Y, btn_ws_rect.Width, btn_ws_rect.Height, 7, t.bg_surface, t);
            }
            draw_icon(g, cached_is_git ? "branch" : "folder", btn_ws_rect.X + 8, btn_ws_rect.Y + 6, 14,
                cached_is_git ? t.accent_blue : t.text_secondary);
            std::string ws_name = wide_to_utf8(fs::path(utf8_to_wide(settings.workspace_dir)).filename().wstring());
            if (ws_name.empty()) ws_name = "Workspace";
            std::string ws_lbl = (cached_is_git && !cached_git_branch.empty()) ? (ws_name + " · " + cached_git_branch) : ws_name;
            draw_text_utf8(g, ws_lbl, fMicro, RectF(btn_ws_rect.X + 26, btn_ws_rect.Y, btn_ws_rect.Width - 32, btn_ws_rect.Height),
                t.text_primary, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentCenter, true);
            hits.push_back({btn_ws_rect, "btn_ws", 0, ""});

            bool offline_now = is_offline_effective();
            if (offline_now) {
                RectF rOff(12, (float)H - 25, 86, 18);
                draw_icon(g, "wifi_off", rOff.X + 2, rOff.Y + 2, 13, t.accent_amber);
                draw_text_utf8(g, "Offline", fMicro, RectF(rOff.X + 18, rOff.Y, 68, 18), t.accent_amber, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentCenter);
                hits.push_back({rOff, "toggle_offline_quick", 0, ""});
            } else if (is_hyper) {
                RectF rHm(12, (float)H - 25, 96, 18);
                draw_text_utf8(g, "● Hyper Mode", fMicro, rHm, t.accent_green, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentCenter);
                hits.push_back({rHm, "nav_settings", 0, ""});
            } else {
                draw_text_utf8(g, cached_is_git ? (std::to_string(cached_worktrees.size()) + " worktree" + (cached_worktrees.size() == 1 ? "" : "s")) : "",
                    fMicro, RectF(14, (float)H - 25, sbW - 28, 18), t.text_muted, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentCenter);
            }
            int jcnt = active_job_count();
            if (jcnt > 0) {
                RectF rJobs(sbW - 92.0f, (float)H - 25.0f, 80.0f, 18.0f);
                draw_text_utf8(g, "● " + std::to_string(jcnt) + (jcnt == 1 ? " job" : " jobs"), fMicro, rJobs, t.accent_blue,
                    Gdiplus::StringAlignmentFar, Gdiplus::StringAlignmentCenter);
                hits.push_back({rJobs, "cycle_running_job", 0, ""});
            }
            g.ResetClip();
        } else {
            // Re-open sidebar icon in top-left when collapsed
            RectF rOpen(12, 12, 32, 32);
            fill_surface_rect(g, rOpen.X, rOpen.Y, rOpen.Width, rOpen.Height, 8,
                is_hovered("toggle_sidebar", 0) ? t.bg_surface_hover : t.bg_surface, t);
            draw_lightning_logo(g, 17, 17, 22, is_hyper ? t.accent_green : t.text_primary);
            hits.push_back({rOpen, "toggle_sidebar", 0, ""});
            if (is_hyper) {
                RectF rHmMini(52, 16, 92, 22);
                stroke_surface_rect(g, rHmMini.X, rHmMini.Y, rHmMini.Width, rHmMini.Height, 6, t.accent_green, t);
                draw_text_utf8(g, "HYPER MODE", fMicro, rHmMini, t.accent_green, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
                hits.push_back({rHmMini, "nav_settings", 0, ""});
            }
        }

        // === 2. MAIN AREA GEOMETRY ===
        float mainX = sbW;
        float mainW = (float)W - mainX;
        float topY = 0.0f;

        if (active_view == MainView::Vision) {
            if (!vision_studio.edits_created) {
                vision_studio.init_controls(hwnd, WM_HC_VISION_UPDATE, ui_font, paths, settings, hw);
                vision_studio.on_before_generate = [this]() {
                    if (engine.is_managed()) {
                        engine.stop_all();
                        std::lock_guard<std::mutex> lk(state_mu);
                        engine_status = "Paused for Vision generation";
                        if (hwnd) PostMessageW(hwnd, WM_HC_ENGINE_STATUS, 0, 0);
                    }
                };
                vision_studio.on_toast = [this](const std::string& m) { show_toast(m); };
            }
            vision_studio.paint(g, mainX, mainW, topY, (float)H, t, settings, paths, hw, fs);
            if (!toast_text.empty() && GetTickCount64() < toast_until) {
                float tw = std::min(420.0f, measure_text_width(g, toast_text, fSmall) + 28.0f);
                RectF tr((W - tw) * 0.5f, 16, tw, 30);
                fill_round_rect(g, tr.X, tr.Y, tr.Width, tr.Height, 15, t.bg_surface_active);
                stroke_round_rect(g, tr.X, tr.Y, tr.Width, tr.Height, 15, t.accent_blue);
                draw_text_utf8(g, toast_text, fSmall, tr, t.text_primary, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
            }
            blit_dirty();
            layout_child_controls(W, H);
            return;
        }
        vision_studio.hide_edits();

        if (active_view == MainView::Compare) {
            if (!compare_panel.controls_created) {
                compare_panel.init_controls(hwnd, WM_HC_COMPARE_UPDATE, ui_font, installed_models, hw);
                compare_panel.on_toast = [this](const std::string& m) { show_toast(m); };
                compare_panel.on_copy = [this](const std::string& txt) { set_clipboard_utf8(hwnd, txt); };
            }
            compare_panel.paint(g, mainX, mainW, topY, (float)H, t, settings, hw, installed_models, engine, fs);
            if (!toast_text.empty() && GetTickCount64() < toast_until) {
                float tw = std::min(420.0f, measure_text_width(g, toast_text, fSmall) + 28.0f);
                RectF tr((W - tw) * 0.5f, 16, tw, 30);
                fill_round_rect(g, tr.X, tr.Y, tr.Width, tr.Height, 15, t.bg_surface_active);
                stroke_round_rect(g, tr.X, tr.Y, tr.Width, tr.Height, 15, t.accent_blue);
                draw_text_utf8(g, toast_text, fSmall, tr, t.text_primary, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
            }
            blit_dirty();
            layout_child_controls(W, H);
            return;
        }
        compare_panel.hide_edits();

        // Optional Conversation Tabs bar (Screenshot 8 toggle!)
        if (settings.conversation_tabs && !open_tab_ids.empty()) {
            fill_round_rect(g, mainX, 0, mainW, 34, 0, t.bg_sidebar);
            Pen tbPen(t.border, 1.0f);
            g.DrawLine(&tbPen, mainX, 34.0f, (float)W, 34.0f);
            float tx = mainX + 10.0f;
            for (const auto& tid : open_tab_ids) {
                std::string title = "Chat";
                for (const auto& cv : conversations) if (cv.id == tid) { title = cv.title; break; }
                bool act = (tid == active_conv().id);
                RectF tr(tx, 5, 148, 24);
                fill_round_rect(g, tr.X, tr.Y, tr.Width, tr.Height, 6, act ? t.bg_surface_active : t.bg_surface);
                draw_text_utf8(g, title, fSmall, RectF(tr.X + 8, tr.Y, tr.Width - 16, tr.Height),
                    act ? t.text_primary : t.text_muted, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentCenter, true);
                hits.push_back({tr, "select_conv_id", 0, tid});
                tx += 154.0f;
                if (tx + 150 > W) break;
            }
            topY = 36.0f;
        }

        std::lock_guard<std::mutex> lk(state_mu);
        const auto& conv = active_conv();

        // === 2B. SUB-AGENT (SWARM) CHAT INSPECTOR VIEW ===
        if (is_inspecting_swarm()) {
            const SwarmWorkerResult* sw_ptr = nullptr;
            for (const auto& m : conv.messages) {
                if (m.id == inspect_swarm_msg_id && inspect_swarm_idx >= 0 && inspect_swarm_idx < (int)m.swarm_results.size()) {
                    sw_ptr = &m.swarm_results[inspect_swarm_idx];
                    break;
                }
            }
            if (!sw_ptr) {
                close_swarm_inspector();
            } else {
                const SwarmWorkerResult& sw_cur = *sw_ptr;
                float hdrH = 48.0f;
                fill_surface_rect(g, mainX, topY, mainW, hdrH, 0, t.bg_sidebar, t);
                Pen hdiv(t.border, 1.0f);
                g.DrawLine(&hdiv, mainX, topY + hdrH, mainX + mainW, topY + hdrH);

                RectF rBack(mainX + 14.0f, topY + 9.0f, 118.0f, 30.0f);
                fill_stroke_surface_rect(g, rBack.X, rBack.Y, rBack.Width, rBack.Height, 7,
                    is_hovered("close_swarm_chat", 0) ? t.bg_surface_hover : t.bg_surface, t.border, t);
                draw_text_utf8(g, "<- Back to Lead", fBold, rBack, t.text_primary,
                    Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
                hits.push_back({rBack, "close_swarm_chat", 0, ""});

                std::string sk_tag = sw_cur.skill.empty() ? "" : ("  [/" + sw_cur.skill + "]");
                std::string hdr_title = "[Swarm W" + std::to_string(std::max(1, sw_cur.wave)) + "] "
                    + sw_cur.name + " (" + sw_cur.role + ")  ·  " + sw_cur.model + sk_tag;
                draw_text_utf8(g, hdr_title, fBold, RectF(rBack.X + rBack.Width + 14.0f, topY + 8.0f, std::max(80.0f, mainW - 320.0f), 32.0f),
                    t.text_primary, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentCenter, true);

                Color stc = sw_cur.status == "done" ? t.accent_green
                    : (sw_cur.status == "error" ? t.accent_red
                    : (sw_cur.status == "running" ? t.accent_amber : t.text_muted));
                char meta_b[96];
                if (sw_cur.tps > 0.0 && sw_cur.elapsed > 0.0)
                    std::snprintf(meta_b, sizeof(meta_b), "%s · %.1fs · %.1f tk/s", sw_cur.status.c_str(), sw_cur.elapsed, sw_cur.tps);
                else if (sw_cur.elapsed > 0.0)
                    std::snprintf(meta_b, sizeof(meta_b), "%s · %.1fs", sw_cur.status.c_str(), sw_cur.elapsed);
                else
                    std::snprintf(meta_b, sizeof(meta_b), "%s", sw_cur.status.c_str());
                float mw = std::min(196.0f, measure_text_width(g, meta_b, fSmall) + 20.0f);
                float right_edge = mainX + mainW - 14.0f;
                if (is_active_conv_streaming()) {
                    RectF rStopSw(right_edge - 76.0f, topY + 10.0f, 76.0f, 28.0f);
                    fill_surface_rect(g, rStopSw.X, rStopSw.Y, rStopSw.Width, rStopSw.Height, 7, t.accent_red, t);
                    draw_text_utf8(g, "■ Stop", fBold, rStopSw, Color(255, 255, 255, 255),
                        Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
                    hits.push_back({rStopSw, "stop_generation", 0, ""});
                    right_edge -= 84.0f;
                }
                RectF rSt(right_edge - mw, topY + 11.0f, mw, 26.0f);
                fill_stroke_surface_rect(g, rSt.X, rSt.Y, rSt.Width, rSt.Height, 7, t.bg_surface, stc, t);
                draw_text_utf8(g, meta_b, fSmall, rSt, stc, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter, true);

                float colW_sw = std::min(780.0f, mainW - 48.0f);
                float colX_sw = mainX + (mainW - colW_sw) * 0.5f;
                float viewTop_sw = topY + hdrH + 10.0f;
                float viewBot_sw = (float)H - 16.0f;
                float viewH_sw = std::max(80.0f, viewBot_sw - viewTop_sw);

                // Measure & render scrollable sub-agent chat
                auto task_layout = layout_markdown_rich(g, sw_cur.task.empty() ? "(No task description)" : sw_cur.task, colW_sw * 0.78f - 28.0f, 9.6f * fs);
                float task_bw = std::min(colW_sw * 0.78f, std::max(140.0f, task_layout.max_line_width + 32.0f));
                float task_bh = std::max(38.0f, task_layout.total_height + 20.0f);

                std::string sw_body = sw_cur.output;
                if (sw_body.empty() && sw_cur.status == "running") sw_body = "_Working..._";
                else if (sw_body.empty() && sw_cur.status == "queued") sw_body = "_Queued for upcoming wave..._";
                auto out_parts = split_markdown_blocks(sw_body);
                std::vector<MdLayout> out_mds(out_parts.size());
                std::vector<float> out_hs(out_parts.size(), 0.0f);
                std::string sw_key_prefix = "sw_" + inspect_swarm_msg_id + "_" + std::to_string(inspect_swarm_idx);
                for (size_t pi = 0; pi < out_parts.size(); ++pi) {
                    if (out_parts[pi].is_code) {
                        bool is_exp = expanded_code_blocks.count(code_block_key(sw_key_prefix, (int)pi)) > 0;
                        out_hs[pi] = is_exp ? (measure_text_height(g, out_parts[pi].text, fCode, colW_sw - 32.0f) + 40.0f) : 34.0f;
                    } else {
                        out_mds[pi] = layout_markdown_rich(g, out_parts[pi].text, colW_sw, 9.6f * fs);
                        out_hs[pi] = out_mds[pi].total_height;
                    }
                }

                float totalH_sw = 12.0f + 18.0f + task_bh + 18.0f; // Lead task header + bubble
                bool has_reason = !sw_cur.reasoning.empty() || sw_cur.status == "running";
                float reason_h = 0.0f;
                if (has_reason) {
                    totalH_sw += 30.0f;
                    if (swarm_reason_expanded) {
                        std::string rtxt = sw_cur.reasoning.empty() ? "(Thinking / waiting for reasoning tokens...)" : sw_cur.reasoning;
                        reason_h = measure_text_height(g, rtxt, fSmall, colW_sw - 36.0f) + 16.0f;
                        totalH_sw += reason_h + 10.0f;
                    }
                }
                if (!sw_cur.tool_calls.empty()) {
                    totalH_sw += 22.0f;
                    for (const auto& wtc : sw_cur.tool_calls) {
                        float oh = wtc.output.empty() ? 0.0f : std::min(160.0f, measure_text_height(g, wtc.output.substr(0, 900), fCode, colW_sw - 44.0f) + 12.0f);
                        totalH_sw += 48.0f + oh + 8.0f;
                    }
                    totalH_sw += 6.0f;
                }
                for (float ph : out_hs) totalH_sw += ph + 8.0f;
                totalH_sw += 44.0f;

                swarm_max_scroll_y = std::max(0.0f, totalH_sw - viewH_sw);
                swarm_scroll_y = std::clamp(swarm_scroll_y, 0.0f, swarm_max_scroll_y);

                g.SetClip(RectF(mainX, viewTop_sw, mainW, viewH_sw));
                float y = viewTop_sw + 10.0f - swarm_scroll_y;

                // 1. Lead Agent -> Sub-Agent Task Bubble
                draw_text_utf8(g, "Assigned by Lead Agent" + sk_tag, fMicro, RectF(colX_sw, y, colW_sw, 16), t.text_muted, Gdiplus::StringAlignmentFar);
                y += 18.0f;
                float bx = colX_sw + colW_sw - task_bw;
                if (t.rich_surfaces) fill_surface_rect(g, bx, y, task_bw, task_bh, 16, t.bg_user_bubble, t);
                else stroke_surface_rect(g, bx, y, task_bw, task_bh, 0, t.border, t);
                draw_markdown_layout(g, task_layout, bx + 14.0f, y + 10.0f, 9.6f * fs, t, t.text_primary);
                y += task_bh + 18.0f;

                // 2. Sub-Agent Reasoning
                if (has_reason) {
                    std::string r_hdr = std::string(sw_cur.status == "running" ? "Sub-Agent Reasoning (live)" : "Sub-Agent Reasoning")
                        + (swarm_reason_expanded ? "  ▾" : "  ▸");
                    float rhw = std::min(colW_sw, measure_text_width(g, r_hdr, fBold) + 22.0f);
                    RectF rRH(colX_sw, y, rhw, 24.0f);
                    fill_stroke_surface_rect(g, rRH.X, rRH.Y, rRH.Width, rRH.Height, 6, t.bg_surface, t.border, t);
                    draw_text_utf8(g, r_hdr, fBold, RectF(rRH.X + 8, rRH.Y, rRH.Width - 12, rRH.Height), t.accent_blue,
                        Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentCenter, true);
                    hits.push_back({rRH, "toggle_swarm_reason", 0, ""});
                    y += 30.0f;
                    if (swarm_reason_expanded) {
                        std::string rtxt = sw_cur.reasoning.empty() ? "(Thinking / waiting for reasoning tokens...)" : sw_cur.reasoning;
                        Pen rl(t.border_strong, 2.0f);
                        g.DrawLine(&rl, colX_sw + 6.0f, y, colX_sw + 6.0f, y + reason_h - 6.0f);
                        draw_text_utf8(g, rtxt, fSmall, RectF(colX_sw + 18.0f, y + 2.0f, colW_sw - 24.0f, reason_h), t.text_muted);
                        y += reason_h + 10.0f;
                    }
                }

                // 3. Sub-Agent Tool Calls
                if (!sw_cur.tool_calls.empty()) {
                    draw_text_utf8(g, "Tools Used (" + std::to_string(sw_cur.tool_calls.size()) + ")", fBold, RectF(colX_sw, y, colW_sw, 18), t.text_secondary);
                    y += 22.0f;
                    for (const auto& wtc : sw_cur.tool_calls) {
                        float oh = wtc.output.empty() ? 0.0f : std::min(160.0f, measure_text_height(g, wtc.output.substr(0, 900), fCode, colW_sw - 44.0f) + 12.0f);
                        float ch = 48.0f + oh;
                        fill_stroke_surface_rect(g, colX_sw, y, colW_sw, ch, 8, t.bg_surface, t.border, t);
                        Color tc_col = wtc.status == "done" ? t.accent_green : (wtc.status == "denied" || wtc.status == "error" ? t.accent_red : t.accent_amber);
                        std::string tag = (wtc.name == "web_search" || wtc.name == "fetch_url") ? "[Web] " : "[Tool] ";
                        draw_text_utf8(g, tag + wtc.name + "  (" + wtc.status + ")", fBold, RectF(colX_sw + 12, y + 6, colW_sw - 24, 18), tc_col);
                        draw_text_utf8(g, wtc.arguments, fSmall, RectF(colX_sw + 12, y + 24, colW_sw - 24, 18), t.text_muted, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentNear, true);
                        if (!wtc.output.empty()) {
                            draw_text_utf8(g, wtc.output.substr(0, 900), fCode, RectF(colX_sw + 12, y + 44, colW_sw - 24, oh - 4), t.text_secondary);
                        }
                        y += ch + 8.0f;
                    }
                    y += 6.0f;
                }

                // 4. Sub-Agent Output / Answer
                for (int pi = 0; pi < (int)out_parts.size(); ++pi) {
                    const auto& p = out_parts[pi];
                    if (p.is_code) {
                        std::string ckey = code_block_key(sw_key_prefix, pi);
                        bool is_exp = expanded_code_blocks.count(ckey) > 0;
                        float ch = out_hs[pi];
                        fill_stroke_surface_rect(g, colX_sw, y, colW_sw, ch, 8, t.bg_code, t.border, t);
                        int nlines = count_lines_in_text(p.text);
                        std::string hdr_lbl = std::string(is_exp ? "▾  " : "▸  ")
                            + (p.lang.empty() ? "code" : p.lang)
                            + "  ·  " + std::to_string(nlines) + (nlines == 1 ? " line" : " lines");
                        RectF rHT(colX_sw + 6, y + 3, colW_sw - 252, 26);
                        draw_text_utf8(g, hdr_lbl, fSmall, RectF(rHT.X + 6, rHT.Y, rHT.Width - 6, rHT.Height),
                            t.text_secondary, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentCenter, true);
                        hits.push_back({rHT, "toggle_code", 0, ckey});

                        std::string payload_code = p.lang + "\x1F" + p.text;
                        RectF rCp(colX_sw + colW_sw - 56, y + 5, 48, 22);
                        RectF rSv(colX_sw + colW_sw - 108, y + 5, 46, 22);
                        RectF rPv(colX_sw + colW_sw - 172, y + 5, 58, 22);
                        RectF rSh(colX_sw + colW_sw - 228, y + 5, 50, 22);
                        fill_stroke_surface_rect(g, rSh.X, rSh.Y, rSh.Width, rSh.Height, 5, is_exp ? t.bg_surface_active : t.bg_surface, t.border, t);
                        draw_text_utf8(g, is_exp ? "Hide" : "Show", fSmall, rSh, t.text_primary, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
                        hits.push_back({rSh, "toggle_code", 0, ckey});
                        fill_surface_rect(g, rPv.X, rPv.Y, rPv.Width, rPv.Height, 5, t.accent_blue, t);
                        draw_text_utf8(g, "Preview", fSmall, rPv, Color(255, 255, 255, 255), Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
                        hits.push_back({rPv, "preview_code", 0, payload_code});
                        fill_surface_rect(g, rSv.X, rSv.Y, rSv.Width, rSv.Height, 5, t.bg_surface_active, t);
                        draw_text_utf8(g, "Save", fSmall, rSv, t.text_primary, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
                        hits.push_back({rSv, "save_code", 0, payload_code});
                        fill_surface_rect(g, rCp.X, rCp.Y, rCp.Width, rCp.Height, 5, t.bg_surface_active, t);
                        draw_text_utf8(g, "Copy", fSmall, rCp, t.text_primary, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
                        hits.push_back({rCp, "copy_code", 0, p.text});
                        if (is_exp) {
                            Pen cdiv(t.border, 1.0f);
                            g.DrawLine(&cdiv, colX_sw + 8.0f, y + 31.0f, colX_sw + colW_sw - 8.0f, y + 31.0f);
                            draw_text_utf8(g, p.text, fCode, RectF(colX_sw + 12, y + 36, colW_sw - 24, ch - 40), t.text_primary);
                        }
                        y += ch + 8.0f;
                    } else {
                        draw_markdown_layout(g, out_mds[pi], colX_sw, y, 9.6f * fs, t, t.text_primary);
                        y += out_hs[pi] + 8.0f;
                    }
                }

                // Footer Copy Output button
                RectF rCopySw(colX_sw, y + 4.0f, 110.0f, 26.0f);
                fill_stroke_surface_rect(g, rCopySw.X, rCopySw.Y, rCopySw.Width, rCopySw.Height, 6, t.bg_surface, t.border, t);
                draw_text_utf8(g, "Copy Output", fSmall, rCopySw, t.text_primary, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
                hits.push_back({rCopySw, "copy_code", 0, sw_cur.output});
                if (sw_cur.status == "running") {
                    draw_text_utf8(g, "Live updating... (Esc to return to Lead)", fSmall, RectF(colX_sw + 122.0f, y + 4.0f, colW_sw - 122.0f, 26.0f),
                        t.accent_amber, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentCenter);
                }
                g.ResetClip();

                // Show Review Gate Approve / Deny modal right inside the sub-agent's chat!
                {
                    bool sw_rev_pending = false;
                    std::string rev_who, rev_model, rev_headline, rev_tool, rev_desc;
                    int rev_queued = 0;
                    {
                        std::lock_guard<std::mutex> rlk(review_gate.mu);
                        sw_rev_pending = review_gate.pending;
                        rev_who = review_gate.requester;
                        rev_model = review_gate.requester_model;
                        rev_headline = review_gate.headline;
                        rev_tool = review_gate.tool_name;
                        rev_desc = review_gate.summary;
                        rev_queued = review_gate.queued_count.load();
                    }
                    if (sw_rev_pending) {
                        if (t.rich_surfaces) {
                            SolidBrush dim(Color(115, 0, 0, 0));
                            g.FillRectangle(&dim, mainX, topY + hdrH, mainW, (float)H - (topY + hdrH));
                        }
                        float mw_m = std::min(540.0f, mainW - 48.0f);
                        float mh_m = 178.0f;
                        float mx_m = mainX + (mainW - mw_m) * 0.5f;
                        float my_m = std::max(topY + hdrH + 20.0f, (float)H - mh_m - 26.0f);
                        fill_surface_rect(g, mx_m, my_m, mw_m, mh_m, 12, t.bg_popover, t);
                        stroke_surface_rect(g, mx_m, my_m, mw_m, mh_m, 12, t.accent_amber, t, 2.0f);

                        std::string who_lbl = (rev_who == sw_cur.name) ? ("This sub-agent (" + rev_who + ")") : rev_who;
                        std::string badge = who_lbl + (rev_model.empty() ? "" : (" · " + rev_model)) + " · " + rev_tool;
                        if (rev_queued > 1) badge += "  (1 of " + std::to_string(rev_queued) + " pending)";
                        draw_text_utf8(g, badge, fMicro, RectF(mx_m + 16, my_m + 12, mw_m - 32, 16), t.accent_amber, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentNear, true);
                        draw_text_utf8(g, rev_headline, fBold, RectF(mx_m + 16, my_m + 30, mw_m - 32, 24), t.text_primary, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentNear, true);

                        fill_surface_rect(g, mx_m + 16, my_m + 58, mw_m - 32, 62, 8, t.bg_code, t);
                        stroke_surface_rect(g, mx_m + 16, my_m + 58, mw_m - 32, 62, 8, t.border, t);
                        draw_text_utf8(g, rev_desc, fCode, RectF(mx_m + 24, my_m + 64, mw_m - 48, 50), t.text_secondary);

                        RectF rApp(mx_m + 16, my_m + 132, 128, 32), rDen(mx_m + 154, my_m + 132, 112, 32);
                        fill_surface_rect(g, rApp.X, rApp.Y, rApp.Width, rApp.Height, 8, t.accent_green, t);
                        draw_text_utf8(g, "✓ Approve", fBold, rApp, Color(255, 255, 255, 255), Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
                        hits.push_back({rApp, "review_approve", 0, ""});
                        fill_surface_rect(g, rDen.X, rDen.Y, rDen.Width, rDen.Height, 8, t.accent_red, t);
                        draw_text_utf8(g, "✕ Deny", fBold, rDen, Color(255, 255, 255, 255), Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
                        hits.push_back({rDen, "review_deny", 0, ""});
                        draw_text_utf8(g, "Request Review Mode", fMicro, RectF(mx_m + 276, my_m + 132, mw_m - 292, 32), t.text_muted, Gdiplus::StringAlignmentFar, Gdiplus::StringAlignmentCenter);
                    }
                }

                if (!toast_text.empty() && GetTickCount64() < toast_until) {
                    float tw = std::min(420.0f, measure_text_width(g, toast_text, fSmall) + 28.0f);
                    RectF tr((W - tw) * 0.5f, 16, tw, 30);
                    fill_stroke_round_rect(g, tr.X, tr.Y, tr.Width, tr.Height, 15, t.bg_surface_active, t.accent_blue);
                    draw_text_utf8(g, toast_text, fSmall, tr, t.text_primary, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
                }
                blit_dirty();
                layout_child_controls(W, H);
                return;
            }
        }

        bool is_empty_chat = conv.messages.empty();

        // Auto-grow composer pill height cleanly as the user adds lines with Shift+Enter (1..8 lines visible!)
        int line_cnt = edit_composer ? (int)SendMessageW(edit_composer, EM_GETLINECOUNT, 0, 0) : 1;
        line_cnt = std::max(1, std::min(8, line_cnt));
        last_composer_lines = line_cnt;
        float colW = std::min(760.0f, mainW - 48.0f);
        float colX = mainX + (mainW - colW) * 0.5f;
        float compH = (line_cnt <= 1) ? 52.0f : (30.0f + (float)line_cnt * 21.0f);
        float compY = is_empty_chat
            ? std::min((float)H - compH - 36.0f, topY + (H - topY) * 0.48f)
            : ((float)H - compH - 18.0f);
        composer_rect = RectF(colX, compY, colW, compH);

        // Extra space above composer for queued messages, formatting toolbar / live Markdown preview / attachments
        float above_comp_h = 14.0f;
        size_t queued_vis_cnt = 0;
        {
            auto qit = queued_messages.find(conv.id);
            if (qit != queued_messages.end() && !qit->second.empty()) {
                queued_vis_cnt = std::min<size_t>(4, qit->second.size());
                above_comp_h += (float)queued_vis_cnt * 36.0f + (qit->second.size() > 4 ? 20.0f : 6.0f);
            }
        }
        if (!pending_attachments.empty()) above_comp_h += 28.0f;
        if (format_bar_open) above_comp_h += 34.0f;
        std::string comp_preview_txt;
        float preview_box_h = 0.0f;
        if (format_bar_open && format_preview_on) {
            comp_preview_txt = get_composer_text();
            if (!comp_preview_txt.empty()) {
                auto pl = layout_markdown_rich(g, comp_preview_txt, colW - 28.0f, 9.4f * fs);
                preview_box_h = std::min(150.0f, std::max(36.0f, pl.total_height + 24.0f));
                above_comp_h += preview_box_h + 8.0f;
            }
        }

        // === 3. WELCOME SCREEN OR CHAT HISTORY ===
        if (is_empty_chat) {
            draw_text_utf8(g, pick_welcome_greeting(conv.id), fHero, RectF(colX, compY - 92 - (format_bar_open ? 34.0f : 0.0f) - preview_box_h, colW, 40),
                t.text_primary, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
            draw_text_utf8(g, "Type a message or upload files to get started", fSub, RectF(colX, compY - 46 - (format_bar_open ? 34.0f : 0.0f) - preview_box_h, colW, 26),
                t.text_muted, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
            // Always show model loading / error status even while offline!
            bool off_now = is_offline_effective();
            bool eng_busy = engine_loading.load();
            bool eng_err = engine_error.load();
            if (off_now && (eng_busy || eng_err)) {
                draw_text_utf8(g, "Offline · " + engine_status, fSmall, RectF(mainX + 16, (float)H - 28, mainW - 32, 18),
                    eng_err ? t.accent_red : t.accent_amber, Gdiplus::StringAlignmentCenter);
            } else if (off_now) {
                draw_text_utf8(g, "Offline - running local models only", fSmall, RectF(mainX + 16, (float)H - 28, mainW - 32, 18),
                    t.accent_amber, Gdiplus::StringAlignmentCenter);
            } else if (engine_status.rfind("Ready", 0) != 0 && !engine_status.empty()) {
                draw_text_utf8(g, engine_status, fSmall, RectF(mainX + 16, (float)H - 28, mainW - 32, 18),
                    eng_err ? t.accent_red : t.text_muted, Gdiplus::StringAlignmentCenter);
            }
        } else {
            float viewTop = topY + 14.0f;
            float viewBot = compY - above_comp_h;
            float viewH = std::max(60.0f, viewBot - viewTop);

            // First pass: measure total height with per-message layout cache (eliminates duplicate Markdown layout!)
            if (msg_layout_cache.size() > 256) msg_layout_cache.clear();
            float totalH = 12.0f;
            struct MsgLayout { float y; float h; const CachedMsgLayout* cl; };
            std::vector<MsgLayout> layouts;
            layouts.reserve(conv.messages.size());
            const int colW_i = (int)std::round(colW);
            const int fs_i = (int)std::round(fs * 100.0f);
            for (int mi = 0; mi < (int)conv.messages.size(); ++mi) {
                const auto& m = conv.messages[mi];
                bool is_stream_last = (is_conv_streaming(conv.id) && mi == (int)conv.messages.size() - 1);
                uint64_t hk = 14695981039346656037ULL;
                hk = fnv1a_str(hk, m.id);
                hk = fnv1a_str(hk, m.content);
                hk = fnv1a_str(hk, m.reasoning);
                hk = fnv1a_i64(hk, m.reasoning_expanded ? 1 : 0);
                hk = fnv1a_i64(hk, colW_i);
                hk = fnv1a_i64(hk, fs_i);
                hk = fnv1a_i64(hk, settings.show_statistics ? 1 : 0);
                hk = fnv1a_i64(hk, is_stream_last ? 1 : 0);
                hk = fnv1a_i64(hk, m.stats.tokens);
                hk = fnv1a_i64(hk, (int64_t)m.tool_calls.size());
                hk = fnv1a_i64(hk, (int64_t)m.swarm_results.size());
                for (const auto& tc : m.tool_calls) {
                    hk = fnv1a_str(hk, tc.status);
                    hk = fnv1a_i64(hk, (int64_t)tc.output.size());
                }
                for (const auto& sw : m.swarm_results) {
                    hk = fnv1a_str(hk, sw.status);
                    hk = fnv1a_i64(hk, (int64_t)sw.output.size());
                    hk = fnv1a_i64(hk, (int64_t)sw.reasoning.size());
                    hk = fnv1a_i64(hk, (int64_t)sw.tool_calls.size());
                }
                for (int ek = 0; ek < 64; ++ek) {
                    if (expanded_code_blocks.count(code_block_key(m.id, ek))) hk = fnv1a_i64(hk, 9000 + ek);
                }

                auto& ce = msg_layout_cache[m.id];
                if (ce.hash != hk) {
                    ce.hash = hk;
                    ce.parts.clear();
                    ce.md_layouts.clear();
                    ce.part_heights.clear();
                    ce.user_bw = 110.0f;
                    float mh = 0.0f;
                    if (m.role == "user") {
                        if (!m.attachments.empty() || !m.active_skill.empty()) mh += 22.0f;
                        ce.parts = split_markdown_blocks(m.content);
                        ce.md_layouts.resize(ce.parts.size());
                        ce.part_heights.resize(ce.parts.size(), 0.0f);
                        float max_bw = colW * 0.76f;
                        float measured_w = 100.0f;
                        float content_h = 0.0f;
                        for (size_t ui = 0; ui < ce.parts.size(); ++ui) {
                            if (ce.parts[ui].is_code) {
                                measured_w = max_bw;
                                float ch = measure_text_height(g, ce.parts[ui].text, fCode, max_bw - 44.0f) + 20.0f;
                                ce.part_heights[ui] = ch;
                                content_h += ch;
                            } else {
                                ce.md_layouts[ui] = layout_markdown_rich(g, ce.parts[ui].text, max_bw - 28.0f, 9.6f * fs);
                                measured_w = std::max(measured_w, ce.md_layouts[ui].max_line_width + 32.0f);
                                ce.part_heights[ui] = ce.md_layouts[ui].total_height + 4.0f;
                                content_h += ce.part_heights[ui];
                            }
                        }
                        ce.user_bw = std::min(max_bw, std::max(110.0f, measured_w));
                        float bh = std::max(36.0f, content_h + 18.0f);
                        mh += bh + 6.0f;
                        if (settings.show_statistics && m.stats.tokens > 0) mh += 18.0f;
                        mh += 24.0f + 16.0f;
                    } else {
                        bool has_work = !m.reasoning.empty() || !m.tool_calls.empty() || !m.swarm_results.empty();
                        if (has_work) {
                            mh += 28.0f;
                            if (m.reasoning_expanded) {
                                if (!m.reasoning.empty()) {
                                    mh += measure_text_height(g, m.reasoning, fSmall, colW - 36.0f) + 14.0f;
                                }
                                for (const auto& tc : m.tool_calls) {
                                    if (tc.name == "spawn_subagent" || tc.name == "spawn_swarm") continue;
                                    mh += 46.0f + (tc.output.empty() ? 0.0f : std::min(84.0f, measure_text_height(g, tc.output.substr(0, 360), fCode, colW - 52.0f) + 10.0f)) + 6.0f;
                                }
                                for (const auto& sw : m.swarm_results) {
                                    float th = sw.tool_calls.empty() ? 0.0f : ((float)std::min<size_t>(4, sw.tool_calls.size()) * 17.0f + 4.0f);
                                    mh += 48.0f + th + (sw.output.empty() ? 0.0f : std::min(104.0f, measure_text_height(g, sw.output.substr(0, 420), fSmall, colW - 52.0f) + 10.0f)) + 6.0f;
                                }
                                mh += 8.0f;
                            }
                        }
                        ce.parts = split_markdown_blocks(m.content.empty() && is_stream_last ? "..." : m.content);
                        ce.md_layouts.resize(ce.parts.size());
                        ce.part_heights.resize(ce.parts.size(), 0.0f);
                        for (size_t pi = 0; pi < ce.parts.size(); ++pi) {
                            if (ce.parts[pi].is_code) {
                                bool is_exp = expanded_code_blocks.count(code_block_key(m.id, (int)pi)) > 0;
                                float ch = is_exp ? (measure_text_height(g, ce.parts[pi].text, fCode, colW - 32.0f) + 40.0f) : 34.0f;
                                ce.part_heights[pi] = ch;
                                mh += ch + 8.0f;
                            } else {
                                ce.md_layouts[pi] = layout_markdown_rich(g, ce.parts[pi].text, colW, 9.6f * fs);
                                ce.part_heights[pi] = ce.md_layouts[pi].total_height;
                                mh += ce.part_heights[pi] + 8.0f;
                            }
                        }
                        if (settings.show_statistics && (m.stats.tokens > 0 || !m.stats.model.empty())) mh += 24.0f;
                        mh += 26.0f + 18.0f;
                    }
                    ce.total_h = mh;
                }
                layouts.push_back({totalH, ce.total_h, &ce});
                totalH += ce.total_h;
            }

            // Capture pending Review Gate modal info (rendered as foreground overlay so it's NEVER hidden by scroll!)
            bool review_pending = false;
            std::string rev_who, rev_model, rev_headline, rev_tool, rev_desc;
            int rev_queued = 0;
            {
                std::lock_guard<std::mutex> rlk(review_gate.mu);
                review_pending = review_gate.pending;
                rev_who = review_gate.requester;
                rev_model = review_gate.requester_model;
                rev_headline = review_gate.headline;
                rev_tool = review_gate.tool_name;
                rev_desc = review_gate.summary;
                rev_queued = review_gate.queued_count.load();
            }

            max_scroll_y = std::max(0.0f, totalH - viewH);
            target_scroll_y = std::min(max_scroll_y, std::max(0.0f, target_scroll_y));
            scroll_y = std::min(max_scroll_y, std::max(0.0f, scroll_y));

            g.SetClip(RectF(mainX, viewTop, mainW, viewH));
            for (int mi = 0; mi < (int)conv.messages.size(); ++mi) {
                float y = viewTop + layouts[mi].y - scroll_y;
                if (y + layouts[mi].h < viewTop - 40 || y > viewBot + 40) continue;
                const auto& m = conv.messages[mi];

                if (m.role == "user") {
                    if (!m.attachments.empty() || !m.active_skill.empty()) {
                        std::string chips;
                        if (!m.active_skill.empty()) chips += "[/" + m.active_skill + "]   ";
                        for (const auto& a : m.attachments) chips += "[file: " + a.name + "]  ";
                        draw_text_utf8(g, chips, fSmall, RectF(colX, y, colW, 18), t.accent_blue, Gdiplus::StringAlignmentFar);
                        y += 22.0f;
                    }
                    const CachedMsgLayout& ce = *layouts[mi].cl;
                    float content_h = 0.0f;
                    for (float ph_i : ce.part_heights) content_h += ph_i;
                    float bw = ce.user_bw;
                    float bh = std::max(36.0f, content_h + 18.0f);
                    float bx = colX + colW - bw;
                    if (t.rich_surfaces) fill_surface_rect(g, bx, y, bw, bh, 18, t.bg_user_bubble, t);
                    else stroke_surface_rect(g, bx, y, bw, bh, 0, t.border, t);

                    float uy = y + 10.0f;
                    for (size_t ui = 0; ui < ce.parts.size(); ++ui) {
                        if (ce.parts[ui].is_code) {
                            float ch = ce.part_heights[ui] - 6.0f;
                            fill_stroke_surface_rect(g, bx + 12, uy, bw - 24, ch, 6, t.bg_code, t.border, t);
                            draw_text_utf8(g, ce.parts[ui].text, fCode, RectF(bx + 18, uy + 6, bw - 36, ch - 10), t.text_primary);
                            uy += ch + 6.0f;
                        } else {
                            draw_markdown_layout(g, ce.md_layouts[ui], bx + 14.0f, uy, 9.6f * fs, t, t.text_primary);
                            uy += ce.part_heights[ui];
                        }
                    }
                    y += bh + 6.0f;

                    if (settings.show_statistics && m.stats.tokens > 0) {
                        char sb[128];
                        if (m.stats.tps > 0)
                            std::snprintf(sb, sizeof(sb), "%d tokens  ·  %.2f tk/s", m.stats.tokens, m.stats.tps);
                        else
                            std::snprintf(sb, sizeof(sb), "%d tokens", m.stats.tokens);
                        draw_text_utf8(g, sb, fSmall, RectF(colX, y, colW, 16), t.text_muted, Gdiplus::StringAlignmentFar);
                        y += 18.0f;
                    }
                    // User action bar (Copy, Edit, Fork, Export, Del)
                    struct Act { const char* lbl; const char* id; };
                    static const Act uacts[] = {{"Copy","msg_copy"},{"Edit","msg_edit"},{"Fork","msg_fork"},{"Export","msg_export"},{"Del","msg_del"}};
                    float ax = colX + colW;
                    for (int k = 4; k >= 0; --k) {
                        float aw = 44.0f;
                        ax -= aw;
                        RectF ar(ax, y, aw - 4, 20);
                        draw_text_utf8(g, uacts[k].lbl, fSmall, ar, t.text_muted, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
                        hits.push_back({ar, uacts[k].id, mi, ""});
                    }
                } else {
                    // Unified Collapsible Reasoning + Swarms + Web Searches + Tools Accordion!
                    bool has_work = !m.reasoning.empty() || !m.tool_calls.empty() || !m.swarm_results.empty();
                    if (has_work) {
                        std::string summary = build_work_summary(m) + (m.reasoning_expanded ? "  ▾" : "  ▸");
                        float sw = std::min(colW, measure_text_width(g, summary, fBold) + 22.0f);
                        RectF rHead(colX, y, sw, 24);
                        if (is_hovered("toggle_reason", mi) || !m.swarm_results.empty() || !m.tool_calls.empty()) {
                            fill_surface_rect(g, rHead.X, rHead.Y, rHead.Width, rHead.Height, 6, t.bg_surface, t);
                            stroke_surface_rect(g, rHead.X, rHead.Y, rHead.Width, rHead.Height, 6, t.border, t);
                        }
                        draw_text_utf8(g, summary, fBold, RectF(rHead.X + 8, rHead.Y, rHead.Width - 12, rHead.Height),
                            (!m.swarm_results.empty() || !m.tool_calls.empty()) ? t.accent_blue : t.text_secondary,
                            Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentCenter, true);
                        hits.push_back({rHead, "toggle_reason", mi, ""});
                        y += 28.0f;

                        if (m.reasoning_expanded) {
                            float railTop = y;
                            if (!m.reasoning.empty()) {
                                float rh = measure_text_height(g, m.reasoning, fSmall, colW - 36.0f) + 6.0f;
                                draw_text_utf8(g, m.reasoning, fSmall, RectF(colX + 20, y + 2, colW - 30, rh), t.text_muted);
                                y += rh + 8.0f;
                            }
                            // Web searches & Computer Use tools inside Reasoning!
                            for (const auto& tc : m.tool_calls) {
                                if (tc.name == "spawn_subagent" || tc.name == "spawn_swarm") continue;
                                float oh = tc.output.empty() ? 0.0f : std::min(84.0f, measure_text_height(g, tc.output.substr(0, 360), fCode, colW - 52.0f) + 10.0f);
                                float ch = 46.0f + oh;
                                fill_surface_rect(g, colX + 18, y, colW - 20, ch, 8, t.bg_surface, t);
                                stroke_surface_rect(g, colX + 18, y, colW - 20, ch, 8, t.border, t);
                                Color sc = tc.status == "done" ? t.accent_green : (tc.status == "denied" || tc.status == "error" ? t.accent_red : t.accent_amber);
                                std::string tag = (tc.name == "web_search" || tc.name == "fetch_url") ? "[Web] " : "[Tool] ";
                                draw_text_utf8(g, tag + tc.name + "  (" + tc.status + ")", fBold, RectF(colX + 28, y + 5, colW - 40, 18), sc);
                                draw_text_utf8(g, tc.arguments, fSmall, RectF(colX + 28, y + 23, colW - 40, 18), t.text_muted, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentNear, true);
                                if (!tc.output.empty()) {
                                    draw_text_utf8(g, tc.output.substr(0, 360), fCode, RectF(colX + 28, y + 42, colW - 40, oh - 4), t.text_secondary);
                                }
                                y += ch + 6.0f;
                            }
                            // Swarm sub-agents inside Reasoning (clickable to enter sub-agent chat!)
                            for (int sw_i = 0; sw_i < (int)m.swarm_results.size(); ++sw_i) {
                                const auto& sw_item = m.swarm_results[sw_i];
                                float th = sw_item.tool_calls.empty() ? 0.0f : ((float)std::min<size_t>(4, sw_item.tool_calls.size()) * 17.0f + 4.0f);
                                float oh = sw_item.output.empty() ? 0.0f : std::min(104.0f, measure_text_height(g, sw_item.output.substr(0, 420), fSmall, colW - 52.0f) + 10.0f);
                                float ch = 48.0f + th + oh;
                                RectF swCard(colX + 18, y, colW - 20, ch);
                                bool sw_hov = is_hovered("open_swarm_chat", sw_i);
                                fill_surface_rect(g, swCard.X, swCard.Y, swCard.Width, swCard.Height, 8,
                                    sw_hov ? t.bg_surface_hover : t.bg_surface, t);
                                stroke_surface_rect(g, swCard.X, swCard.Y, swCard.Width, swCard.Height, 8, t.accent_blue, t);
                                Color stc = sw_item.status == "done" ? t.accent_green : (sw_item.status == "error" ? t.accent_red : t.accent_amber);
                                std::string sk_tag = sw_item.skill.empty() ? "" : (" [/" + sw_item.skill + "]");
                                char tps_buf[32] = {};
                                if (sw_item.tps > 0.0) std::snprintf(tps_buf, sizeof(tps_buf), " · %.1f tk/s", sw_item.tps);
                                draw_text_utf8(g, "[Swarm W" + std::to_string(std::max(1, sw_item.wave)) + "] " + sw_item.name + " (" + sw_item.role + ") · " + sw_item.model + sk_tag + " [" + sw_item.status + "]" + tps_buf,
                                    fBold, RectF(colX + 28, y + 5, colW - 132, 18), stc, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentNear, true);

                                RectF rOpenSw(colX + colW - 94.0f, y + 4.0f, 84.0f, 20.0f);
                                fill_stroke_surface_rect(g, rOpenSw.X, rOpenSw.Y, rOpenSw.Width, rOpenSw.Height, 5, t.bg_surface_active, t.accent_blue, t);
                                draw_text_utf8(g, "Open Chat ->", fMicro, rOpenSw, t.accent_blue, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);

                                draw_text_utf8(g, "Task: " + sw_item.task, fSmall, RectF(colX + 28, y + 24, colW - 40, 18), t.text_muted, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentNear, true);
                                float sy_in = y + 43.0f;
                                for (size_t wi = 0; wi < sw_item.tool_calls.size() && wi < 4; ++wi) {
                                    const auto& wtc = sw_item.tool_calls[wi];
                                    Color wtc_col = wtc.status == "done" ? t.accent_green : (wtc.status == "denied" || wtc.status == "error" ? t.accent_red : t.accent_amber);
                                    draw_text_utf8(g, "  -> " + wtc.name + " (" + wtc.status + ")  " + wtc.arguments.substr(0, 72),
                                        fMicro, RectF(colX + 28, sy_in, colW - 40, 16), wtc_col, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentNear, true);
                                    sy_in += 17.0f;
                                }
                                if (!sw_item.tool_calls.empty()) sy_in += 4.0f;
                                if (!sw_item.output.empty()) {
                                    draw_text_utf8(g, sw_item.output.substr(0, 420), fSmall, RectF(colX + 28, sy_in, colW - 40, oh - 4), t.text_secondary);
                                }
                                hits.push_back({swCard, "open_swarm_chat", sw_i, m.id});
                                y += ch + 6.0f;
                            }
                            Pen rLine(t.border_strong, 2.0f);
                            g.DrawLine(&rLine, colX + 6.0f, railTop, colX + 6.0f, std::max(railTop + 12.0f, y - 4.0f));
                            y += 8.0f;
                        }
                    }

                    // Rich Markdown response from cached layout (zero duplicate parsing/layout!)
                    const CachedMsgLayout& ce = *layouts[mi].cl;
                    for (int pi = 0; pi < (int)ce.parts.size(); ++pi) {
                        const auto& p = ce.parts[pi];
                        if (p.is_code) {
                            std::string ckey = code_block_key(m.id, pi);
                            bool is_exp = expanded_code_blocks.count(ckey) > 0;
                            float ch = ce.part_heights[pi];
                            if (t.rich_surfaces) fill_stroke_surface_rect(g, colX, y, colW, ch, 8, t.bg_code, t.border, t);
                            else stroke_surface_rect(g, colX, y, colW, ch, 8, t.border, t);

                            int nlines = count_lines_in_text(p.text);
                            std::string hdr_lbl = std::string(is_exp ? "▾  " : "▸  ")
                                + (p.lang.empty() ? "code" : p.lang)
                                + "  ·  " + std::to_string(nlines) + (nlines == 1 ? " line" : " lines");
                            RectF rHdrToggle(colX + 6, y + 3, colW - 252, 26);
                            draw_text_utf8(g, hdr_lbl, fSmall, RectF(rHdrToggle.X + 6, rHdrToggle.Y, rHdrToggle.Width - 6, rHdrToggle.Height),
                                t.text_secondary, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentCenter, true);
                            hits.push_back({rHdrToggle, "toggle_code", mi, ckey});

                            // Show/Hide, Preview, Save, and Copy buttons
                            std::string payload_code = p.lang + "\x1F" + p.text;
                            RectF rCp(colX + colW - 56, y + 5, 48, 22);
                            RectF rSv(colX + colW - 108, y + 5, 46, 22);
                            RectF rPv(colX + colW - 172, y + 5, 58, 22);
                            RectF rSh(colX + colW - 228, y + 5, 50, 22);
                            fill_surface_rect(g, rSh.X, rSh.Y, rSh.Width, rSh.Height, 5, is_exp ? t.bg_surface_active : t.bg_surface, t);
                            stroke_surface_rect(g, rSh.X, rSh.Y, rSh.Width, rSh.Height, 5, t.border, t);
                            draw_text_utf8(g, is_exp ? "Hide" : "Show", fSmall, rSh, t.text_primary, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
                            hits.push_back({rSh, "toggle_code", mi, ckey});
                            fill_surface_rect(g, rPv.X, rPv.Y, rPv.Width, rPv.Height, 5, t.accent_blue, t);
                            draw_text_utf8(g, "Preview", fSmall, rPv, Color(255, 255, 255, 255), Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
                            hits.push_back({rPv, "preview_code", mi, payload_code});
                            fill_surface_rect(g, rSv.X, rSv.Y, rSv.Width, rSv.Height, 5, t.bg_surface_active, t);
                            draw_text_utf8(g, "Save", fSmall, rSv, t.text_primary, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
                            hits.push_back({rSv, "save_code", mi, payload_code});
                            fill_surface_rect(g, rCp.X, rCp.Y, rCp.Width, rCp.Height, 5, t.bg_surface_active, t);
                            draw_text_utf8(g, "Copy", fSmall, rCp, t.text_primary, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
                            hits.push_back({rCp, "copy_code", mi, p.text});
                            if (is_exp) {
                                Pen cdiv(t.border, 1.0f);
                                g.DrawLine(&cdiv, colX + 8.0f, y + 31.0f, colX + colW - 8.0f, y + 31.0f);
                                draw_text_utf8(g, p.text, fCode, RectF(colX + 12, y + 36, colW - 24, ch - 40), t.text_primary);
                            }
                            y += ch + 8.0f;
                        } else {
                            draw_markdown_layout(g, ce.md_layouts[pi], colX, y, 9.6f * fs, t, t.text_primary);
                            y += ce.part_heights[pi] + 8.0f;
                        }
                    }

                    // Assistant Metadata badge row (Exact match to Screenshot 3: [Qwen3.5 4B] 94 tokens 5.1s 18.44 tk/s)
                    if (settings.show_statistics && (m.stats.tokens > 0 || !m.stats.model.empty())) {
                        std::string mtag = m.stats.model.empty() ? "Qwen3.5 4B" : m.stats.model;
                        float mw = measure_text_width(g, mtag, fSmall) + 18.0f;
                        fill_stroke_round_rect(g, colX, y, mw, 20, 6, t.bg_surface, t.border);
                        draw_text_utf8(g, mtag, fSmall, RectF(colX, y, mw, 20), t.text_secondary, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
                        if (m.stats.tokens > 0) {
                            char sb[160];
                            std::snprintf(sb, sizeof(sb), "%d tokens  ·  %.1fs  ·  %.2f tk/s",
                                m.stats.tokens, m.stats.elapsed, m.stats.tps);
                            draw_text_utf8(g, sb, fSmall, RectF(colX + mw + 12, y + 2, colW - mw - 12, 18), t.text_muted);
                        }
                        y += 24.0f;
                    }

                    // Assistant action row (Copy, Speak/Stop, Edit, Regen, Continue, Fork, Export, Del)
                    bool is_spk = tts_player.is_speaking_msg(m.id);
                    struct Act { const char* lbl; const char* id; };
                    static const Act aacts[] = {
                        {"Copy","msg_copy"},{"Speak","msg_speak"},{"Edit","msg_edit"},{"Regen","msg_regen"},
                        {"Continue","msg_cont"},{"Fork","msg_fork"},{"Export","msg_export"},{"Del","msg_del"}
                    };
                    float ax = colX;
                    for (int k = 0; k < 8; ++k) {
                        const char* lbl = (k == 1 && is_spk) ? "Stop" : aacts[k].lbl;
                        float aw = (k == 4) ? 58.0f : 44.0f;
                        RectF ar(ax, y, aw, 20);
                        draw_text_utf8(g, lbl, fSmall, ar, (k == 1 && is_spk) ? t.accent_blue : t.text_muted, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentCenter);
                        hits.push_back({ar, aacts[k].id, mi, m.id});
                        ax += aw + 4.0f;
                    }
                }
            }

            g.ResetClip();

            // Floating Foreground Agent Approval Modal ("Coder-agent wants to access C:\games")
            if (review_pending) {
                if (t.rich_surfaces) {
                    SolidBrush dim(Color(115, 0, 0, 0));
                    g.FillRectangle(&dim, mainX, topY, mainW, (float)H - topY);
                }
                float mw = std::min(520.0f, mainW - 48.0f);
                float mh = 176.0f;
                float mx = mainX + (mainW - mw) * 0.5f;
                float my = std::max(topY + 24.0f, compY - mh - 24.0f);
                fill_surface_rect(g, mx, my, mw, mh, 12, t.bg_popover, t);
                stroke_surface_rect(g, mx, my, mw, mh, 12, t.accent_amber, t, 2.0f);

                std::string badge = rev_who + (rev_model.empty() ? "" : (" · " + rev_model)) + " · " + rev_tool;
                if (rev_queued > 1) badge += "  (1 of " + std::to_string(rev_queued) + " pending)";
                draw_text_utf8(g, badge, fMicro, RectF(mx + 16, my + 12, mw - 32, 16), t.accent_amber, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentNear, true);
                draw_text_utf8(g, rev_headline, fBold, RectF(mx + 16, my + 30, mw - 32, 24), t.text_primary, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentNear, true);

                fill_surface_rect(g, mx + 16, my + 58, mw - 32, 62, 8, t.bg_code, t);
                stroke_surface_rect(g, mx + 16, my + 58, mw - 32, 62, 8, t.border, t);
                draw_text_utf8(g, rev_desc, fCode, RectF(mx + 24, my + 64, mw - 48, 50), t.text_secondary);

                RectF rApp(mx + 16, my + 132, 128, 32), rDen(mx + 154, my + 132, 112, 32);
                fill_surface_rect(g, rApp.X, rApp.Y, rApp.Width, rApp.Height, 8, t.accent_green, t);
                draw_text_utf8(g, "✓ Approve", fBold, rApp, Color(255, 255, 255, 255), Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
                hits.push_back({rApp, "review_approve", 0, ""});
                fill_surface_rect(g, rDen.X, rDen.Y, rDen.Width, rDen.Height, 8, t.accent_red, t);
                draw_text_utf8(g, "✕ Deny", fBold, rDen, Color(255, 255, 255, 255), Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
                hits.push_back({rDen, "review_deny", 0, ""});
                draw_text_utf8(g, "Request Review Mode", fMicro, RectF(mx + 276, my + 132, mw - 292, 32), t.text_muted, Gdiplus::StringAlignmentFar, Gdiplus::StringAlignmentCenter);
            }
        }

        // === 4. ATTACHMENT CHIPS, FORMATTING TOOLBAR & LIVE PROMPT PREVIEW ABOVE COMPOSER ===
        float stackY = compY - 6.0f;
        if (!pending_attachments.empty()) {
            stackY -= 24.0f;
            float cx = colX + 4.0f;
            for (int i = 0; i < (int)pending_attachments.size(); ++i) {
                std::string lbl = pending_attachments[i].name + "  ×";
                float cw = measure_text_width(g, lbl, fSmall) + 16.0f;
                RectF cr(cx, stackY, cw, 22);
                fill_surface_rect(g, cr.X, cr.Y, cr.Width, cr.Height, 6, t.bg_surface_active, t);
                draw_text_utf8(g, lbl, fSmall, cr, t.accent_blue, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
                hits.push_back({cr, "rm_att", i, ""});
                cx += cw + 6.0f;
            }
            stackY -= 4.0f;
        }
        if (format_bar_open) {
            stackY -= 30.0f;
            fill_surface_rect(g, colX, stackY, colW, 28, 8, t.bg_surface, t);
            stroke_surface_rect(g, colX, stackY, colW, 28, 8, t.border, t);
            struct FmtBtn { const char* lbl; const char* id; float w; };
            static const FmtBtn fbtns[] = {
                {"B", "fmt_bold", 28}, {"I", "fmt_ital", 28}, {"S", "fmt_strike", 28},
                {"</>", "fmt_code", 38}, {"Code Block", "fmt_fence", 74},
                {"H#", "fmt_head", 32}, {"• List", "fmt_list", 48}, {"> Quote", "fmt_quote", 58}
            };
            float fx = colX + 6.0f;
            for (const auto& fb : fbtns) {
                RectF r(fx, stackY + 3, fb.w, 22);
                if (is_hovered(fb.id, 0)) fill_surface_rect(g, r.X, r.Y, r.Width, r.Height, 5, t.bg_surface_hover, t);
                draw_text_utf8(g, fb.lbl, fSmall, r, t.text_primary, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
                hits.push_back({r, fb.id, 0, ""});
                fx += fb.w + 4.0f;
            }
            RectF rPrev(colX + colW - 96, stackY + 3, 90, 22);
            fill_surface_rect(g, rPrev.X, rPrev.Y, rPrev.Width, rPrev.Height, 5, format_preview_on ? t.accent_blue : t.bg_surface_active, t);
            draw_text_utf8(g, format_preview_on ? "Preview: ON" : "Preview", fSmall, rPrev,
                format_preview_on ? Color(255, 255, 255, 255) : t.text_primary,
                Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
            hits.push_back({rPrev, "fmt_preview", 0, ""});

            if (format_preview_on && preview_box_h > 0.0f && !comp_preview_txt.empty()) {
                stackY -= (preview_box_h + 6.0f);
                fill_surface_rect(g, colX, stackY, colW, preview_box_h, 8, t.bg_popover, t);
                stroke_surface_rect(g, colX, stackY, colW, preview_box_h, 8, t.accent_blue, t);
                draw_text_utf8(g, "Formatted Prompt Preview", fMicro, RectF(colX + 12, stackY + 4, 220, 14), t.accent_blue);
                g.SetClip(RectF(colX + 10, stackY + 18, colW - 20, preview_box_h - 22));
                auto pl = layout_markdown_rich(g, comp_preview_txt, colW - 28.0f, 9.4f * fs);
                draw_markdown_layout(g, pl, colX + 12.0f, stackY + 20.0f, 9.4f * fs, t, t.text_primary);
                g.ResetClip();
            }
        }

        // Queued Messages Tray (Send now / Edit / Don't send)
        {
            auto qit = queued_messages.find(conv.id);
            if (qit != queued_messages.end() && !qit->second.empty()) {
                const auto& qlist = qit->second;
                size_t show_n = std::min<size_t>(4, qlist.size());
                for (int qi = (int)show_n - 1; qi >= 0; --qi) {
                    const auto& qm = qlist[qi];
                    stackY -= 36.0f;
                    RectF qr(colX, stackY, colW, 32.0f);
                    fill_stroke_surface_rect(g, qr.X, qr.Y, qr.Width, qr.Height, 8, t.bg_popover, t.border_strong, t);

                    std::string tag = (qlist.size() == 1) ? "Queued" : ("#" + std::to_string(qi + 1));
                    float tagW = measure_text_width(g, tag, fMicro) + 12.0f;
                    RectF rTag(qr.X + 8.0f, qr.Y + 6.0f, tagW, 20.0f);
                    fill_surface_rect(g, rTag.X, rTag.Y, rTag.Width, rTag.Height, 5, t.bg_surface_active, t);
                    draw_text_utf8(g, tag, fMicro, rTag, t.accent_blue, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);

                    // Action buttons on right: [Send now] [Edit] [×]
                    float bx = qr.X + qr.Width - 8.0f;
                    RectF rDel(bx - 24.0f, qr.Y + 4.0f, 24.0f, 24.0f); bx -= 28.0f;
                    RectF rEdit(bx - 42.0f, qr.Y + 4.0f, 42.0f, 24.0f); bx -= 46.0f;
                    RectF rNow(bx - 70.0f, qr.Y + 4.0f, 70.0f, 24.0f); bx -= 76.0f;

                    fill_surface_rect(g, rNow.X, rNow.Y, rNow.Width, rNow.Height, 6, t.accent_blue, t);
                    draw_text_utf8(g, "Send now", fMicro, rNow, Color(255, 255, 255, 255), Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
                    hits.push_back({rNow, "q_send_now", qi, qm.id});

                    fill_stroke_surface_rect(g, rEdit.X, rEdit.Y, rEdit.Width, rEdit.Height, 6, t.bg_surface_active, t.border, t);
                    draw_text_utf8(g, "Edit", fMicro, rEdit, t.text_primary, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
                    hits.push_back({rEdit, "q_edit", qi, qm.id});

                    fill_stroke_surface_rect(g, rDel.X, rDel.Y, rDel.Width, rDel.Height, 6, t.bg_surface_active, t.border, t);
                    draw_text_utf8(g, "×", fSmall, rDel, t.accent_red, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
                    hits.push_back({rDel, "q_cancel", qi, qm.id});

                    std::string prev = qm.raw_text;
                    for (char& ch : prev) if (ch == '\r' || ch == '\n') ch = ' ';
                    if (!qm.attachments.empty()) {
                        if (!prev.empty()) prev += "  ";
                        prev += "[" + std::to_string(qm.attachments.size()) + (qm.attachments.size() == 1 ? " file]" : " files]");
                    }
                    float tx = rTag.X + rTag.Width + 8.0f;
                    draw_text_utf8(g, prev, fSmall, RectF(tx, qr.Y, std::max(40.0f, bx - tx), qr.Height),
                        t.text_primary, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentCenter, true);
                }
                if (qlist.size() > show_n) {
                    stackY -= 18.0f;
                    draw_text_utf8(g, "+" + std::to_string(qlist.size() - show_n) + " more queued", fMicro,
                        RectF(colX + 8.0f, stackY, colW - 16.0f, 16.0f), t.text_muted);
                }
                stackY -= 4.0f;
            }
        }

        // === 5. BOTTOM COMPOSER PILL (Auto-grows cleanly on Shift+Enter!) ===
        float radius = (line_cnt <= 1) ? 26.0f : 18.0f;
        fill_surface_rect(g, composer_rect.X, composer_rect.Y, composer_rect.Width, composer_rect.Height, radius, t.bg_surface, t);
        stroke_surface_rect(g, composer_rect.X, composer_rect.Y, composer_rect.Width, composer_rect.Height, radius, t.border, t);

        // Anchor pill buttons cleanly to bottom row as composer grows upward
        float btnRowY = composer_rect.Y + composer_rect.Height - 42.0f;

        // '+' Circle Button
        btn_plus_rect = RectF(composer_rect.X + 10, btnRowY, 32, 32);
        fill_surface_rect(g, btn_plus_rect.X, btn_plus_rect.Y, btn_plus_rect.Width, btn_plus_rect.Height, 16,
            is_hovered("btn_plus", 0) ? t.bg_surface_hover : t.bg_surface_active, t);
        draw_text_utf8(g, "+", fSub, btn_plus_rect, t.text_primary, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
        hits.push_back({btn_plus_rect, "btn_plus", 0, ""});

        // 'Aa' Formatting Bar Toggle Button
        btn_fmt_rect = RectF(composer_rect.X + 46, btnRowY + 2, 28, 28);
        fill_surface_rect(g, btn_fmt_rect.X, btn_fmt_rect.Y, btn_fmt_rect.Width, btn_fmt_rect.Height, 8,
            format_bar_open ? t.accent_blue : (is_hovered("btn_fmt", 0) ? t.bg_surface_hover : t.bg_surface), t);
        draw_text_utf8(g, "Aa", fSmall, btn_fmt_rect,
            format_bar_open ? Color(255, 255, 255, 255) : t.text_muted,
            Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
        hits.push_back({btn_fmt_rect, "btn_fmt", 0, ""});

        // Voice Mic Button (Whisper offline dictation!)
        btn_mic_rect = RectF(composer_rect.X + 78, btnRowY + 2, 28, 28);
        bool mic_rec = voice_recorder.is_recording();
        bool mic_busy = transcribing_voice.load();
        fill_surface_rect(g, btn_mic_rect.X, btn_mic_rect.Y, btn_mic_rect.Width, btn_mic_rect.Height, 8,
            mic_rec ? t.accent_red : (mic_busy ? t.accent_amber : (is_hovered("btn_mic", 0) ? t.bg_surface_hover : t.bg_surface)), t);
        draw_icon(g, mic_rec ? "stop" : "mic", btn_mic_rect.X + 6, btn_mic_rect.Y + 6, 16,
            (mic_rec || mic_busy) ? Color(255, 255, 255, 255) : t.text_muted);
        hits.push_back({btn_mic_rect, "btn_mic", 0, ""});

        // Subtle placeholder hint if composer is empty (Win32 multiline EDIT ignores EM_SETCUEBANNER)
        bool cur_streaming = is_active_conv_streaming();
        std::string cur_comp_txt = get_composer_text();
        if (cur_comp_txt.empty() && GetFocus() != edit_composer) {
            std::string ph = mic_rec ? "Recording... click stop when done"
                : (mic_busy ? "Transcribing..." : (cur_streaming ? "Type to queue next message..." : "Type a message..."));
            draw_text_utf8(g, ph, fReg,
                RectF(composer_rect.X + 114, composer_rect.Y + 14, 260, 24), mic_rec ? t.accent_red : t.text_muted);
        }

        // Right-side controls laid out from right to left inside composer pill
        float rx = composer_rect.X + composer_rect.Width - 10.0f;

        // Send / Stop circle button
        btn_send_rect = RectF(rx - 32.0f, btnRowY, 32.0f, 32.0f);
        fill_surface_rect(g, btn_send_rect.X, btn_send_rect.Y, btn_send_rect.Width, btn_send_rect.Height, 16,
            cur_streaming ? t.accent_red : (is_hovered("btn_send", 0) ? t.accent_blue : t.send_btn_bg), t);
        draw_text_utf8(g, cur_streaming ? "■" : "↑", fBold, btn_send_rect,
            (cur_streaming || is_hovered("btn_send", 0)) ? Color(255, 255, 255, 255) : t.send_btn_fg,
            Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
        hits.push_back({btn_send_rect, cur_streaming ? "btn_stop_explicit" : "btn_send", 0, ""});
        rx -= 40.0f;

        // Explicit blue Queue button when user typed text while agent is streaming
        if (cur_streaming && (!cur_comp_txt.empty() || !pending_attachments.empty())) {
            float qw = 66.0f;
            RectF rQ(rx - qw, btnRowY + 2.0f, qw, 28.0f);
            fill_surface_rect(g, rQ.X, rQ.Y, rQ.Width, rQ.Height, 8, t.accent_blue, t);
            draw_text_utf8(g, "Queue ↑", fMicro, rQ, Color(255, 255, 255, 255),
                Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
            hits.push_back({rQ, "btn_send", 0, ""});
            rx -= (qw + 6.0f);
        }

        // Reasoning effort pill (Off / Low / Medium / High / Max + HC indicator when Hyper Context is ON)
        std::string rlbl = "Medium";
        if (settings.reasoning_effort == "off") rlbl = "Off";
        else if (settings.reasoning_effort == "low") rlbl = "Low";
        else if (settings.reasoning_effort == "high") rlbl = "High";
        else if (settings.reasoning_effort == "max") rlbl = "Max";
        if (settings.hyper_context) rlbl += " · HC";
        float rw = measure_text_width(g, rlbl, fSmall) + 18.0f;
        btn_reason_rect = RectF(rx - rw, btnRowY + 2.0f, rw, 28.0f);
        if (popover == PopoverKind::ReasoningEffort || is_hovered("btn_reason", 0))
            fill_surface_rect(g, btn_reason_rect.X, btn_reason_rect.Y, btn_reason_rect.Width, btn_reason_rect.Height, 8, t.bg_surface_active, t);
        if (settings.hyper_context)
            stroke_surface_rect(g, btn_reason_rect.X, btn_reason_rect.Y, btn_reason_rect.Width, btn_reason_rect.Height, 8, t.accent_blue, t);
        draw_text_utf8(g, rlbl, fSmall, btn_reason_rect, settings.hyper_context ? t.accent_blue : t.text_secondary,
            Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
        hits.push_back({btn_reason_rect, "btn_reason", 0, ""});
        rx -= (rw + 6.0f);

        // Model Picker Pill (e.g. "Qwen3.5 [4B]")
        auto mi = current_model_info();
        std::string mname = format_model_label(mi, settings.model_name_format);
        float nameW = measure_text_width(g, mname, fBold);
        float badgeW = mi.size_badge.empty() ? 0.0f : (measure_text_width(g, mi.size_badge, fMicro) + 10.0f);
        float totalMW = nameW + badgeW + 14.0f;
        btn_model_rect = RectF(rx - totalMW, btnRowY + 2.0f, totalMW, 28.0f);
        if (popover == PopoverKind::ModelPicker || is_hovered("btn_model", 0))
            fill_surface_rect(g, btn_model_rect.X, btn_model_rect.Y, btn_model_rect.Width, btn_model_rect.Height, 8, t.bg_surface_active, t);
        draw_text_utf8(g, mname, fBold, RectF(btn_model_rect.X + 4, btn_model_rect.Y, nameW + 4, 28), t.text_primary, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentCenter);
        if (!mi.size_badge.empty()) {
            RectF br(btn_model_rect.X + nameW + 8, btn_model_rect.Y + 6, badgeW, 16);
            fill_surface_rect(g, br.X, br.Y, br.Width, br.Height, 5, t.bg_surface_active, t);
            stroke_surface_rect(g, br.X, br.Y, br.Width, br.Height, 5, t.border, t);
            draw_text_utf8(g, mi.size_badge, fMicro, br, t.text_secondary, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
        }
        hits.push_back({btn_model_rect, "btn_model", 0, ""});
        rx -= (totalMW + 6.0f);

        // Pool Slot routing pill (ONLY shown when >=1 Multi-Device Pool Slot is active!)
        {
            auto pslots = engine.list_pool_slots();
            std::vector<PoolSlot> ready_slots;
            for (const auto& sl : pslots) if (sl.status == "ready") ready_slots.push_back(sl);
            if (!ready_slots.empty()) {
                std::string slbl = "Slot: Main";
                bool using_pool = false;
                for (const auto& sl : ready_slots) {
                    if (sl.id == selected_chat_slot_id) {
                        slbl = sl.device_id + " :" + std::to_string(sl.port);
                        using_pool = true;
                        break;
                    }
                }
                if (!using_pool && !selected_chat_slot_id.empty()) selected_chat_slot_id.clear();
                slbl += " ▾";
                float slw = measure_text_width(g, slbl, fMicro) + 16.0f;
                RectF rSl(rx - slw, btnRowY + 4.0f, slw, 24.0f);
                fill_stroke_surface_rect(g, rSl.X, rSl.Y, rSl.Width, rSl.Height, 6,
                    using_pool ? t.bg_surface_active : t.bg_surface,
                    using_pool ? t.accent_green : t.border, t);
                draw_text_utf8(g, slbl, fMicro, rSl, using_pool ? t.accent_green : t.text_secondary,
                    Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter, true);
                hits.push_back({rSl, "cycle_chat_slot", 0, ""});
                rx -= (slw + 6.0f);
            }
        }

        // Model Loading / Error indicator right next to the Model Picker (visible online AND offline!)
        if (engine_loading.load()) {
            float lw = 74.0f;
            RectF rLoad(rx - lw, btnRowY + 5.0f, lw, 22.0f);
            fill_stroke_surface_rect(g, rLoad.X, rLoad.Y, rLoad.Width, rLoad.Height, 6, t.bg_surface_active, t.accent_amber, t);
            // Tiny spinner arc (animated when animations ON, static ring in Hyper Mode)
            Pen bgSp(Color(80, t.accent_amber.GetR(), t.accent_amber.GetG(), t.accent_amber.GetB()), 1.8f);
            Pen fgSp(t.accent_amber, 1.8f);
            g.DrawEllipse(&bgSp, rLoad.X + 7.0f, rLoad.Y + 6.0f, 10.0f, 10.0f);
            g.DrawArc(&fgSp, rLoad.X + 7.0f, rLoad.Y + 6.0f, 10.0f, 10.0f, is_hyper ? -90.0f : loading_angle, 130.0f);
            draw_text_utf8(g, "Loading", fMicro, RectF(rLoad.X + 20.0f, rLoad.Y, rLoad.Width - 22.0f, rLoad.Height),
                t.accent_amber, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentCenter);
            rx -= (lw + 6.0f);
        } else if (engine_error.load() && !settings.target_model.empty()) {
            float ew = 62.0f;
            RectF rErr(rx - ew, btnRowY + 5.0f, ew, 22.0f);
            fill_stroke_surface_rect(g, rErr.X, rErr.Y, rErr.Width, rErr.Height, 6, t.bg_surface_active, t.accent_red, t);
            draw_text_utf8(g, "! Retry", fMicro, rErr, t.accent_red, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
            hits.push_back({rErr, "retry_engine", 0, ""});
            rx -= (ew + 6.0f);
        }

        // Quick Computer Use mode switcher pill (ONLY shown when Computer Use is enabled!)
        if (settings.computer_use_enabled) {
            std::string culbl = short_cu_label(settings.computer_use_mode) + " ▾";
            float cuw = measure_text_width(g, culbl, fMicro) + 22.0f;
            btn_cu_rect = RectF(rx - cuw, btnRowY + 4.0f, cuw, 24.0f);
            bool cu_open = (popover == PopoverKind::ComputerUseMode);
            Color dotCol = (settings.computer_use_mode == "turbo") ? t.accent_amber
                : ((settings.computer_use_mode == "closed_turbo") ? t.accent_green : t.accent_blue);
            fill_stroke_surface_rect(g, btn_cu_rect.X, btn_cu_rect.Y, btn_cu_rect.Width, btn_cu_rect.Height, 6,
                (cu_open || is_hovered("btn_cu", 0)) ? t.bg_surface_active : t.bg_surface,
                cu_open ? t.accent_blue : t.border, t);
            SolidBrush cuDot(dotCol);
            g.FillEllipse(&cuDot, btn_cu_rect.X + 7.0f, btn_cu_rect.Y + 9.0f, 6.0f, 6.0f);
            draw_text_utf8(g, culbl, fMicro, RectF(btn_cu_rect.X + 16.0f, btn_cu_rect.Y, btn_cu_rect.Width - 19.0f, btn_cu_rect.Height),
                t.text_secondary, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentCenter, true);
            hits.push_back({btn_cu_rect, "btn_cu", 0, ""});
            rx -= (cuw + 6.0f);
        } else {
            btn_cu_rect = RectF(0, 0, 0, 0);
        }

            // Optional animated streaming pulse indicator (zero cost when OFF!)
            if (cur_streaming && settings.anim_sidebar_pulse) {
                float alpha_f = 0.35f + 0.65f * (0.5f + 0.5f * std::sin(pulse_phase));
                Color pc((BYTE)(alpha_f * 255.0f), t.accent_blue.GetR(), t.accent_blue.GetG(), t.accent_blue.GetB());
                SolidBrush pb(pc);
                g.FillEllipse(&pb, rx - 10.0f, btnRowY + 12.0f, 8.0f, 8.0f);
                pulse_dirty_rc = {(LONG)(rx - 14.0f), (LONG)(btnRowY + 8.0f), (LONG)(rx + 2.0f), (LONG)(btnRowY + 24.0f)};
                rx -= 14.0f;
            } else {
                pulse_dirty_rc = {0, 0, 0, 0};
            }

        // Context Ring button (Exact match to Screenshots 2 & 4!)
        btn_ctx_rect = RectF(rx - 26.0f, btnRowY + 3.0f, 26.0f, 26.0f);
        int used_tok = calc_context_tokens();
        int active_ctx = engine.current_active_ctx(paths, settings, hw);
        float frac = (float)used_tok / (float)std::max(1, active_ctx);
        draw_context_ring(g, btn_ctx_rect.X + 13.0f, btn_ctx_rect.Y + 13.0f, 8.5f, frac, t);
        hits.push_back({btn_ctx_rect, "btn_ctx", 0, ""});
        right_controls_left_x = btn_ctx_rect.X;

        // === 6. FLOATING POPOVERS (Smooth slide-in when anim_transitions ON; instant snap when OFF) ===
        float popSlide = settings.anim_transitions ? (1.0f - popover_anim) * (1.0f - popover_anim) * 12.0f : 0.0f;
        if (popover == PopoverKind::PlusMenu) {
            // Screenshot 3 & earlier Screenshot 2: Add files / System Message
            float pw = 186.0f, ph = 82.0f;
            float px = btn_plus_rect.X;
            float py = composer_rect.Y - ph - 8.0f + popSlide;
            if (py < 20) py = composer_rect.Y + composer_rect.Height + 8.0f - popSlide;
            fill_surface_rect(g, px, py, pw, ph, 10, t.bg_popover, t);
            stroke_surface_rect(g, px, py, pw, ph, 10, t.border_strong, t);
            RectF r1(px + 6, py + 6, pw - 12, 32), r2(px + 6, py + 42, pw - 12, 32);
            if (is_hovered("pm_files", 0)) fill_surface_rect(g, r1.X, r1.Y, r1.Width, r1.Height, 6, t.bg_surface_hover, t);
            if (is_hovered("pm_system", 0)) fill_surface_rect(g, r2.X, r2.Y, r2.Width, r2.Height, 6, t.bg_surface_hover, t);
            draw_icon(g, "clip", r1.X + 8, r1.Y + 8, 16, t.text_primary);
            draw_text_utf8(g, "Add files", fReg, RectF(r1.X + 32, r1.Y, r1.Width - 36, r1.Height), t.text_primary, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentCenter);
            draw_icon(g, "chat", r2.X + 8, r2.Y + 8, 16, t.text_primary);
            draw_text_utf8(g, "System Message", fReg, RectF(r2.X + 32, r2.Y, r2.Width - 36, r2.Height), t.text_primary, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentCenter);
            hits.push_back({r1, "pm_files", 0, ""});
            hits.push_back({r2, "pm_system", 0, ""});
        }
        else if (popover == PopoverKind::ReasoningEffort) {
            // Screenshot 1: Off / Low / Medium / High / Max + Hyper Context switch!
            float pw = 252.0f, ph = 232.0f;
            float px = std::min((float)W - pw - 16.0f, btn_reason_rect.X - 100.0f);
            float py = (is_empty_chat ? (composer_rect.Y + composer_rect.Height + 8.0f - popSlide) : (composer_rect.Y - ph - 8.0f + popSlide));
            fill_surface_rect(g, px, py, pw, ph, 12, t.bg_popover, t);
            stroke_surface_rect(g, px, py, pw, ph, 12, t.border_strong, t);
            struct ROpt { const char* val; const char* lbl; const char* sub; };
            static const ROpt ropts[] = {
                {"off",    "Off",    ""},
                {"low",    "Low",    "Max 512 tokens"},
                {"medium", "Medium", "Max 2,048 tokens"},
                {"high",   "High",   "Max 8,192 tokens"},
                {"max",    "Max",    "Unlimited"},
            };
            for (int k = 0; k < 5; ++k) {
                RectF rr(px + 8, py + 8 + k * 31.0f, pw - 16, 29);
                bool sel = (settings.reasoning_effort == ropts[k].val);
                if (sel) fill_surface_rect(g, rr.X, rr.Y, rr.Width, rr.Height, 6, t.bg_surface_active, t);
                if (sel) draw_text_utf8(g, "✓", fSmall, RectF(rr.X + 4, rr.Y, 16, rr.Height), t.text_primary, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
                draw_text_utf8(g, ropts[k].lbl, fBold, RectF(rr.X + 24, rr.Y, 72, rr.Height), t.text_primary, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentCenter);
                draw_text_utf8(g, ropts[k].sub, fSmall, RectF(rr.X + 94, rr.Y, rr.Width - 100, rr.Height), t.text_muted, Gdiplus::StringAlignmentFar, Gdiplus::StringAlignmentCenter);
                hits.push_back({rr, "set_reason", k, ropts[k].val});
            }
            // Divider + Hyper Context toggle switch
            Pen rdiv(t.border, 1.0f);
            float hcy = py + 168.0f;
            g.DrawLine(&rdiv, px + 10.0f, hcy, px + pw - 10.0f, hcy);
            RectF rHc(px + 8, hcy + 6.0f, pw - 16, 50.0f);
            if (is_hovered("toggle_hyper_ctx", 0)) fill_surface_rect(g, rHc.X, rHc.Y, rHc.Width, rHc.Height, 6, t.bg_surface_hover, t);
            draw_text_utf8(g, "Hyper Context", fBold, RectF(rHc.X + 8, rHc.Y + 5, rHc.Width - 54, 18),
                settings.hyper_context ? t.accent_blue : t.text_primary);
            draw_text_utf8(g, "Super-concise replies · saves ctx", fMicro, RectF(rHc.X + 8, rHc.Y + 25, rHc.Width - 54, 16), t.text_muted);
            draw_toggle_switch(g, rHc.X + rHc.Width - 44.0f, rHc.Y + 14.0f, settings.hyper_context, t);
            hits.push_back({rHc, "toggle_hyper_ctx", 0, ""});
        }
        else if (popover == PopoverKind::ContextInfo) {
            // Screenshots 2 & 4: Exact Context breakdown + Auto Context Window switch + Speeds + Compact!
            bool has_msgs = !conv.messages.empty();
            float pw = 310.0f, ph = has_msgs ? 310.0f : 212.0f;
            float px = std::max(mainX + 16.0f, std::min((float)W - pw - 16.0f, btn_ctx_rect.X - pw * 0.5f));
            float py = is_empty_chat ? (composer_rect.Y + composer_rect.Height + 10.0f - popSlide) : (composer_rect.Y - ph - 10.0f + popSlide);
            fill_surface_rect(g, px, py, pw, ph, 12, t.bg_popover, t);
            stroke_surface_rect(g, px, py, pw, ph, 12, t.border_strong, t);

            double usedK = used_tok / 1000.0;
            double maxK = active_ctx / 1000.0;
            double remK = std::max(0.0, maxK - usedK);
            double pct = std::min(100.0, (double)used_tok * 100.0 / (double)std::max(1, active_ctx));
            Color pctCol = pct >= 78.0 ? t.accent_amber : t.text_primary;

            char hdr[80], p1[32], p2[32], r1[64], r2[64];
            if (active_ctx < settings.ctx_size)
                std::snprintf(hdr, sizeof(hdr), "Context  ·  %.2fK / %.2fK (auto)", usedK, maxK);
            else
                std::snprintf(hdr, sizeof(hdr), "Context  ·  %.2fK / %.2fK", usedK, maxK);
            std::snprintf(p1, sizeof(p1), "%.0f%% used", pct);
            std::snprintf(p2, sizeof(p2), "%.2fK remaining", remK);
            std::snprintf(r1, sizeof(r1), "%.2fK   %.1f%%", usedK, pct);
            std::snprintf(r2, sizeof(r2), "%.2fK   %.1f%%", remK, 100.0 - pct);

            draw_text_utf8(g, hdr, fBold, RectF(px + 16, py + 14, pw - 32, 20), t.text_primary);
            draw_text_utf8(g, p1, fBold, RectF(px + 16, py + 42, 110, 18), pctCol);
            draw_text_utf8(g, p2, fSmall, RectF(px + 120, py + 42, pw - 136, 18), t.text_muted, Gdiplus::StringAlignmentFar);

            fill_round_rect(g, px + 16, py + 68, pw - 32, 7, 3.5f, t.bg_surface_active);
            if (pct > 0.5) fill_round_rect(g, px + 16, py + 68, std::max(7.0f, (float)((pw - 32) * pct / 100.0)), 7, 3.5f, t.accent_blue);

            fill_round_rect(g, px + 16, py + 92, 11, 11, 3, t.accent_blue);
            draw_text_utf8(g, "Messages", fSmall, RectF(px + 34, py + 89, 100, 18), t.text_secondary);
            draw_text_utf8(g, r1, fSmall, RectF(px + 140, py + 89, pw - 156, 18), t.text_primary, Gdiplus::StringAlignmentFar);

            stroke_round_rect(g, px + 16, py + 118, 11, 11, 3, t.border_strong);
            draw_text_utf8(g, "Free space", fSmall, RectF(px + 34, py + 115, 100, 18), t.text_secondary);
            draw_text_utf8(g, r2, fSmall, RectF(px + 140, py + 115, pw - 156, 18), t.text_primary, Gdiplus::StringAlignmentFar);

            // Auto Context Window Toggle Row
            Pen cp(t.border, 1.0f);
            g.DrawLine(&cp, px + 16, py + 144, px + pw - 16, py + 144);
            RectF rAutoCtx(px + 10, py + 150, pw - 20, 48);
            if (is_hovered("toggle_auto_ctx", 0)) fill_surface_rect(g, rAutoCtx.X, rAutoCtx.Y, rAutoCtx.Width, rAutoCtx.Height, 6, t.bg_surface_hover, t);
            draw_text_utf8(g, "Auto Context Window", fBold, RectF(rAutoCtx.X + 8, rAutoCtx.Y + 5, rAutoCtx.Width - 56, 18),
                settings.auto_ctx_window ? t.accent_blue : t.text_primary);
            char ac_sub[96];
            if (settings.auto_ctx_window)
                std::snprintf(ac_sub, sizeof(ac_sub), "VRAM guard ON (active %.0fK)", active_ctx / 1024.0);
            else
                std::snprintf(ac_sub, sizeof(ac_sub), "Manual full ctx (%.0fK configured)", settings.ctx_size / 1024.0);
            draw_text_utf8(g, ac_sub, fMicro, RectF(rAutoCtx.X + 8, rAutoCtx.Y + 25, rAutoCtx.Width - 56, 16), t.text_muted);
            draw_toggle_switch(g, rAutoCtx.X + rAutoCtx.Width - 44.0f, rAutoCtx.Y + 13.0f, settings.auto_ctx_window, t);
            hits.push_back({rAutoCtx, "toggle_auto_ctx", 0, ""});

            if (has_msgs) {
                g.DrawLine(&cp, px + 16, py + 202, px + pw - 16, py + 202);
                char sp1[48], sp2[48];
                std::snprintf(sp1, sizeof(sp1), "%.1f tk/s", conv.avg_prefill_tps);
                std::snprintf(sp2, sizeof(sp2), "%.1f tk/s", conv.avg_decode_tps);
                draw_text_utf8(g, "Average prefill speed", fSmall, RectF(px + 16, py + 210, 160, 18), t.text_secondary);
                draw_text_utf8(g, sp1, fBold, RectF(px + 180, py + 210, pw - 196, 18), t.text_primary, Gdiplus::StringAlignmentFar);
                draw_text_utf8(g, "Average decode speed", fSmall, RectF(px + 16, py + 232, 160, 18), t.text_secondary);
                draw_text_utf8(g, sp2, fBold, RectF(px + 180, py + 232, pw - 196, 18), t.text_primary, Gdiplus::StringAlignmentFar);

                RectF rComp(px + 16, py + 262, pw - 32, 34);
                fill_round_rect(g, rComp.X, rComp.Y, rComp.Width, rComp.Height, 8, t.bg_surface_active);
                stroke_round_rect(g, rComp.X, rComp.Y, rComp.Width, rComp.Height, 8, t.border);
                draw_text_utf8(g, "⇕  Compact conversation", fBold, rComp, t.text_primary, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
                hits.push_back({rComp, "compact_conv", 0, ""});
            }
        }
        else if (popover == PopoverKind::ComputerUseMode && settings.computer_use_enabled) {
            float pw = 266.0f, ph = 186.0f;
            float px = std::max(mainX + 16.0f, std::min((float)W - pw - 16.0f, btn_cu_rect.X - 40.0f));
            float py = is_empty_chat ? (composer_rect.Y + composer_rect.Height + 8.0f - popSlide) : (composer_rect.Y - ph - 8.0f + popSlide);
            fill_surface_rect(g, px, py, pw, ph, 12, t.bg_popover, t);
            stroke_surface_rect(g, px, py, pw, ph, 12, t.border_strong, t);
            draw_text_utf8(g, "Computer Use Access", fMicro, RectF(px + 12, py + 8, pw - 24, 16), t.text_muted);

            struct CuOpt { const char* val; const char* lbl; const char* sub; };
            static const CuOpt copts[] = {
                {"turbo",          "Turbo",          "Full PC access · auto-run"},
                {"request_review", "Request Review", "Full PC access · ask first"},
                {"closed_turbo",   "Closed Turbo",   "Workspace only · auto-run"},
                {"closed_request", "Closed Request", "Workspace only · ask first"},
            };
            for (int k = 0; k < 4; ++k) {
                RectF cr(px + 8, py + 28 + k * 38.0f, pw - 16, 34);
                bool sel = (settings.computer_use_mode == copts[k].val);
                if (sel) fill_surface_rect(g, cr.X, cr.Y, cr.Width, cr.Height, 6, t.bg_surface_active, t);
                else if (is_hovered("set_cu_mode", k)) fill_surface_rect(g, cr.X, cr.Y, cr.Width, cr.Height, 6, t.bg_surface_hover, t);
                if (sel) draw_text_utf8(g, "✓", fSmall, RectF(cr.X + 4, cr.Y, 16, cr.Height), t.accent_blue, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
                draw_text_utf8(g, copts[k].lbl, fBold, RectF(cr.X + 24, cr.Y + 2, cr.Width - 30, 16), t.text_primary);
                draw_text_utf8(g, copts[k].sub, fMicro, RectF(cr.X + 24, cr.Y + 18, cr.Width - 30, 14), t.text_muted);
                hits.push_back({cr, "set_cu_mode", k, copts[k].val});
            }
        }
        else if (popover == PopoverKind::ModelPicker) {
            // Smart Model Picker + Easy Model Installer button
            float pw = 340.0f;
            float ph = installed_models.empty() ? 116.0f : std::min(340.0f, 88.0f + (float)installed_models.size() * 46.0f);
            float px = std::max(mainX + 16.0f, std::min((float)W - pw - 16.0f, btn_model_rect.X - 100.0f));
            float py = is_empty_chat ? (composer_rect.Y + composer_rect.Height + 8.0f - popSlide) : (composer_rect.Y - ph - 8.0f + popSlide);
            fill_surface_rect(g, px, py, pw, ph, 12, t.bg_popover, t);
            stroke_surface_rect(g, px, py, pw, ph, 12, t.border_strong, t);

            draw_text_utf8(g, "Installed Models", fBold, RectF(px + 14, py + 10, pw - 28, 20), t.text_secondary);
            float my = py + 34.0f;
            if (installed_models.empty()) {
                draw_text_utf8(g, "No GGUF models installed yet. Download one below.", fSmall, RectF(px + 14, my + 4, pw - 28, 24), t.text_muted);
            }
            for (int k = 0; k < (int)installed_models.size() && my + 42 < py + ph - 44; ++k) {
                const auto& m = installed_models[k];
                bool sel = (m.filename == settings.target_model);
                RectF mr(px + 8, my, pw - 16, 40);
                fill_round_rect(g, mr.X, mr.Y, mr.Width, mr.Height, 8, sel ? t.bg_surface_active : t.bg_surface);
                if (sel) stroke_round_rect(g, mr.X, mr.Y, mr.Width, mr.Height, 8, t.accent_blue);

                std::string lbl = format_model_label(m, settings.model_name_format);
                if (settings.model_name_format == "short" && !m.size_badge.empty()) lbl += "  [" + m.size_badge + "]";
                draw_text_utf8(g, lbl, fBold, RectF(mr.X + 10, mr.Y + 4, mr.Width - 90, 18), t.text_primary, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentNear, true);

                char sub[96];
                const char* fit = m.fit_level == 0 ? "Fast Fit" : (m.fit_level == 1 ? "Tight Fit" : "CPU");
                std::string caps = settings.show_model_capabilities ? (std::string(m.has_reasoning ? " · Think" : "") + (m.has_vision ? " · Vision" : "")) : "";
                std::snprintf(sub, sizeof(sub), "%.0f MB · %s%s", m.size_mb, fit, caps.c_str());
                Color fc = m.fit_level == 0 ? t.accent_green : (m.fit_level == 1 ? t.accent_amber : t.accent_red);
                draw_text_utf8(g, sub, fSmall, RectF(mr.X + 10, mr.Y + 21, mr.Width - 20, 16), fc);
                if (sel) draw_text_utf8(g, "✓", fBold, RectF(mr.X + mr.Width - 26, mr.Y, 20, mr.Height), t.accent_blue, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);

                hits.push_back({mr, "pick_model", k, m.filename});
                my += 44.0f;
            }

            RectF rInst(px + 10, py + ph - 40, pw - 20, 32);
            fill_round_rect(g, rInst.X, rInst.Y, rInst.Width, rInst.Height, 8, t.accent_blue);
            draw_text_utf8(g, "+ Install / Download Models (HF)", fBold, rInst, Color(255, 255, 255, 255), Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
            hits.push_back({rInst, "open_installer", 0, ""});
        }
        else if (popover == PopoverKind::SkillAutocomplete) {
            if (!settings.skills_enabled) {
                float pw = 320.0f, ph = 64.0f;
                float px = composer_rect.X + 40.0f;
                float py = composer_rect.Y - ph - 8.0f;
                if (py < 20) py = composer_rect.Y + composer_rect.Height + 8.0f;
                fill_surface_rect(g, px, py, pw, ph, 10, t.bg_popover, t);
                stroke_surface_rect(g, px, py, pw, ph, 10, t.accent_amber, t);
                draw_text_utf8(g, "Skills are currently OFF in Settings", fBold, RectF(px + 12, py + 8, pw - 24, 18), t.accent_amber);
                RectF rEn(px + 12, py + 30, pw - 24, 24);
                fill_surface_rect(g, rEn.X, rEn.Y, rEn.Width, rEn.Height, 6, t.accent_blue, t);
                draw_text_utf8(g, "Click here to enable /skills", fSmall, rEn, Color(255, 255, 255, 255), Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
                hits.push_back({rEn, "enable_skills_quick", 0, ""});
            } else if (!skill_matches.empty()) {
                int show_n = std::min<int>(7, (int)skill_matches.size());
                float pw = 360.0f, ph = 30.0f + (float)show_n * 32.0f;
                float px = composer_rect.X + 40.0f;
                float py = composer_rect.Y - ph - 8.0f;
                if (py < 20) py = composer_rect.Y + composer_rect.Height + 8.0f;
                fill_surface_rect(g, px, py, pw, ph, 10, t.bg_popover, t);
                stroke_surface_rect(g, px, py, pw, ph, 10, t.accent_blue, t);
                draw_text_utf8(g, "On-Demand Skills  (Tab / Enter / Click)", fMicro, RectF(px + 10, py + 6, pw - 20, 16), t.text_muted);
                for (int k = 0; k < show_n; ++k) {
                    RectF sr(px + 6, py + 24 + k * 32.0f, pw - 12, 28);
                    bool sel = (k == skill_sel);
                    fill_surface_rect(g, sr.X, sr.Y, sr.Width, sr.Height, 6, sel ? t.bg_surface_active : t.bg_surface, t);
                    if (sel) stroke_surface_rect(g, sr.X, sr.Y, sr.Width, sr.Height, 6, t.accent_blue, t);
                    draw_text_utf8(g, "/" + skill_matches[k], fBold, RectF(sr.X + 8, sr.Y, 128, sr.Height),
                        sel ? t.accent_blue : t.text_primary, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentCenter, true);
                    if (k < (int)skill_descs.size() && !skill_descs[k].empty()) {
                        draw_text_utf8(g, skill_descs[k], fMicro, RectF(sr.X + 138, sr.Y, sr.Width - 144, sr.Height),
                            t.text_muted, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentCenter, true);
                    }
                    hits.push_back({sr, "pick_skill", k, skill_matches[k]});
                }
            }
        }
        else if (popover == PopoverKind::SearchModal) {
            // Exact 1:1 Match to Screenshot 5 (Search Modal Overlay)
            if (t.rich_surfaces) {
                BYTE alpha = (BYTE)(150.0f * (settings.anim_transitions ? popover_anim : 1.0f));
                SolidBrush dim(Color(alpha, 0, 0, 0));
                g.FillRectangle(&dim, 0, 0, W, H);
            }
            float mw = std::min(540.0f, (float)W - 80.0f);
            float mh = 280.0f;
            float mx = ((float)W - mw) * 0.5f;
            float my = std::max(80.0f, (float)H * 0.2f) - popSlide;
            fill_surface_rect(g, mx, my, mw, mh, 14, t.bg_popover, t);
            stroke_surface_rect(g, mx, my, mw, mh, 14, t.border_strong, t);

            RectF rX(mx + mw - 38, my + 12, 26, 26);
            draw_text_utf8(g, "×", fSub, rX, t.text_secondary, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
            hits.push_back({rX, "close_popover", 0, ""});

            Pen sp(t.border, 1.0f);
            g.DrawLine(&sp, mx, my + 52, mx + mw, my + 52);
            draw_text_utf8(g, "Recents", fSmall, RectF(mx + 18, my + 62, 120, 18), t.text_muted);

            std::string qlow = search_modal_query;
            std::transform(qlow.begin(), qlow.end(), qlow.begin(), [](unsigned char c) { return (char)std::tolower(c); });
            float ry = my + 86.0f;
            int shown = 0;
            for (int i = 0; i < (int)conversations.size() && shown < 4; ++i) {
                std::string tl = conversations[i].title;
                std::transform(tl.begin(), tl.end(), tl.begin(), [](unsigned char c) { return (char)std::tolower(c); });
                bool match = qlow.empty() || tl.find(qlow) != std::string::npos;
                if (!match) {
                    for (const auto& m : conversations[i].messages) {
                        std::string cl = m.content;
                        std::transform(cl.begin(), cl.end(), cl.begin(), [](unsigned char c) { return (char)std::tolower(c); });
                        if (cl.find(qlow) != std::string::npos) { match = true; break; }
                    }
                }
                if (!match) continue;
                RectF rr(mx + 10, ry, mw - 20, 34);
                bool sel = (shown == search_modal_sel);
                if (sel) fill_round_rect(g, rr.X, rr.Y, rr.Width, rr.Height, 8, t.bg_surface_active);
                draw_icon(g, "chat", rr.X + 10, rr.Y + 9, 16, t.text_secondary);
                draw_text_utf8(g, conversations[i].title, fSmall, RectF(rr.X + 34, rr.Y, rr.Width - 154, rr.Height),
                    t.text_primary, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentCenter, true);
                draw_text_utf8(g, relative_time_str(conversations[i].updated_at) + (sel ? "  ↵" : ""),
                    fSmall, RectF(rr.X + rr.Width - 124, rr.Y, 114, rr.Height), t.text_muted,
                    Gdiplus::StringAlignmentFar, Gdiplus::StringAlignmentCenter);
                hits.push_back({rr, "select_conv_id", i, conversations[i].id});
                ry += 38.0f;
                ++shown;
            }

            g.DrawLine(&sp, mx, my + mh - 36, mx + mw, my + mh - 36);
            draw_text_utf8(g, "Close [Esc]    Navigate [↑][↓]", fSmall, RectF(mx + 16, my + mh - 28, 250, 18), t.text_muted);
            draw_text_utf8(g, "Open [↵]", fSmall, RectF(mx + mw - 100, my + mh - 28, 84, 18), t.text_muted, Gdiplus::StringAlignmentFar);
        }
        else if (popover == PopoverKind::WorkspacePicker) {
            float pw = 320.0f;
            float ph = std::min(320.0f, 118.0f + (float)cached_worktrees.size() * 40.0f);
            float px = 12.0f;
            float py = std::max(40.0f, btn_ws_rect.Y - ph - 8.0f + popSlide);
            fill_stroke_surface_rect(g, px, py, pw, ph, 12, t.bg_popover, t.border_strong, t);
            draw_text_utf8(g, cached_is_git ? "Git Worktrees & Workspace" : "Workspace Folder", fBold, RectF(px + 14, py + 10, pw - 28, 18), t.text_secondary);
            float wy = py + 34.0f;
            for (int k = 0; k < (int)cached_worktrees.size() && wy + 36 < py + ph - 72; ++k) {
                const auto& wt = cached_worktrees[k];
                RectF wr(px + 8, wy, pw - 16, 34);
                fill_stroke_surface_rect(g, wr.X, wr.Y, wr.Width, wr.Height, 7,
                    wt.is_current ? t.bg_surface_active : t.bg_surface,
                    wt.is_current ? t.accent_blue : t.border, t);
                draw_icon(g, "branch", wr.X + 8, wr.Y + 10, 14, wt.is_current ? t.accent_blue : t.text_muted);
                draw_text_utf8(g, wt.branch + (wt.is_main ? " (main)" : ""), fBold, RectF(wr.X + 28, wr.Y + 3, wr.Width - 62, 16), t.text_primary, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentNear, true);
                draw_text_utf8(g, wt.path, fMicro, RectF(wr.X + 28, wr.Y + 18, wr.Width - 62, 13), t.text_muted, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentNear, true);
                hits.push_back({RectF(wr.X, wr.Y, wr.Width - 30, wr.Height), "ws_pick", k, wt.path});
                if (!wt.is_main && !wt.is_current) {
                    RectF rRm(wr.X + wr.Width - 26, wr.Y + 6, 22, 22);
                    draw_text_utf8(g, "×", fSmall, rRm, t.accent_red, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
                    hits.push_back({rRm, "ws_rm_wt", k, wt.path});
                }
                wy += 38.0f;
            }
            if (cached_is_git) {
                RectF rNewWt(px + 10, py + ph - 72, pw - 20, 28);
                fill_surface_rect(g, rNewWt.X, rNewWt.Y, rNewWt.Width, rNewWt.Height, 7, t.accent_blue, t);
                draw_text_utf8(g, "+ New Worktree Branch...", fSmall, rNewWt, Color(255, 255, 255, 255), Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
                hits.push_back({rNewWt, "ws_new_wt", 0, ""});
            }
            RectF rBr(px + 10, py + ph - 38, pw - 20, 28);
            fill_surface_rect(g, rBr.X, rBr.Y, rBr.Width, rBr.Height, 7, t.bg_surface_active, t);
            draw_text_utf8(g, "Browse Workspace Folder...", fSmall, rBr, t.text_primary, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
            hits.push_back({rBr, "ws_browse", 0, ""});
        }

        // Toast notification pill
        if (!toast_text.empty() && GetTickCount64() < toast_until) {
            float tw = std::min(420.0f, measure_text_width(g, toast_text, fSmall) + 28.0f);
            RectF tr((W - tw) * 0.5f, 16, tw, 30);
            fill_stroke_round_rect(g, tr.X, tr.Y, tr.Width, tr.Height, 15, t.bg_surface_active, t.accent_blue);
            draw_text_utf8(g, toast_text, fSmall, tr, t.text_primary, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
        }

        blit_dirty();
        layout_child_controls(W, H);
    }

    void handle_click(int mx, int my) {
        // Iterate reverse so popovers rendered last catch clicks first!
        for (int i = (int)hits.size() - 1; i >= 0; --i) {
            const auto& h = hits[i];
            if (!pt_in_rect(mx, my, h.rc)) continue;

            if (h.kind == "close_popover") { set_popover(PopoverKind::None); InvalidateRect(hwnd, nullptr, FALSE); return; }
            if (h.kind == "toggle_sidebar") { toggle_sidebar(); return; }
            if (h.kind == "nav_new") { start_new_chat(); return; }
            if (h.kind == "nav_vision") {
                popover = PopoverKind::None;
                active_view = (active_view == MainView::Vision) ? MainView::Chat : MainView::Vision;
                if (active_view == MainView::Vision) {
                    if (!vision_studio.edits_created) {
                        vision_studio.init_controls(hwnd, WM_HC_VISION_UPDATE, ui_font, paths, settings, hw);
                        vision_studio.on_before_generate = [this]() {
                            if (engine.is_managed()) {
                                engine.stop_all();
                                std::lock_guard<std::mutex> lk(state_mu);
                                engine_status = "Paused for Vision generation";
                                if (hwnd) PostMessageW(hwnd, WM_HC_ENGINE_STATUS, 0, 0);
                            }
                        };
                        vision_studio.on_toast = [this](const std::string& m) { show_toast(m); };
                    } else {
                        vision_studio.refresh_assets(paths, settings, hw);
                    }
                } else {
                    vision_studio.hide_edits();
                }
                InvalidateRect(hwnd, nullptr, FALSE);
                return;
            }
            if (h.kind == "nav_compare") {
                popover = PopoverKind::None;
                vision_studio.hide_edits();
                active_view = (active_view == MainView::Compare) ? MainView::Chat : MainView::Compare;
                if (active_view == MainView::Compare) {
                    refresh_models();
                    if (!compare_panel.controls_created) {
                        compare_panel.init_controls(hwnd, WM_HC_COMPARE_UPDATE, ui_font, installed_models, hw);
                        compare_panel.on_toast = [this](const std::string& m) { show_toast(m); };
                        compare_panel.on_copy = [this](const std::string& txt) { set_clipboard_utf8(hwnd, txt); };
                    }
                } else {
                    compare_panel.hide_edits();
                }
                InvalidateRect(hwnd, nullptr, FALSE);
                return;
            }
            if (h.kind == "cycle_running_job") {
                std::vector<std::string> rcids;
                {
                    std::lock_guard<std::mutex> lk(jobs_mu);
                    for (const auto& kv : active_jobs) if (kv.second && kv.second->running.load()) rcids.push_back(kv.first);
                }
                if (!rcids.empty()) {
                    std::string cur = active_conv().id;
                    std::string pick = rcids[0];
                    for (size_t k = 0; k < rcids.size(); ++k) {
                        if (rcids[k] == cur) { pick = rcids[(k + 1) % rcids.size()]; break; }
                    }
                    select_conversation_by_id(pick);
                } else if (compare_panel.running.load()) {
                    active_view = MainView::Compare;
                    vision_studio.hide_edits();
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
                return;
            }
            if (h.kind == "cycle_chat_slot") {
                auto pslots = engine.list_pool_slots();
                std::vector<std::string> opts = {""};
                for (const auto& sl : pslots) if (sl.status == "ready") opts.push_back(sl.id);
                size_t cur = 0;
                for (size_t k = 0; k < opts.size(); ++k) if (opts[k] == selected_chat_slot_id) { cur = k; break; }
                selected_chat_slot_id = opts[(cur + 1) % opts.size()];
                if (selected_chat_slot_id.empty()) show_toast("Chat routed to Main Engine");
                else {
                    PoolSlot ps;
                    if (engine.get_slot_info(selected_chat_slot_id, ps)) show_toast("Chat routed to " + ps.label);
                }
                InvalidateRect(hwnd, nullptr, FALSE);
                return;
            }
            if (h.kind == "nav_hyperweb") {
                popover = PopoverKind::None;
                if (!open_hyper_web_url(hwnd, paths, theme, "", "Hyper Web")) {
                    show_toast("WebView2 runtime not found.");
                }
                InvalidateRect(hwnd, nullptr, FALSE);
                return;
            }
            if (h.kind == "nav_settings") { open_settings(); return; }
            if (h.kind == "nav_search") {
                set_popover(PopoverKind::SearchModal);
                search_modal_query.clear();
                search_modal_sel = 0;
                SetWindowTextW(edit_search_modal, L"");
                InvalidateRect(hwnd, nullptr, FALSE);
                SetFocus(edit_search_modal);
                return;
            }
            if (h.kind == "select_conv" || h.kind == "select_conv_id") {
                select_conversation_by_id(h.extra);
                return;
            }
            if (h.kind == "del_conv" && h.idx >= 0 && h.idx < (int)conversations.size()) {
                std::string did = conversations[h.idx].id;
                queued_messages.erase(did);
                immediate_send_pending.erase(did);
                delete_conversation_file(paths, did);
                conversations.erase(conversations.begin() + h.idx);
                open_tab_ids.erase(std::remove(open_tab_ids.begin(), open_tab_ids.end(), did), open_tab_ids.end());
                if (conversations.empty()) start_new_chat();
                else if (active_conv_idx >= (int)conversations.size()) active_conv_idx = (int)conversations.size() - 1;
                InvalidateRect(hwnd, nullptr, FALSE);
                return;
            }
            if (h.kind == "btn_plus") {
                set_popover((popover == PopoverKind::PlusMenu) ? PopoverKind::None : PopoverKind::PlusMenu);
                InvalidateRect(hwnd, nullptr, FALSE); return;
            }
            if (h.kind == "btn_fmt") {
                format_bar_open = !format_bar_open;
                InvalidateRect(hwnd, nullptr, FALSE); return;
            }
            if (h.kind == "btn_mic") {
                if (transcribing_voice.load()) return;
                if (voice_recorder.is_recording()) {
                    fs::path wav = paths.voice_tmp_dir / L"mic_in.wav";
                    std::string err;
                    if (!voice_recorder.stop_and_save_wav(wav, settings, err)) {
                        show_toast("Mic error: " + err);
                        InvalidateRect(hwnd, nullptr, FALSE);
                        return;
                    }
                    transcribing_voice.store(true);
                    show_toast("Transcribing voice...");
                    InvalidateRect(hwnd, nullptr, FALSE);
                    auto p_cp = paths; auto s_cp = settings; HWND hw = hwnd;
                    std::thread([this, p_cp, s_cp, wav, hw]() {
                        std::string terr;
                        std::string text = transcribe_wav_whisper(p_cp, s_cp, wav, terr);
                        {
                            std::lock_guard<std::mutex> lk(voice_mu);
                            voice_transcribed_text = text;
                            voice_error_text = terr;
                        }
                        transcribing_voice.store(false);
                        PostMessageW(hw, WM_HC_VOICE_TRANSCRIBED, 0, 0);
                    }).detach();
                } else {
                    std::string w_exe = find_whisper_cli_exe(paths, settings);
                    auto inst_stt = scan_installed_whisper_models(paths);
                    if (w_exe.empty() || inst_stt.empty()) {
                        show_toast("Download Whisper engine & model in Settings -> Voice first.");
                        return;
                    }
                    std::string err;
                    if (!voice_recorder.start(err)) show_toast(err);
                    else show_toast("Listening... click mic stop when done.");
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
                return;
            }
            if (h.kind == "btn_ws") {
                refresh_workspace_git_info();
                set_popover((popover == PopoverKind::WorkspacePicker) ? PopoverKind::None : PopoverKind::WorkspacePicker);
                InvalidateRect(hwnd, nullptr, FALSE); return;
            }
            if (h.kind == "toggle_offline_quick") {
                settings.offline_mode = !settings.offline_mode;
                g_force_offline_mode.store(settings.offline_mode);
                refresh_offline_status_now();
                save_settings(paths, settings);
                show_toast(settings.offline_mode ? "Offline Mode ON" : "Offline Mode OFF");
                InvalidateRect(hwnd, nullptr, FALSE); return;
            }
            if (h.kind == "ws_pick" && !h.extra.empty()) {
                settings.workspace_dir = h.extra;
                save_settings(paths, settings);
                refresh_workspace_git_info();
                popover = PopoverKind::None;
                show_toast("Switched workspace: " + cached_git_branch);
                InvalidateRect(hwnd, nullptr, FALSE); return;
            }
            if (h.kind == "ws_rm_wt" && !h.extra.empty()) {
                std::string rerr;
                if (remove_git_worktree(settings.workspace_dir, h.extra, false, rerr)) {
                    refresh_workspace_git_info();
                    show_toast("Removed worktree.");
                } else {
                    show_toast("Remove failed: " + rerr);
                }
                InvalidateRect(hwnd, nullptr, FALSE); return;
            }
            if (h.kind == "ws_new_wt") {
                popover = PopoverKind::None;
                std::string br;
                if (run_text_prompt_modal(hwnd, theme, "New Git Worktree",
                    "Enter a branch name (existing or new) to create a sibling worktree workspace.",
                    "feat-" + make_id().substr(0, 4), "Create", br) && !br.empty()) {
                    std::string out_p, werr;
                    if (create_git_worktree(settings.workspace_dir, br, "", out_p, werr)) {
                        settings.workspace_dir = out_p;
                        save_settings(paths, settings);
                        refresh_workspace_git_info();
                        show_toast("Created & switched to worktree " + cached_git_branch);
                    } else {
                        show_toast("Worktree failed: " + werr);
                    }
                }
                InvalidateRect(hwnd, nullptr, FALSE); return;
            }
            if (h.kind == "ws_browse") {
                popover = PopoverKind::None;
                std::string d = pick_folder_dialog(hwnd, L"Select Workspace Folder");
                if (!d.empty()) {
                    settings.workspace_dir = d;
                    save_settings(paths, settings);
                    refresh_workspace_git_info();
                    show_toast("Workspace updated.");
                }
                InvalidateRect(hwnd, nullptr, FALSE); return;
            }
            if (h.kind == "toggle_code" && !h.extra.empty()) {
                auto it = expanded_code_blocks.find(h.extra);
                if (it != expanded_code_blocks.end()) expanded_code_blocks.erase(it);
                else expanded_code_blocks.insert(h.extra);
                // Do NOT auto-scroll! Keep scroll_y and target_scroll_y untouched.
                InvalidateRect(hwnd, nullptr, FALSE);
                return;
            }
            if (h.kind == "fmt_bold")    { wrap_composer_selection("**", "**", "bold text"); return; }
            if (h.kind == "fmt_ital")    { wrap_composer_selection("*", "*", "italic text"); return; }
            if (h.kind == "fmt_strike")  { wrap_composer_selection("~~", "~~", "strikethrough"); return; }
            if (h.kind == "fmt_code")    { wrap_composer_selection("`", "`", "code"); return; }
            if (h.kind == "fmt_fence")   { wrap_composer_selection("```\r\n", "\r\n```", "code"); return; }
            if (h.kind == "fmt_head")    { prefix_composer_line("## "); return; }
            if (h.kind == "fmt_list")    { prefix_composer_line("- "); return; }
            if (h.kind == "fmt_quote")   { prefix_composer_line("> "); return; }
            if (h.kind == "fmt_preview") { format_preview_on = !format_preview_on; InvalidateRect(hwnd, nullptr, FALSE); return; }
            if (h.kind == "open_swarm_chat" && h.idx >= 0 && !h.extra.empty()) {
                inspect_swarm_msg_id = h.extra;
                inspect_swarm_idx = h.idx;
                swarm_scroll_y = 0.0f;
                swarm_reason_expanded = true;
                set_popover(PopoverKind::None);
                SetFocus(hwnd);
                InvalidateRect(hwnd, nullptr, FALSE); return;
            }
            if (h.kind == "close_swarm_chat") {
                close_swarm_inspector();
                InvalidateRect(hwnd, nullptr, FALSE);
                if (edit_composer) SetFocus(edit_composer);
                return;
            }
            if (h.kind == "stop_generation") {
                if (is_active_conv_streaming()) cancel_active_generation();
                return;
            }
            if (h.kind == "toggle_swarm_reason") {
                swarm_reason_expanded = !swarm_reason_expanded;
                InvalidateRect(hwnd, nullptr, FALSE); return;
            }
            if (h.kind == "btn_ctx") {
                set_popover((popover == PopoverKind::ContextInfo) ? PopoverKind::None : PopoverKind::ContextInfo);
                InvalidateRect(hwnd, nullptr, FALSE); return;
            }
            if (h.kind == "toggle_auto_ctx") {
                settings.auto_ctx_window = !settings.auto_ctx_window;
                save_settings(paths, settings);
                if (!settings.target_model.empty() && !any_chat_job_running()) {
                    show_toast(settings.auto_ctx_window ? "Auto Context ON - reloading engine..." : "Auto Context OFF - reloading at full ctx...");
                    boot_engine_async(true);
                } else {
                    show_toast(settings.auto_ctx_window ? "Auto Context Window ON" : "Auto Context Window OFF");
                }
                InvalidateRect(hwnd, nullptr, FALSE); return;
            }
            if (h.kind == "btn_cu" && settings.computer_use_enabled) {
                set_popover((popover == PopoverKind::ComputerUseMode) ? PopoverKind::None : PopoverKind::ComputerUseMode);
                InvalidateRect(hwnd, nullptr, FALSE); return;
            }
            if (h.kind == "set_cu_mode" && !h.extra.empty()) {
                settings.computer_use_mode = h.extra;
                save_settings(paths, settings);
                popover = PopoverKind::None;
                show_toast("Computer Use: " + short_cu_label(settings.computer_use_mode));
                InvalidateRect(hwnd, nullptr, FALSE); return;
            }
            if (h.kind == "retry_engine") {
                boot_engine_async(true);
                return;
            }
            if (h.kind == "btn_model") {
                refresh_models();
                set_popover((popover == PopoverKind::ModelPicker) ? PopoverKind::None : PopoverKind::ModelPicker);
                InvalidateRect(hwnd, nullptr, FALSE); return;
            }
            if (h.kind == "btn_reason") {
                set_popover((popover == PopoverKind::ReasoningEffort) ? PopoverKind::None : PopoverKind::ReasoningEffort);
                InvalidateRect(hwnd, nullptr, FALSE); return;
            }
            if (h.kind == "btn_stop_explicit") { cancel_active_generation(); return; }
            if (h.kind == "btn_send") { submit_user_message(false); return; }
            if (h.kind == "q_cancel" || h.kind == "q_edit" || h.kind == "q_send_now") {
                std::string cid = active_conv().id;
                auto it = queued_messages.find(cid);
                if (it != queued_messages.end()) {
                    auto& ql = it->second;
                    auto pos = std::find_if(ql.begin(), ql.end(), [&](const QueuedMessage& q) { return q.id == h.extra; });
                    if (pos != ql.end()) {
                        QueuedMessage picked = std::move(*pos);
                        ql.erase(pos);
                        if (ql.empty()) queued_messages.erase(it);

                        if (h.kind == "q_cancel") {
                            show_toast("Removed queued message.");
                        } else if (h.kind == "q_edit") {
                            std::string cur = get_composer_text();
                            std::string next = cur.empty() ? picked.raw_text : (picked.raw_text + "\n" + cur);
                            SetWindowTextW(edit_composer, utf8_to_wide(lf_to_crlf(next)).c_str());
                            DWORD len = (DWORD)GetWindowTextLengthW(edit_composer);
                            SendMessageW(edit_composer, EM_SETSEL, len, len);
                            for (auto& a : picked.attachments) pending_attachments.push_back(std::move(a));
                            SetFocus(edit_composer);
                        } else if (h.kind == "q_send_now") {
                            if (is_conv_streaming(cid)) {
                                immediate_send_pending[cid] = std::move(picked);
                                cancel_conv_generation(cid);
                                show_toast("Interrupting current run to send now...");
                            } else {
                                submit_message_to_conv(cid, picked.raw_text, std::move(picked.attachments));
                            }
                        }
                    }
                }
                InvalidateRect(hwnd, nullptr, FALSE);
                return;
            }
            if (h.kind == "pm_files") {
                popover = PopoverKind::None;
                std::string fp = pick_open_file_dialog(hwnd);
                if (!fp.empty()) attach_file_from_path(fp);
                InvalidateRect(hwnd, nullptr, FALSE); return;
            }
            if (h.kind == "pm_system") {
                popover = PopoverKind::None;
                std::string res;
                if (run_text_prompt_modal(hwnd, theme, "System Message",
                    "Custom system prompt for this conversation (blank uses global default).",
                    active_conv().system_message, "Save", res)) {
                    active_conv().system_message = res;
                    if (!active_conv().messages.empty()) save_conversation(paths, active_conv());
                    show_toast("Conversation system message updated.");
                }
                InvalidateRect(hwnd, nullptr, FALSE); return;
            }
            if (h.kind == "set_reason") {
                settings.reasoning_effort = h.extra;
                save_settings(paths, settings);
                popover = PopoverKind::None;
                InvalidateRect(hwnd, nullptr, FALSE); return;
            }
            if (h.kind == "toggle_hyper_ctx") {
                settings.hyper_context = !settings.hyper_context;
                save_settings(paths, settings);
                show_toast(settings.hyper_context ? "Hyper Context ON (ultra-concise replies)" : "Hyper Context OFF");
                InvalidateRect(hwnd, nullptr, FALSE); return;
            }
            if (h.kind == "pick_model") {
                popover = PopoverKind::None;
                if (settings.target_model != h.extra) {
                    settings.target_model = h.extra;
                    save_settings(paths, settings);
                    boot_engine_async(true);
                }
                InvalidateRect(hwnd, nullptr, FALSE); return;
            }
            if (h.kind == "open_installer") { open_installer(); return; }
            if (h.kind == "compact_conv") { compact_active_conversation(); return; }
            if (h.kind == "pick_skill") {
                insert_selected_skill(h.extra);
                return;
            }
            if (h.kind == "enable_skills_quick") {
                settings.skills_enabled = true;
                save_settings(paths, settings);
                check_skill_autocomplete();
                show_toast("On-demand /skills enabled.");
                return;
            }
            if (h.kind == "rm_att" && h.idx >= 0 && h.idx < (int)pending_attachments.size()) {
                pending_attachments.erase(pending_attachments.begin() + h.idx);
                InvalidateRect(hwnd, nullptr, FALSE); return;
            }
            if (h.kind == "review_approve") { last_notified_review_sig.clear(); review_gate.resolve(true); InvalidateRect(hwnd, nullptr, FALSE); return; }
            if (h.kind == "review_deny")    { last_notified_review_sig.clear(); review_gate.resolve(false); InvalidateRect(hwnd, nullptr, FALSE); return; }
            if (h.kind == "copy_code") {
                set_clipboard_utf8(hwnd, h.extra);
                show_toast("Code copied to clipboard."); return;
            }
            if (h.kind == "save_code" || h.kind == "preview_code") {
                size_t sep = h.extra.find('\x1F');
                std::string lang = (sep != std::string::npos) ? h.extra.substr(0, sep) : "";
                std::string code = (sep != std::string::npos) ? h.extra.substr(sep + 1) : h.extra;
                std::string ext = lang_to_ext(lang, code);
                if (h.kind == "save_code") {
                    std::string dest = pick_save_file_dialog(hwnd, "code" + ext);
                    if (!dest.empty()) {
                        if (write_text_file(fs::path(utf8_to_wide(dest)), code))
                            show_toast("Saved " + fs::path(utf8_to_wide(dest)).filename().string());
                        else
                            show_toast("Failed to save file.");
                    }
                } else {
                    if (!open_hyper_web_code(hwnd, paths, theme, lang, code, ext)) {
                        if (ext == ".html" || ext == ".svg") {
                            fs::path p = paths.data_dir / "previews" / ("preview_" + make_id().substr(0, 6) + ext);
                            write_text_file(p, code);
                            ShellExecuteW(hwnd, L"open", p.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                            show_toast("Opened external preview (" + p.filename().string() + ")");
                        } else {
                            open_code_preview_window(hwnd, paths, theme, lang, code);
                        }
                    }
                }
                return;
            }
            if (h.kind == "toggle_reason" && h.idx >= 0 && h.idx < (int)active_conv().messages.size()) {
                auto& m = active_conv().messages[h.idx];
                m.reasoning_expanded = !m.reasoning_expanded;
                m.reasoning_user_override = true;
                InvalidateRect(hwnd, nullptr, FALSE); return;
            }
            if (h.idx >= 0 && h.idx < (int)active_conv().messages.size()) {
                auto& c = active_conv();
                if (h.kind == "msg_copy") {
                    set_clipboard_utf8(hwnd, c.messages[h.idx].content);
                    show_toast("Copied to clipboard."); return;
                }
                if (h.kind == "msg_speak") {
                    const auto& m = c.messages[h.idx];
                    if (tts_player.is_speaking_msg(m.id)) {
                        tts_player.stop();
                    } else {
                        HWND hw = hwnd;
                        tts_player.speak_async(m.id, m.content, paths, settings, [hw]() {
                            if (hw) PostMessageW(hw, WM_HC_TTS_STATE, 0, 0);
                        });
                    }
                    InvalidateRect(hwnd, nullptr, FALSE); return;
                }
                if (h.kind == "msg_export") {
                    auto p = export_conversation_md(paths, c);
                    show_toast("Exported " + p.filename().string()); return;
                }
                if (h.kind == "msg_fork") {
                    Conversation f = c;
                    f.id = make_id();
                    f.title = c.title + " (branch)";
                    f.messages.resize(h.idx + 1);
                    save_conversation(paths, f);
                    conversations.insert(conversations.begin(), std::move(f));
                    active_conv_idx = 0;
                    show_toast("Branched conversation.");
                    InvalidateRect(hwnd, nullptr, FALSE); return;
                }
                if (h.kind == "msg_del") {
                    c.messages.erase(c.messages.begin() + h.idx);
                    save_conversation(paths, c);
                    InvalidateRect(hwnd, nullptr, FALSE); return;
                }
                if (h.kind == "msg_edit") {
                    std::string out;
                    bool is_u = (c.messages[h.idx].role == "user");
                    if (run_text_prompt_modal(hwnd, theme, "Edit Message",
                        is_u ? "Edit your prompt and click Save & Resend." : "Edit assistant reply.",
                        c.messages[h.idx].content, is_u ? "Save & Resend" : "Save", out)) {
                        c.messages[h.idx].content = out;
                        if (is_u) {
                            c.messages.resize(h.idx + 1);
                            save_conversation(paths, c);
                            start_assistant_generation();
                        } else {
                            save_conversation(paths, c);
                        }
                    }
                    InvalidateRect(hwnd, nullptr, FALSE); return;
                }
                if (h.kind == "msg_regen") {
                    c.messages.resize(h.idx);
                    save_conversation(paths, c);
                    start_assistant_generation(); return;
                }
                if (h.kind == "msg_cont") {
                    ChatMessage cm; cm.id = make_id(); cm.role = "user";
                    cm.content = "Continue seamlessly from where you left off."; cm.timestamp = now_unix();
                    c.messages.push_back(std::move(cm));
                    save_conversation(paths, c);
                    start_assistant_generation(); return;
                }
            }
        }
        if (popover != PopoverKind::None) {
            popover = PopoverKind::None;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        if (active_view == MainView::Vision) {
            vision_studio.handle_click(mx, my, settings, paths, hw, theme);
        } else if (active_view == MainView::Compare) {
            if (compare_panel.handle_click(mx, my, engine, paths, settings, hw, installed_models)) {
                InvalidateRect(hwnd, nullptr, FALSE);
            }
        }
    }
};

static HyperChatApp* g_app = nullptr;

inline LRESULT CALLBACK ComposerEditSubclass(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (g_app) {
        if (msg == WM_KEYDOWN) {
            bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
            if (g_app->popover == PopoverKind::SkillAutocomplete && g_app->settings.skills_enabled && !g_app->skill_matches.empty()) {
                int max_n = std::min<int>(7, (int)g_app->skill_matches.size());
                if (wp == VK_DOWN) {
                    g_app->skill_sel = (g_app->skill_sel + 1) % max_n;
                    InvalidateRect(g_app->hwnd, nullptr, FALSE);
                    return 0;
                }
                if (wp == VK_UP) {
                    g_app->skill_sel = (g_app->skill_sel + max_n - 1) % max_n;
                    InvalidateRect(g_app->hwnd, nullptr, FALSE);
                    return 0;
                }
                if (wp == VK_TAB) {
                    int idx = std::max(0, std::min(max_n - 1, g_app->skill_sel));
                    g_app->insert_selected_skill(g_app->skill_matches[idx]);
                    return 0;
                }
            }
            if (wp == VK_RETURN) {
                if (g_app->popover == PopoverKind::SkillAutocomplete && g_app->settings.skills_enabled && !g_app->skill_matches.empty()) {
                    int idx = std::max(0, std::min((int)g_app->skill_matches.size() - 1, g_app->skill_sel));
                    g_app->insert_selected_skill(g_app->skill_matches[idx]);
                    g_app->swallow_enter_char = true;
                    return 0;
                }
                if ((g_app->settings.send_on_enter && !shift) || (!g_app->settings.send_on_enter && ctrl)) {
                    g_app->swallow_enter_char = true;
                    g_app->submit_user_message(true);
                    return 0;
                }
                // Explicit clean newline on Shift+Enter (or Enter when send_on_enter is OFF)
                g_app->swallow_enter_char = true;
                SendMessageW(hwnd, EM_REPLACESEL, TRUE, (LPARAM)L"\r\n");
                InvalidateRect(g_app->hwnd, nullptr, FALSE);
                return 0;
            }
            if (wp == VK_ESCAPE) {
                if (g_app->popover != PopoverKind::None) { g_app->popover = PopoverKind::None; InvalidateRect(g_app->hwnd, nullptr, FALSE); return 0; }
                if (g_app->is_active_conv_streaming()) { g_app->cancel_active_generation(); return 0; }
            }
            if (ctrl && wp == 'N') { g_app->start_new_chat(); return 0; }
            if (ctrl && shift && wp == 'B') { g_app->toggle_sidebar(); return 0; }
            if (ctrl && wp == VK_OEM_5) { g_app->toggle_sidebar(); return 0; } // Ctrl+\ toggles sidebar
            if (ctrl && !shift && wp == 'B') { g_app->wrap_composer_selection("**", "**", "bold"); return 0; }
            if (ctrl && !shift && wp == 'I') { g_app->wrap_composer_selection("*", "*", "italic"); return 0; }
            if (ctrl && !shift && wp == 'E') { g_app->wrap_composer_selection("`", "`", "code"); return 0; }
            if (ctrl && shift && wp == 'X')  { g_app->wrap_composer_selection("~~", "~~", "strike"); return 0; }
            if (ctrl && shift && wp == 'K')  { g_app->wrap_composer_selection("```\r\n", "\r\n```", "code"); return 0; }
            if (ctrl && !shift && wp == 'K') {
                g_app->set_popover(PopoverKind::SearchModal);
                g_app->search_modal_query.clear(); g_app->search_modal_sel = 0;
                SetWindowTextW(g_app->edit_search_modal, L"");
                InvalidateRect(g_app->hwnd, nullptr, FALSE);
                SetFocus(g_app->edit_search_modal);
                return 0;
            }
            if (ctrl && wp == VK_OEM_COMMA) { g_app->open_settings(); return 0; }
        }
        if (msg == WM_PAINT) {
            LRESULT r = CallWindowProcW(g_app->orig_composer_proc, hwnd, msg, wp, lp);
            if (GetWindowTextLengthW(hwnd) == 0) {
                HDC hdc = GetDC(hwnd);
                if (hdc) {
                    RECT rc; GetClientRect(hwnd, &rc);
                    SetBkMode(hdc, TRANSPARENT);
                    SetTextColor(hdc, g_app->theme.is_dark ? RGB(128, 128, 128) : RGB(130, 130, 135));
                    HGDIOBJ old = SelectObject(hdc, g_app->ui_font);
                    DrawTextW(hdc, L"Type a message...", -1, &rc, DT_LEFT | DT_TOP | DT_NOPREFIX);
                    SelectObject(hdc, old);
                    ReleaseDC(hwnd, hdc);
                }
            }
            return r;
        }
        if (msg == WM_CHAR) {
            if ((wp == VK_RETURN || wp == '\n') && g_app->swallow_enter_char) {
                g_app->swallow_enter_char = false;
                return 0;
            }
            bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            if (ctrl && (wp == 2 /*Ctrl+B*/ || wp == 5 /*Ctrl+E*/ || wp == 9 /*Ctrl+I*/ || wp == 11 /*Ctrl+K*/ || wp == 14 /*Ctrl+N*/)) {
                return 0;
            }
        }
        if (msg == WM_KEYUP || msg == WM_CHAR) {
            LRESULT r = CallWindowProcW(g_app->orig_composer_proc, hwnd, msg, wp, lp);
            int lc = std::max(1, std::min(8, (int)SendMessageW(hwnd, EM_GETLINECOUNT, 0, 0)));
            if (lc != g_app->last_composer_lines || (g_app->format_bar_open && g_app->format_preview_on)) {
                InvalidateRect(g_app->hwnd, nullptr, FALSE);
            }
            g_app->check_skill_autocomplete();
            return r;
        }
    }
    return CallWindowProcW(g_app->orig_composer_proc, hwnd, msg, wp, lp);
}

inline LRESULT CALLBACK SearchEditSubclass(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (g_app && msg == WM_KEYDOWN) {
        if (wp == VK_ESCAPE) {
            g_app->popover = PopoverKind::None;
            InvalidateRect(g_app->hwnd, nullptr, FALSE);
            SetFocus(g_app->edit_composer);
            return 0;
        }
        if (wp == VK_DOWN) { g_app->search_modal_sel = std::min(3, g_app->search_modal_sel + 1); InvalidateRect(g_app->hwnd, nullptr, FALSE); return 0; }
        if (wp == VK_UP)   { g_app->search_modal_sel = std::max(0, g_app->search_modal_sel - 1); InvalidateRect(g_app->hwnd, nullptr, FALSE); return 0; }
        if (wp == VK_RETURN) {
            int seen = 0;
            std::string q = g_app->search_modal_query;
            std::transform(q.begin(), q.end(), q.begin(), [](unsigned char c) { return (char)std::tolower(c); });
            for (const auto& c : g_app->conversations) {
                std::string tl = c.title;
                std::transform(tl.begin(), tl.end(), tl.begin(), [](unsigned char c) { return (char)std::tolower(c); });
                if (q.empty() || tl.find(q) != std::string::npos) {
                    if (seen == g_app->search_modal_sel) { g_app->select_conversation_by_id(c.id); return 0; }
                    ++seen;
                }
            }
            return 0;
        }
    }
    return CallWindowProcW(g_app->orig_search_proc, hwnd, msg, wp, lp);
}

inline LRESULT CALLBACK MainWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE: {
        g_app->hwnd = hwnd;
        apply_dark_titlebar(hwnd, g_app->theme.is_dark);
        DragAcceptFiles(hwnd, TRUE);
        g_app->edit_brush = CreateSolidBrush(g_app->theme.win_bg_edit);
        g_app->recreate_ui_font();

        g_app->edit_composer = CreateWindowExW(0, L"EDIT", L"",
            WS_CHILD | WS_VISIBLE | ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN | WS_VSCROLL,
            0, 0, 300, 26, hwnd, (HMENU)1001, GetModuleHandleW(nullptr), nullptr);
        SendMessageW(g_app->edit_composer, WM_SETFONT, (WPARAM)g_app->ui_font, TRUE);
        g_app->orig_composer_proc = (WNDPROC)SetWindowLongPtrW(g_app->edit_composer, GWLP_WNDPROC, (LONG_PTR)ComposerEditSubclass);

        g_app->edit_search_modal = CreateWindowExW(0, L"EDIT", L"",
            WS_CHILD | ES_AUTOHSCROLL,
            0, 0, 300, 24, hwnd, (HMENU)1002, GetModuleHandleW(nullptr), nullptr);
        SendMessageW(g_app->edit_search_modal, WM_SETFONT, (WPARAM)g_app->ui_font, TRUE);
        SendMessageW(g_app->edit_search_modal, 0x1501, TRUE, (LPARAM)L"Search");
        g_app->orig_search_proc = (WNDPROC)SetWindowLongPtrW(g_app->edit_search_modal, GWLP_WNDPROC, (LONG_PTR)SearchEditSubclass);

        SetFocus(g_app->edit_composer);
        SetTimer(hwnd, HyperChatApp::TIMER_IDLE_REAP, 30000, nullptr);
        if (g_app->settings.is_hyper_mode()) trim_app_memory();
        if (wcsstr(GetCommandLineW(), L"--no-autostart") == nullptr) {
            g_app->boot_engine_async(false);
        } else {
            g_app->engine_status = "Ready (no-autostart mode)";
        }
        return 0;
    }
    case WM_CTLCOLOREDIT:
        if (g_app) {
            SetTextColor((HDC)wp, g_app->theme.win_fg_edit);
            SetBkColor((HDC)wp, g_app->theme.win_bg_edit);
            return (LRESULT)g_app->edit_brush;
        }
        break;
    case WM_COMMAND:
        if (g_app && LOWORD(wp) == 1001 && HIWORD(wp) == EN_CHANGE) {
            int lc = std::max(1, std::min(8, (int)SendMessageW(g_app->edit_composer, EM_GETLINECOUNT, 0, 0)));
            if (lc != g_app->last_composer_lines || (g_app->format_bar_open && g_app->format_preview_on) || g_app->is_active_conv_streaming()) InvalidateRect(hwnd, nullptr, FALSE);
        }
        if (g_app && LOWORD(wp) == 1002 && HIWORD(wp) == EN_CHANGE) {
            wchar_t b[256] = {};
            GetWindowTextW(g_app->edit_search_modal, b, 256);
            g_app->search_modal_query = wide_to_utf8(b);
            g_app->search_modal_sel = 0;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_DROPFILES: {
        HDROP hDrop = (HDROP)wp;
        UINT cnt = DragQueryFileW(hDrop, 0xFFFFFFFF, nullptr, 0);
        for (UINT i = 0; i < cnt; ++i) {
            wchar_t fp[MAX_PATH] = {};
            if (DragQueryFileW(hDrop, i, fp, MAX_PATH)) g_app->attach_file_from_path(wide_to_utf8(fp));
        }
        DragFinish(hDrop);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_TIMER:
        if (g_app && wp == HyperChatApp::TIMER_ANIM) {
            g_app->on_anim_tick();
            return 0;
        }
        if (g_app && wp == HyperChatApp::TIMER_IDLE_REAP) {
            if (!g_app->any_chat_job_running()) g_app->engine.reap_idle_worker(120);
            return 0;
        }
        break;
    case WM_MOUSEMOVE: {
        if (!g_app || !g_app->settings.anim_hover) return 0; // ZERO CPU overhead in Hyper Mode!
        if (!g_app->tracking_mouse_leave) {
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&tme);
            g_app->tracking_mouse_leave = true;
        }
        int mx = (short)LOWORD(lp), my = (short)HIWORD(lp);
        std::string nkind;
        int nidx = -1;
        for (int i = (int)g_app->hits.size() - 1; i >= 0; --i) {
            if (pt_in_rect(mx, my, g_app->hits[i].rc)) {
                nkind = g_app->hits[i].kind;
                nidx = g_app->hits[i].idx;
                break;
            }
        }
        if (nkind != g_app->hover_kind || nidx != g_app->hover_idx) {
            g_app->hover_kind = nkind;
            g_app->hover_idx = nidx;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        if (g_app) {
            g_app->tracking_mouse_leave = false;
            if (!g_app->hover_kind.empty()) {
                g_app->hover_kind.clear();
                g_app->hover_idx = -1;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
        }
        return 0;
    case WM_SETCURSOR:
        if (g_app && g_app->settings.anim_hover && LOWORD(lp) == HTCLIENT && !g_app->hover_kind.empty()) {
            SetCursor(LoadCursorW(nullptr, IDC_HAND));
            return TRUE;
        }
        break;
    case WM_KEYDOWN:
        if (g_app && wp == VK_ESCAPE) {
            if (g_app->active_view == MainView::Compare && g_app->compare_panel.has_open_dropdown()) {
                g_app->compare_panel.close_dropdown();
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            if (g_app->is_inspecting_swarm()) {
                g_app->close_swarm_inspector();
                InvalidateRect(hwnd, nullptr, FALSE);
                if (g_app->edit_composer) SetFocus(g_app->edit_composer);
                return 0;
            }
            if (g_app->is_active_conv_streaming()) {
                g_app->cancel_active_generation();
                return 0;
            }
        }
        break;
    case WM_MOUSEWHEEL: {
        if (g_app) {
            int delta = GET_WHEEL_DELTA_WPARAM(wp);
            if (g_app->active_view == MainView::Vision) {
                POINT pt{(short)LOWORD(lp), (short)HIWORD(lp)};
                ScreenToClient(hwnd, &pt);
                float sbW = g_app->sidebar_visible ? 236.0f : 0.0f;
                g_app->vision_studio.handle_wheel(pt.x, pt.y, delta, sbW);
                return 0;
            }
            if (g_app->active_view == MainView::Compare) {
                POINT pt{(short)LOWORD(lp), (short)HIWORD(lp)};
                ScreenToClient(hwnd, &pt);
                if (g_app->compare_panel.handle_wheel(pt.x, pt.y, delta)) {
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
                return 0;
            }
            if (g_app->is_inspecting_swarm()) {
                float step = ((float)delta / 120.0f) * 96.0f;
                g_app->swarm_scroll_y = std::clamp(g_app->swarm_scroll_y - step, 0.0f, g_app->swarm_max_scroll_y);
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            float step = ((float)delta / 120.0f) * 96.0f;
            g_app->target_scroll_y = std::max(0.0f, std::min(g_app->max_scroll_y, g_app->target_scroll_y - step));
            if (g_app->settings.anim_smooth_scroll) {
                g_app->ensure_anim_timer();
            } else {
                g_app->scroll_y = g_app->target_scroll_y;
            }
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    case WM_LBUTTONDOWN:
        if (g_app) g_app->handle_click((short)LOWORD(lp), (short)HIWORD(lp));
        return 0;
    case WM_GETMINMAXINFO: {
        auto* mmi = reinterpret_cast<MINMAXINFO*>(lp);
        mmi->ptMinTrackSize.x = 680;
        mmi->ptMinTrackSize.y = 480;
        return 0;
    }
    case WM_SIZE:
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_ERASEBKGND:
        return 1; // Double-buffered GDI -> zero flicker!
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc; GetClientRect(hwnd, &rc);
        if (g_app) g_app->paint(hdc, rc.right, rc.bottom, ps.rcPaint);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_HC_STREAM_UPDATE:
        if (g_app && !g_app->settings.disable_auto_scroll) g_app->scroll_to_bottom();
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_HC_REVIEW_PROMPT:
        if (g_app) {
            if (!g_app->settings.disable_auto_scroll) g_app->scroll_to_bottom();
            g_app->maybe_notify_pending_review();
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_HC_STREAM_DONE:
        if (g_app) {
            bool was_cancelled = (wp != 0);
            std::vector<HyperChatApp::FinishedJobEvent> evs;
            {
                std::lock_guard<std::mutex> lk(g_app->state_mu);
                evs.swap(g_app->finished_job_events);
            }
            if (evs.empty()) evs.push_back({g_app->active_conv().id, was_cancelled, "", ""});

            bool dispatched_next = false;
            for (const auto& ev : evs) {
                const std::string& fcid = ev.conv_id;
                bool fcancel = ev.cancelled;
                bool dispatched_this = false;
                // 1. User clicked "Send now" on a queued message while streaming -> send immediately!
                auto im_it = g_app->immediate_send_pending.find(fcid);
                if (im_it != g_app->immediate_send_pending.end()) {
                    HyperChatApp::QueuedMessage qm = std::move(im_it->second);
                    g_app->immediate_send_pending.erase(im_it);
                    g_app->submit_message_to_conv(fcid, qm.raw_text, std::move(qm.attachments));
                    dispatched_this = true;
                    dispatched_next = true;
                } else if (!fcancel) {
                    // 2. Normal completion -> auto-send next queued message for that conversation!
                    auto qit = g_app->queued_messages.find(fcid);
                    if (qit != g_app->queued_messages.end() && !qit->second.empty()) {
                        HyperChatApp::QueuedMessage qm = std::move(qit->second.front());
                        qit->second.erase(qit->second.begin());
                        if (qit->second.empty()) g_app->queued_messages.erase(qit);
                        g_app->submit_message_to_conv(fcid, qm.raw_text, std::move(qm.attachments));
                        dispatched_this = true;
                        dispatched_next = true;
                    }
                }

                // Notify only for lead agent finishes when user is NOT focused on this chat
                if (!fcancel && !dispatched_this && g_app->settings.notify_on_finish && !g_app->is_watching_chat(fcid)) {
                    std::string nt = ev.notify_title.empty() ? "Hyper Chat - Agent Finished" : ev.notify_title;
                    std::string nb = ev.notify_body.empty() ? "Response finished." : ev.notify_body;
                    g_app->send_windows_notification(nt, nb, false);
                }
            }
            if (g_app->settings.voice_tts_enabled && !was_cancelled && !dispatched_next) {
                auto& cv = g_app->active_conv();
                if (!cv.messages.empty() && cv.messages.back().role == "assistant") {
                    const auto& lm = cv.messages.back();
                    HWND hw = hwnd;
                    g_app->tts_player.speak_async(lm.id, lm.content, g_app->paths, g_app->settings, [hw]() {
                        if (hw) PostMessageW(hw, WM_HC_TTS_STATE, 0, 0);
                    });
                }
            }
            if (was_cancelled && !dispatched_next && !g_app->any_chat_job_running() && g_app->engine.needs_lead_restore(g_app->settings)) {
                g_app->boot_engine_async(true);
            }
            if (g_app->settings.is_hyper_mode()) trim_app_memory();
            g_app->ensure_anim_timer();
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_HC_VOICE_TRANSCRIBED:
        if (g_app) {
            std::string txt, err;
            {
                std::lock_guard<std::mutex> lk(g_app->voice_mu);
                txt = g_app->voice_transcribed_text;
                err = g_app->voice_error_text;
            }
            if (!txt.empty()) {
                std::string cur = g_app->get_composer_text();
                std::string next = cur.empty() ? txt : (cur + " " + txt);
                SetWindowTextW(g_app->edit_composer, utf8_to_wide(lf_to_crlf(next)).c_str());
                DWORD len = (DWORD)GetWindowTextLengthW(g_app->edit_composer);
                SendMessageW(g_app->edit_composer, EM_SETSEL, len, len);
                if (g_app->settings.voice_auto_send) g_app->submit_user_message();
                else g_app->show_toast("Voice transcribed.");
            } else {
                g_app->show_toast(err.empty() ? "No speech detected." : err);
            }
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_HC_TTS_STATE:
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_HC_ENGINE_STATUS:
        if (g_app) g_app->ensure_anim_timer();
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_HC_TITLE_READY:
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_HC_COMPACT_DONE:
        if (g_app) g_app->show_toast(wp ? "Conversation compacted." : "Compact failed.");
        return 0;
    case WM_HC_VISION_UPDATE:
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_HC_COMPARE_UPDATE:
        if (g_app) {
            if (wp == 2 && g_app->active_view == MainView::Compare) {
                g_app->compare_panel.start_compare(g_app->engine, g_app->paths, g_app->settings, g_app->hw, g_app->installed_models);
            }
            bool now_run = g_app->compare_panel.running.load();
            bool watching_compare = g_app->is_main_window_focused() && g_app->active_view == MainView::Compare;
            if (g_app->last_compare_running && !now_run && !g_app->compare_panel.cancel_flag.load() && g_app->settings.notify_on_finish && !watching_compare) {
                g_app->send_windows_notification("Hyper Chat - Compare Finished", "All Compare columns finished generating.", false);
            }
            g_app->last_compare_running = now_run;
            g_app->ensure_anim_timer();
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_HC_TRAY_NOTIFY:
        if (lp == NIN_BALLOONUSERCLICK || lp == WM_LBUTTONUP || lp == WM_LBUTTONDBLCLK) {
            if (IsIconic(hwnd)) ShowWindow(hwnd, SW_RESTORE);
            SetForegroundWindow(hwnd);
        }
        return 0;
    case WM_DESTROY:
        KillTimer(hwnd, HyperChatApp::TIMER_IDLE_REAP);
        if (g_app) {
            g_app->cleanup_tray_icon();
            g_app->cancel_all_generations();
            g_app->voice_recorder.abort();
            g_app->tts_player.stop();
            g_app->vision_studio.shutdown();
            g_app->engine.stop_all();
            if (g_app->back_bmp) DeleteObject(g_app->back_bmp);
            if (g_app->back_dc) DeleteDC(g_app->back_dc);
            if (g_app->edit_brush) DeleteObject(g_app->edit_brush);
            if (g_app->ui_font) DeleteObject(g_app->ui_font);
        }
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace hc

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR, int nCmdShow) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    Gdiplus::GdiplusStartupInput gsi;
    ULONG_PTR gdiToken = 0;
    Gdiplus::GdiplusStartup(&gdiToken, &gsi, nullptr);

    hc::HyperChatApp app;
    hc::g_app = &app;
    app.init_state();

    WNDCLASSW wc{};
    wc.lpfnWndProc = hc::MainWndProc;
    wc.hInstance = hInst;
    wc.lpszClassName = L"HyperChatMainWindow";
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    RegisterClassW(&wc);

    HWND hwnd = CreateWindowExW(
        0, L"HyperChatMainWindow", L"Hyper Chat",
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        CW_USEDEFAULT, CW_USEDEFAULT, 1240, 780,
        nullptr, nullptr, hInst, nullptr);

    ShowWindow(hwnd, nCmdShow);
    UpdateWindow(hwnd);

    // Pure blocking GetMessageW loop -> 0.00% CPU when idle!
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    app.gf_hero.reset(); app.gf_sub.reset(); app.gf_bold.reset();
    app.gf_reg.reset(); app.gf_small.reset(); app.gf_micro.reset(); app.gf_code.reset();
    hc::clear_md_font_cache();
    hc::clear_ui_theme_caches();
    Gdiplus::GdiplusShutdown(gdiToken);
    CoUninitialize();
    return 0;
}
