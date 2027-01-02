#pragma once
#define NOMINMAX
#include <windows.h>

#include "engine_manager.hpp"
#include "git_worktree.hpp"
#include "mcp_client.hpp"
#include "model_installer.hpp"
#include "skill_installer.hpp"
#include "storage.hpp"
#include "ui_theme.hpp"
#include "voice_engine.hpp"

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace hc {

static constexpr UINT WM_SETTINGS_REFRESH = WM_APP + 72;

struct SettingsAsyncState {
    std::atomic<bool> alive{true};
    std::atomic<bool> cancel_dl{false};
    std::atomic<bool> voice_busy{false};
    std::atomic<bool> mcp_busy{false};
    std::mutex mu;
    std::string voice_status;
    double voice_progress = 0.0;
    std::string voice_active_id;
    std::string mcp_status;
    std::string whisper_exe_ready;
    std::string piper_exe_ready;
    std::string stt_model_ready;
    std::string tts_model_ready;
};

struct SettingsDialogState {
    HWND hwnd = nullptr;
    HWND edit_search = nullptr;
    HWND edit_sysmsg = nullptr;
    HWND edit_title_prompt = nullptr;
    HWND edit_pdf_dpi = nullptr;
    HWND edit_ws_dir = nullptr;
    HWND edit_allowed = nullptr;
    HWND edit_mcp_url = nullptr;
    HWND edit_mcp_name = nullptr;
    HWND edit_dev_temp = nullptr;
    HWND edit_dev_maxtok = nullptr;
    HWND edit_dev_ctx = nullptr;
    HWND edit_dev_port = nullptr;
    HWND edit_dev_extra = nullptr;
    HWND edit_dev_pres = nullptr;
    HWND edit_dev_freq = nullptr;
    HWND edit_dev_seed = nullptr;
    HWND edit_perf_ngl = nullptr;
    HWND edit_perf_moe = nullptr;
    HWND edit_perf_ot = nullptr;
    HWND edit_perf_cram = nullptr;
    HWND edit_perf_threads = nullptr;
    HWND edit_perf_tbatch = nullptr;
    HWND edit_perf_batch = nullptr;
    HWND edit_perf_ubatch = nullptr;
    HBRUSH edit_brush = nullptr;

    Settings s;
    AppPaths paths;
    HardwareProfile hw;
    LlamaEngineManager* engine = nullptr;
    Theme theme;

    int active_tab = 0; // 0:General 1:Appearance 2:Chat 3:Models 4:Performance 5:Agent 6:MCP 7:Voice 8:Data 9:Developer
    int scroll_y = 0;
    int max_scroll_y = 400;
    bool mcp_add_view = false;
    bool mcp_add_local = false;
    bool mcp_new_auth = false;
    bool model_name_dropdown_open = false;
    std::string search_query;
    std::string data_status;
    std::string hyper_probe_status;
    std::string skill_status;
    bool skill_status_ok = true;
    std::vector<GitWorktreeInfo> worktrees;
    std::string git_branch;
    bool wt_cached = false;
    std::shared_ptr<SettingsAsyncState> async_st = std::make_shared<SettingsAsyncState>();
    VoiceTtsPlayer preview_tts;

    std::function<void(const Settings&, bool restart_engine)> on_save;
    std::function<void()> on_clear_chats;
    std::function<void()> on_open_installer;

    struct Hit { RectF rc; std::string id; int val = 0; std::string extra; };
    std::vector<Hit> hits;
};

inline void sync_settings_edits_to_struct(SettingsDialogState* st) {
    auto get_utf8 = [](HWND h) -> std::string {
        if (!h) return {};
        int len = GetWindowTextLengthW(h);
        if (len <= 0) return {};
        std::wstring w(len + 1, L'\0');
        GetWindowTextW(h, w.data(), len + 1);
        w.resize(len);
        return crlf_to_lf(wide_to_utf8(w));
    };
    if (st->edit_sysmsg) st->s.system_message = get_utf8(st->edit_sysmsg);
    if (st->edit_title_prompt) st->s.title_prompt = get_utf8(st->edit_title_prompt);
    if (st->edit_pdf_dpi) {
        try { st->s.pdf_image_dpi = std::max(72, std::stoi(get_utf8(st->edit_pdf_dpi))); } catch (...) {}
    }
    if (st->edit_ws_dir) st->s.workspace_dir = get_utf8(st->edit_ws_dir);
    if (st->edit_allowed) st->s.allowed_files_csv = get_utf8(st->edit_allowed);
    if (st->edit_dev_temp) {
        try { st->s.temperature = std::stod(get_utf8(st->edit_dev_temp)); } catch (...) {}
    }
    if (st->edit_dev_maxtok) {
        try {
            int v = std::stoi(get_utf8(st->edit_dev_maxtok));
            st->s.max_tokens = (v <= 0) ? -1 : std::max(64, v);
        } catch (...) {}
    }
    if (st->edit_dev_ctx) {
        try { st->s.ctx_size = std::max(1024, std::stoi(get_utf8(st->edit_dev_ctx))); } catch (...) {}
    }
    if (st->edit_dev_port) {
        try { st->s.server_port = std::max(1024, std::stoi(get_utf8(st->edit_dev_port))); } catch (...) {}
    }
    if (st->edit_dev_extra) st->s.extra_server_args = get_utf8(st->edit_dev_extra);
    if (st->edit_dev_pres) {
        try { st->s.presence_penalty = std::clamp(std::stod(get_utf8(st->edit_dev_pres)), -2.0, 2.0); } catch (...) {}
    }
    if (st->edit_dev_freq) {
        try { st->s.frequency_penalty = std::clamp(std::stod(get_utf8(st->edit_dev_freq)), -2.0, 2.0); } catch (...) {}
    }
    if (st->edit_dev_seed) {
        try { st->s.seed = std::stoll(get_utf8(st->edit_dev_seed)); } catch (...) {}
    }
    if (st->edit_perf_ngl) {
        try { st->s.gpu_layers = std::max(0, std::min(999, std::stoi(get_utf8(st->edit_perf_ngl)))); } catch (...) {}
    }
    if (st->edit_perf_moe) {
        try { st->s.cpu_moe_layers = std::max(-1, std::min(256, std::stoi(get_utf8(st->edit_perf_moe)))); } catch (...) {}
    }
    if (st->edit_perf_ot) st->s.override_tensor = get_utf8(st->edit_perf_ot);
    if (st->edit_perf_cram) {
        try {
            st->s.cache_ram_mb = std::max(0, std::min(16384, std::stoi(get_utf8(st->edit_perf_cram))));
            st->s.low_ram_no_cram = (st->s.cache_ram_mb == 0);
        } catch (...) {}
    }
    if (st->edit_perf_threads) {
        try { st->s.cpu_threads = std::max(0, std::min(128, std::stoi(get_utf8(st->edit_perf_threads)))); } catch (...) {}
    }
    if (st->edit_perf_tbatch) {
        try { st->s.cpu_threads_batch = std::max(0, std::min(128, std::stoi(get_utf8(st->edit_perf_tbatch)))); } catch (...) {}
    }
    if (st->edit_perf_batch) {
        try { st->s.batch_size = std::max(64, std::min(16384, std::stoi(get_utf8(st->edit_perf_batch)))); } catch (...) {}
    }
    if (st->edit_perf_ubatch) {
        try { st->s.ubatch_size = std::max(32, std::min(4096, std::stoi(get_utf8(st->edit_perf_ubatch)))); } catch (...) {}
    }
}

inline void sync_perf_struct_to_edits(SettingsDialogState* st) {
    auto set_i = [](HWND h, int v) { if (h) SetWindowTextW(h, std::to_wstring(v).c_str()); };
    set_i(st->edit_perf_ngl, st->s.gpu_layers);
    set_i(st->edit_perf_moe, st->s.cpu_moe_layers);
    if (st->edit_perf_ot) SetWindowTextW(st->edit_perf_ot, utf8_to_wide(st->s.override_tensor).c_str());
    set_i(st->edit_perf_cram, st->s.cache_ram_mb);
    set_i(st->edit_perf_threads, st->s.cpu_threads);
    set_i(st->edit_perf_tbatch, st->s.cpu_threads_batch);
    set_i(st->edit_perf_batch, st->s.batch_size);
    set_i(st->edit_perf_ubatch, st->s.ubatch_size);
}

inline void hide_all_settings_edits(SettingsDialogState* st) {
    HWND all[] = {
        st->edit_search, st->edit_sysmsg, st->edit_title_prompt, st->edit_pdf_dpi,
        st->edit_ws_dir, st->edit_allowed, st->edit_mcp_url, st->edit_mcp_name,
        st->edit_dev_temp, st->edit_dev_maxtok, st->edit_dev_ctx, st->edit_dev_port, st->edit_dev_extra,
        st->edit_dev_pres, st->edit_dev_freq, st->edit_dev_seed,
        st->edit_perf_ngl, st->edit_perf_moe, st->edit_perf_ot, st->edit_perf_cram,
        st->edit_perf_threads, st->edit_perf_tbatch, st->edit_perf_batch, st->edit_perf_ubatch
    };
    for (HWND h : all) if (h) ShowWindow(h, SW_HIDE);
}

inline LRESULT CALLBACK SettingsDialogProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* st = reinterpret_cast<SettingsDialogState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));

    switch (msg) {
    case WM_CREATE: {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        st = reinterpret_cast<SettingsDialogState*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)st);
        st->hwnd = hwnd;
        apply_dark_titlebar(hwnd, st->theme.is_dark);
        DragAcceptFiles(hwnd, TRUE);
        st->edit_brush = CreateSolidBrush(st->theme.win_bg_edit);

        HFONT hf = CreateFontW(-14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
            OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
        auto mk_edit = [&](int id, const std::string& val, bool multi, const wchar_t* cue = nullptr) {
            DWORD style = WS_CHILD | ES_AUTOHSCROLL;
            if (multi) style = WS_CHILD | ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN | WS_VSCROLL;
            std::string formatted = multi ? lf_to_crlf(val) : val;
            HWND h = CreateWindowExW(0, L"EDIT", utf8_to_wide(formatted).c_str(), style,
                0, 0, 100, 24, hwnd, (HMENU)(INT_PTR)id, GetModuleHandleW(nullptr), nullptr);
            SendMessageW(h, WM_SETFONT, (WPARAM)hf, TRUE);
            if (cue && !multi) SendMessageW(h, 0x1501, TRUE, (LPARAM)cue);
            return h;
        };

        st->edit_search = mk_edit(200, "", false, L"Search settings");
        st->edit_sysmsg = mk_edit(201, st->s.system_message, true);
        st->edit_pdf_dpi = mk_edit(202, std::to_string(st->s.pdf_image_dpi), false);
        st->edit_title_prompt = mk_edit(203, st->s.title_prompt, true);
        st->edit_ws_dir = mk_edit(204, st->s.workspace_dir, false, L"Workspace folder for Closed modes...");
        st->edit_allowed = mk_edit(205, st->s.allowed_files_csv, false, L"Optional comma-separated allowed files");
        st->edit_mcp_url = mk_edit(206, "", false, L"https://mcp.example.com/sse");
        st->edit_mcp_name = mk_edit(207, "", false, L"Name the server reports");

        char tb[32]; std::snprintf(tb, sizeof(tb), "%.2f", st->s.temperature);
        st->edit_dev_temp = mk_edit(208, tb, false);
        st->edit_dev_maxtok = mk_edit(209, std::to_string(st->s.max_tokens), false);
        st->edit_dev_ctx = mk_edit(210, std::to_string(st->s.ctx_size), false);
        st->edit_dev_port = mk_edit(211, std::to_string(st->s.server_port), false);
        st->edit_dev_extra = mk_edit(212, st->s.extra_server_args, false, L"Extra llama-server CLI flags...");
        char pb[32], fb[32];
        std::snprintf(pb, sizeof(pb), "%.2f", st->s.presence_penalty);
        std::snprintf(fb, sizeof(fb), "%.2f", st->s.frequency_penalty);
        st->edit_dev_pres = mk_edit(221, pb, false);
        st->edit_dev_freq = mk_edit(222, fb, false);
        st->edit_dev_seed = mk_edit(223, std::to_string(st->s.seed), false);
        st->edit_perf_ngl = mk_edit(213, std::to_string(st->s.gpu_layers), false);
        st->edit_perf_moe = mk_edit(214, std::to_string(st->s.cpu_moe_layers), false);
        st->edit_perf_ot = mk_edit(215, st->s.override_tensor, false, L"e.g. blk\\..*\\.ffn_.*=CPU (optional)");
        st->edit_perf_cram = mk_edit(216, std::to_string(st->s.cache_ram_mb), false);
        st->edit_perf_threads = mk_edit(217, std::to_string(st->s.cpu_threads), false);
        st->edit_perf_tbatch = mk_edit(218, std::to_string(st->s.cpu_threads_batch), false);
        st->edit_perf_batch = mk_edit(219, std::to_string(st->s.batch_size), false);
        st->edit_perf_ubatch = mk_edit(220, std::to_string(st->s.ubatch_size), false);
        return 0;
    }
    case WM_DROPFILES: {
        if (st && st->active_tab == 5) {
            HDROP hDrop = (HDROP)wp;
            UINT cnt = DragQueryFileW(hDrop, 0xFFFFFFFF, nullptr, 0);
            int total_inst = 0;
            std::string last_msg;
            bool any_ok = false;
            for (UINT i = 0; i < cnt; ++i) {
                wchar_t fp[MAX_PATH] = {};
                if (DragQueryFileW(hDrop, i, fp, MAX_PATH)) {
                    auto r = install_skill_from_path(fs::path(fp), st->paths);
                    if (r.ok) { any_ok = true; total_inst += (int)r.installed_names.size(); }
                    last_msg = r.message;
                }
            }
            DragFinish(hDrop);
            st->skill_status_ok = any_ok;
            st->skill_status = (cnt > 1 && any_ok)
                ? ("Installed " + std::to_string(total_inst) + " skill(s) via drag & drop.")
                : last_msg;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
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
        return 1;
    case WM_CTLCOLOREDIT: {
        if (st) {
            HDC hdc = (HDC)wp;
            SetTextColor(hdc, st->theme.win_fg_edit);
            SetBkColor(hdc, st->theme.win_bg_edit);
            return (LRESULT)st->edit_brush;
        }
        break;
    }
    case WM_COMMAND: {
        if (st && LOWORD(wp) == 200 && HIWORD(wp) == EN_CHANGE) {
            wchar_t buf[128] = {};
            GetWindowTextW(st->edit_search, buf, 128);
            st->search_query = wide_to_utf8(buf);
            std::transform(st->search_query.begin(), st->search_query.end(), st->search_query.begin(),
                [](unsigned char c) { return (char)std::tolower(c); });
            InvalidateRect(hwnd, nullptr, FALSE);
        } else if (st && LOWORD(wp) >= 213 && LOWORD(wp) <= 220 && HIWORD(wp) == EN_CHANGE && st->active_tab == 4) {
            sync_settings_edits_to_struct(st);
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    case WM_MOUSEWHEEL: {
        if (!st) break;
        int delta = GET_WHEEL_DELTA_WPARAM(wp);
        st->scroll_y = std::max(0, std::min(st->max_scroll_y, st->scroll_y - (delta > 0 ? 44 : -44)));
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_KEYDOWN: {
        if (wp == VK_ESCAPE) { DestroyWindow(hwnd); return 0; }
        break;
    }
    case WM_SETTINGS_REFRESH: {
        if (st && st->async_st) {
            std::lock_guard<std::mutex> lk(st->async_st->mu);
            if (!st->async_st->whisper_exe_ready.empty()) {
                st->s.voice_whisper_exe = st->async_st->whisper_exe_ready;
                st->async_st->whisper_exe_ready.clear();
            }
            if (!st->async_st->piper_exe_ready.empty()) {
                st->s.voice_piper_exe = st->async_st->piper_exe_ready;
                st->async_st->piper_exe_ready.clear();
            }
            if (!st->async_st->stt_model_ready.empty()) {
                st->s.voice_stt_model = st->async_st->stt_model_ready;
                st->async_st->stt_model_ready.clear();
            }
            if (!st->async_st->tts_model_ready.empty()) {
                st->s.voice_tts_model = st->async_st->tts_model_ready;
                st->s.voice_tts_engine = "piper";
                st->async_st->tts_model_ready.clear();
            }
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_LBUTTONDOWN: {
        if (!st) break;
        int mx = (short)LOWORD(lp), my = (short)HIWORD(lp);
        for (int i = (int)st->hits.size() - 1; i >= 0; --i) {
            const auto& h = st->hits[i];
            if (!pt_in_rect(mx, my, h.rc)) continue;

            if (h.id == "close") { DestroyWindow(hwnd); return 0; }
            if (h.id == "save" || h.id == "save_restart") {
                sync_settings_edits_to_struct(st);
                if (st->on_save) st->on_save(st->s, h.id == "save_restart");
                DestroyWindow(hwnd);
                return 0;
            }
            if (h.id == "tab") {
                sync_settings_edits_to_struct(st);
                st->active_tab = h.val;
                st->scroll_y = 0;
                st->model_name_dropdown_open = false;
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }

            // General
            if (h.id == "theme_sys")  { st->s.theme = "system"; }
            if (h.id == "theme_lgt")  { st->s.theme = "light";  }
            if (h.id == "theme_drk")  { st->s.theme = "dark";   }
            if (h.id == "t_enter")    st->s.send_on_enter = !st->s.send_on_enter;
            if (h.id == "t_stats")    st->s.show_statistics = !st->s.show_statistics;
            if (h.id == "t_offline") {
                st->s.offline_mode = !st->s.offline_mode;
                g_force_offline_mode.store(st->s.offline_mode);
                refresh_offline_status_now();
            }
            if (h.id == "t_notif_perm") st->s.notify_on_permission = !st->s.notify_on_permission;
            if (h.id == "t_notif_done") st->s.notify_on_finish = !st->s.notify_on_finish;
            if (h.id == "t_adv") {
                st->s.show_advanced = !st->s.show_advanced;
                if (!st->s.show_advanced) { st->active_tab = 0; st->scroll_y = 0; }
            }

            // Appearance, Animations & Hyper Mode
            if (h.id == "hyper_on")     st->s.set_hyper_mode(true);
            if (h.id == "hyper_off")    st->s.set_hyper_mode(false);
            if (h.id == "hyper_toggle") st->s.set_hyper_mode(!st->s.is_hyper_mode());
            if (h.id == "goto_appear")  { st->s.show_advanced = true; st->active_tab = 1; st->scroll_y = 0; }
            if (h.id == "t_anim_scr")   st->s.anim_smooth_scroll = !st->s.anim_smooth_scroll;
            if (h.id == "t_anim_tr")    st->s.anim_transitions = !st->s.anim_transitions;
            if (h.id == "t_anim_pl")    st->s.anim_sidebar_pulse = !st->s.anim_sidebar_pulse;
            if (h.id == "t_anim_hv")    st->s.anim_hover = !st->s.anim_hover;
            if (h.id == "t_app_aa")     st->s.appear_rounded_aa = !st->s.appear_rounded_aa;
            if (h.id == "t_app_sf")     st->s.appear_rich_surfaces = !st->s.appear_rich_surfaces;
            if (h.id == "acc_blue")     st->s.accent_color = "blue";
            if (h.id == "acc_purple")   st->s.accent_color = "purple";
            if (h.id == "acc_emerald")  st->s.accent_color = "emerald";
            if (h.id == "acc_amber")    st->s.accent_color = "amber";
            if (h.id == "acc_crimson")  st->s.accent_color = "crimson";
            if (h.id == "acc_mono")     st->s.accent_color = "mono";
            if (h.id == "fs_90")        st->s.ui_font_scale = 0.90;
            if (h.id == "fs_100")       st->s.ui_font_scale = 1.00;
            if (h.id == "fs_110")       st->s.ui_font_scale = 1.10;

            // Chat
            if (h.id == "t_tabs")     st->s.conversation_tabs = !st->s.conversation_tabs;
            if (h.id == "t_pdf")      st->s.parse_pdf_as_image = !st->s.parse_pdf_as_image;
            if (h.id == "t_wip")      st->s.show_work_in_progress = !st->s.show_work_in_progress;
            if (h.id == "t_noscroll") st->s.disable_auto_scroll = !st->s.disable_auto_scroll;
            if (h.id == "r_title_line") st->s.generate_title_with_llm = false;
            if (h.id == "r_title_llm")  st->s.generate_title_with_llm = true;

            // Models
            if (h.id == "t_hf")       st->s.search_hf_models = !st->s.search_hf_models;
            if (h.id == "dd_mname")   st->model_name_dropdown_open = !st->model_name_dropdown_open;
            if (h.id == "mn_short")   { st->s.model_name_format = "short";    st->model_name_dropdown_open = false; }
            if (h.id == "mn_detail")  { st->s.model_name_format = "detailed"; st->model_name_dropdown_open = false; }
            if (h.id == "mn_raw")     { st->s.model_name_format = "raw";      st->model_name_dropdown_open = false; }
            if (h.id == "t_group")    st->s.group_models_by_family = !st->s.group_models_by_family;
            if (h.id == "t_caps")     st->s.show_model_capabilities = !st->s.show_model_capabilities;
            if (h.id == "t_autohw")   st->s.auto_optimize_hw = !st->s.auto_optimize_hw;
            if (h.id == "t_ngram")    { st->s.ngram_spec_enabled = !st->s.ngram_spec_enabled; st->s.spec_type = st->s.ngram_spec_enabled ? "ngram-mod" : "none"; }
            if (h.id == "t_nocram")   { st->s.low_ram_no_cram = !st->s.low_ram_no_cram; st->s.cache_ram_mb = st->s.low_ram_no_cram ? 0 : st->hw.recommended_cram_mb; sync_perf_struct_to_edits(st); }
            if (h.id == "t_sleep")    st->s.engine_sleep_idle = !st->s.engine_sleep_idle;
            if (h.id == "open_inst")  { if (st->on_open_installer) st->on_open_installer(); return 0; }
            if (h.id == "goto_perf")  { sync_settings_edits_to_struct(st); st->s.show_advanced = true; st->active_tab = 4; st->scroll_y = 0; }

            // Performance & Offloading (GPU / RAM / CPU)
            if (h.id == "perf_pre_auto") {
                st->s.offload_device = (st->hw.vram_mb >= 2000) ? "vulkan" : "cpu";
                st->s.gpu_layers = (st->hw.vram_mb >= 2000) ? 99 : 0;
                st->s.kv_offload_gpu = true; st->s.op_offload_gpu = true; st->s.fit_vram = false;
                st->s.cpu_moe_layers = 0; st->s.override_tensor.clear();
                st->s.kv_cache_type = "f16"; st->s.load_mode = "dio";
                st->s.cache_ram_mb = st->s.is_hyper_mode() ? 0 : st->hw.recommended_cram_mb;
                st->s.low_ram_no_cram = (st->s.cache_ram_mb == 0);
                st->s.cpu_threads = 0; st->s.cpu_threads_batch = 0;
                st->s.batch_size = 2048; st->s.ubatch_size = 512;
                st->s.flash_attn = "on"; st->s.cpu_priority = 2; st->s.cpu_poll = 0;
                st->s.auto_optimize_hw = true;
                st->s.vk_allow_graphics_queue = st->hw.is_amd_polaris;
                st->s.vk_avoid_8bit_vectors = st->hw.is_amd_polaris;
                st->s.vk_async_transfer = st->hw.is_amd_polaris;
                st->s.vk_disable_multi_add = st->hw.is_amd_polaris;
                st->s.spec_type = "ngram-mod"; st->s.ngram_spec_enabled = true;
                sync_perf_struct_to_edits(st);
            }
            if (h.id == "perf_pre_vram") {
                st->s.offload_device = "vulkan"; st->s.gpu_layers = 99;
                st->s.kv_offload_gpu = true; st->s.op_offload_gpu = true; st->s.fit_vram = true;
                st->s.kv_cache_type = "q8_0"; st->s.load_mode = "dio";
                st->s.cache_ram_mb = 0; st->s.low_ram_no_cram = true;
                st->s.batch_size = 1024; st->s.ubatch_size = 256; st->s.flash_attn = "on";
                sync_perf_struct_to_edits(st);
            }
            if (h.id == "perf_pre_hybrid") {
                st->s.offload_device = "hybrid"; st->s.gpu_layers = 20;
                st->s.kv_offload_gpu = false; st->s.op_offload_gpu = true; st->s.fit_vram = false;
                st->s.kv_cache_type = "q8_0"; st->s.load_mode = "mmap";
                st->s.cpu_threads = std::max(2, st->hw.cpu_cores);
                st->s.cpu_threads_batch = std::max(2, st->hw.cpu_cores);
                st->s.batch_size = 1024; st->s.ubatch_size = 256; st->s.flash_attn = "on";
                sync_perf_struct_to_edits(st);
            }
            if (h.id == "perf_pre_cpu") {
                st->s.offload_device = "cpu"; st->s.gpu_layers = 0;
                st->s.kv_offload_gpu = false; st->s.op_offload_gpu = false; st->s.fit_vram = false;
                st->s.load_mode = "mmap";
                st->s.cpu_threads = std::max(2, st->hw.cpu_cores);
                st->s.cpu_threads_batch = std::max(2, st->hw.cpu_cores);
                st->s.batch_size = 512; st->s.ubatch_size = 256; st->s.flash_attn = "auto";
                sync_perf_struct_to_edits(st);
            }
            if (h.id == "t_hyper_eng") {
                st->s.hyper_engine_experimental = !st->s.hyper_engine_experimental;
                st->s.engine_backend = st->s.hyper_engine_experimental ? "auto" : "llama";
                st->hyper_probe_status.clear();
            }
            if (h.id == "eng_auto")   { st->s.hyper_engine_experimental = true; st->s.engine_backend = "auto"; }
            if (h.id == "eng_hyper")  { st->s.hyper_engine_experimental = true; st->s.engine_backend = "hyper"; }
            if (h.id == "eng_llama")  { st->s.hyper_engine_experimental = false; st->s.engine_backend = "llama"; }
            if (h.id == "he_locate") {
                std::string fp = pick_open_file_dialog(hwnd, L"Hyper-Engine Executable (*.exe)\0*.exe\0All Files (*.*)\0*.*\0");
                if (!fp.empty()) {
                    st->s.hyper_engine_path = fp;
                    st->hyper_probe_status.clear();
                }
            }
            if (h.id == "he_probe") {
                fs::path mp = st->paths.models_dir / st->s.target_model;
                std::string note;
                bool ok = LlamaEngineManager::probe_hyper_engine(st->paths, st->s, mp, st->s.ctx_size, note);
                st->hyper_probe_status = (ok ? "PASS: " : "FAIL: ") + note;
            }
            if (h.id == "dev_vk")     { st->s.offload_device = "vulkan"; if (st->s.preferred_device == "CPU") st->s.preferred_device = "auto"; if (st->s.gpu_layers == 0) { st->s.gpu_layers = 99; sync_perf_struct_to_edits(st); } }
            if (h.id == "dev_hyb")    { st->s.offload_device = "hybrid"; if (st->s.preferred_device == "CPU") st->s.preferred_device = "auto"; if (st->s.gpu_layers == 0 || st->s.gpu_layers >= 99) { st->s.gpu_layers = 20; sync_perf_struct_to_edits(st); } }
            if (h.id == "dev_cpu")    { st->s.offload_device = "cpu"; st->s.preferred_device = "CPU"; st->s.gpu_layers = 0; sync_perf_struct_to_edits(st); }
            if (h.id == "pick_dev" && !h.extra.empty()) {
                st->s.preferred_device = h.extra;
                if (h.extra == "CPU") { st->s.offload_device = "cpu"; st->s.gpu_layers = 0; sync_perf_struct_to_edits(st); }
                else if (st->s.offload_device == "cpu") { st->s.offload_device = "vulkan"; if (st->s.gpu_layers == 0) { st->s.gpu_layers = 99; sync_perf_struct_to_edits(st); } }
            }
            if (h.id == "split_layer") st->s.split_mode = "layer";
            if (h.id == "split_row")   st->s.split_mode = "row";
            if (h.id == "split_none")  st->s.split_mode = "none";
            if (h.id == "set_ngl")    { st->s.gpu_layers = h.val; if (h.val == 0) st->s.offload_device = "cpu"; else if (st->s.offload_device == "cpu") st->s.offload_device = "hybrid"; sync_perf_struct_to_edits(st); }
            if (h.id == "t_kvo")      st->s.kv_offload_gpu = !st->s.kv_offload_gpu;
            if (h.id == "t_opo")      st->s.op_offload_gpu = !st->s.op_offload_gpu;
            if (h.id == "t_fit")      st->s.fit_vram = !st->s.fit_vram;
            if (h.id == "set_moe")    { st->s.cpu_moe_layers = h.val; sync_perf_struct_to_edits(st); }
            if (h.id == "kv_f16")     st->s.kv_cache_type = "f16";
            if (h.id == "kv_q8")      st->s.kv_cache_type = "q8_0";
            if (h.id == "kv_q4")      st->s.kv_cache_type = "q4_0";
            if (h.id == "lm_dio")     st->s.load_mode = "dio";
            if (h.id == "lm_mmap")    st->s.load_mode = "mmap";
            if (h.id == "lm_mlock")   st->s.load_mode = "mlock";
            if (h.id == "lm_auto")    st->s.load_mode = "auto";
            if (h.id == "set_cram")   { st->s.cache_ram_mb = h.val; st->s.low_ram_no_cram = (h.val == 0); sync_perf_struct_to_edits(st); }
            if (h.id == "fa_on")      st->s.flash_attn = "on";
            if (h.id == "fa_auto")    st->s.flash_attn = "auto";
            if (h.id == "fa_off")     st->s.flash_attn = "off";
            if (h.id == "set_prio")   st->s.cpu_priority = h.val;
            if (h.id == "set_poll")   st->s.cpu_poll = h.val;
            if (h.id == "t_vk_gfx")   { st->s.auto_optimize_hw = false; st->s.vk_allow_graphics_queue = !st->s.vk_allow_graphics_queue; }
            if (h.id == "t_vk_8b")    { st->s.auto_optimize_hw = false; st->s.vk_avoid_8bit_vectors = !st->s.vk_avoid_8bit_vectors; }
            if (h.id == "t_vk_asy")   { st->s.auto_optimize_hw = false; st->s.vk_async_transfer = !st->s.vk_async_transfer; }
            if (h.id == "t_vk_nma")   { st->s.auto_optimize_hw = false; st->s.vk_disable_multi_add = !st->s.vk_disable_multi_add; }
            if (h.id == "sp_nmod")    { st->s.spec_type = "ngram-mod"; st->s.ngram_spec_enabled = true; }
            if (h.id == "sp_nsimp")   { st->s.spec_type = "ngram-simple"; st->s.ngram_spec_enabled = true; }
            if (h.id == "sp_ncach")   { st->s.spec_type = "ngram-cache"; st->s.ngram_spec_enabled = true; }
            if (h.id == "sp_none")    { st->s.spec_type = "none"; st->s.ngram_spec_enabled = false; }

            // Agent & Tools
            if (h.id == "t_cu")       st->s.computer_use_enabled = !st->s.computer_use_enabled;
            if (h.id == "cu_turbo")   st->s.computer_use_mode = "turbo";
            if (h.id == "cu_req")     st->s.computer_use_mode = "request_review";
            if (h.id == "cu_cturbo")  st->s.computer_use_mode = "closed_turbo";
            if (h.id == "cu_creq")    st->s.computer_use_mode = "closed_request";
            if (h.id == "browse_ws") {
                std::string f = pick_folder_dialog(hwnd, L"Select Workspace Folder (Closed Mode Sandbox)");
                if (!f.empty()) {
                    st->s.workspace_dir = f;
                    st->wt_cached = false;
                    SetWindowTextW(st->edit_ws_dir, utf8_to_wide(f).c_str());
                }
            }
            if (h.id == "wt_switch" && !h.extra.empty()) {
                st->s.workspace_dir = h.extra;
                st->wt_cached = false;
                SetWindowTextW(st->edit_ws_dir, utf8_to_wide(h.extra).c_str());
            }
            if (h.id == "wt_new") {
                std::string branch = "feat-" + make_id().substr(0, 4);
                std::string created_path, werr;
                if (create_git_worktree(st->s.workspace_dir, branch, "", created_path, werr)) {
                    st->s.workspace_dir = created_path;
                    st->wt_cached = false;
                    SetWindowTextW(st->edit_ws_dir, utf8_to_wide(created_path).c_str());
                    st->data_status = "Created worktree " + branch;
                } else {
                    st->data_status = "Worktree error: " + werr;
                }
            }
            if (h.id == "t_skills")   st->s.skills_enabled = !st->s.skills_enabled;
            if (h.id == "inst_sk_file") {
                std::string fp = pick_open_file_dialog(hwnd,
                    L"Skill Files (*.md;*.zip;*.rar;*.7z)\0*.md;*.zip;*.rar;*.7z\0Markdown (*.md)\0*.md\0Archives (*.zip;*.rar;*.7z)\0*.zip;*.rar;*.7z\0All Files (*.*)\0*.*\0");
                if (!fp.empty()) {
                    auto r = install_skill_from_path(fs::path(utf8_to_wide(fp)), st->paths);
                    st->skill_status_ok = r.ok;
                    st->skill_status = r.message;
                }
            }
            if (h.id == "inst_sk_dir") {
                std::string dir = pick_folder_dialog(hwnd, L"Select Skill Folder (or Pack of Skills)");
                if (!dir.empty()) {
                    auto r = install_skill_from_path(fs::path(utf8_to_wide(dir)), st->paths);
                    st->skill_status_ok = r.ok;
                    st->skill_status = r.message;
                }
            }
            if (h.id == "del_sk" && !h.extra.empty()) {
                bool ok = delete_skill(st->paths.skills_dir, h.extra);
                st->skill_status_ok = ok;
                st->skill_status = ok ? ("Removed skill /" + h.extra) : ("Failed to remove /" + h.extra);
            }
            if (h.id == "open_sk")    ShellExecuteW(hwnd, L"open", st->paths.skills_dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            if (h.id == "new_sk") {
                fs::path fp = st->paths.skills_dir / ("custom-" + make_id().substr(0, 4) + ".md");
                write_text_file(fp, "# Custom Skill\nDescribe how the AI should behave when you invoke /" + fp.stem().string() + "\n");
                st->skill_status_ok = true;
                st->skill_status = "Created /" + fp.stem().string();
                ShellExecuteW(hwnd, L"open", fp.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            }
            if (h.id == "t_swarm")            st->s.swarming_enabled = !st->s.swarming_enabled;
            if (h.id == "set_swarm_workers")  st->s.swarm_max_workers = std::clamp(h.val, 1, 4);
            if (h.id == "swarm_mode_auto")    st->s.swarm_mode = "auto";
            if (h.id == "swarm_mode_speed")   st->s.swarm_mode = "speed";
            if (h.id == "swarm_mode_quality") st->s.swarm_mode = "quality";
            if (h.id == "t_swarm_verify")     st->s.swarm_auto_verify = !st->s.swarm_auto_verify;
            if (h.id == "t_code_pager")       st->s.code_pager_enabled = !st->s.code_pager_enabled;
            if (h.id == "t_cp_mask")     st->s.code_pager_auto_mask = !st->s.code_pager_auto_mask;
            if (h.id == "set_cp_budget") st->s.code_pager_budget_tokens = h.val;

            // MCP
            if (h.id == "t_mcp")      st->s.mcp_enabled = !st->s.mcp_enabled;
            if (h.id == "t_web")      st->s.web_access_enabled = !st->s.web_access_enabled;
            if (h.id == "mcp_add")    { st->mcp_add_view = true; st->mcp_add_local = false; st->scroll_y = 0; }
            if (h.id == "mcp_mode_http")  st->mcp_add_local = false;
            if (h.id == "mcp_mode_local") st->mcp_add_local = true;
            if (h.id == "mcp_back")   { st->mcp_add_view = false; st->scroll_y = 0; }
            if (h.id == "mcp_auth")   st->mcp_new_auth = !st->mcp_new_auth;
            if (h.id == "mcp_cat_add" && !h.extra.empty()) {
                auto cat = curated_mcp_catalog(st->s.workspace_dir, wide_to_utf8(st->paths.data_dir.wstring()));
                for (const auto& e : cat) {
                    if (e.id != h.extra) continue;
                    bool exists = false;
                    for (const auto& cur : st->s.mcp_servers) if (cur.name == e.name) { exists = true; break; }
                    if (!exists) {
                        McpServerConfig mc;
                        mc.name = e.name;
                        mc.description = e.desc;
                        mc.is_local_stdio = (e.transport == "stdio");
                        mc.url = e.url;
                        mc.command = e.command;
                        mc.args = e.args;
                        mc.auth_enabled = e.needs_auth;
                        mc.enabled = true;
                        st->s.mcp_servers.push_back(std::move(mc));
                        st->s.mcp_enabled = true;
                        std::lock_guard<std::mutex> lk(st->async_st->mu);
                        st->async_st->mcp_status = "Added " + e.name + "! Click Test to load its tools.";
                    }
                    break;
                }
            }
            if (h.id == "mcp_paste_json") {
                std::string clip;
                if (OpenClipboard(hwnd)) {
                    HANDLE hData = GetClipboardData(CF_UNICODETEXT);
                    if (hData) {
                        auto* txt = static_cast<const wchar_t*>(GlobalLock(hData));
                        if (txt) { clip = wide_to_utf8(txt); GlobalUnlock(hData); }
                    }
                    CloseClipboard();
                }
                std::vector<McpServerConfig> imported;
                std::string perr;
                if (parse_mcp_json_snippet(clip, imported, perr)) {
                    for (auto& mc : imported) st->s.mcp_servers.push_back(std::move(mc));
                    st->s.mcp_enabled = true;
                    std::lock_guard<std::mutex> lk(st->async_st->mu);
                    st->async_st->mcp_status = "Imported " + std::to_string(imported.size()) + " MCP server(s) from clipboard!";
                } else {
                    std::lock_guard<std::mutex> lk(st->async_st->mu);
                    st->async_st->mcp_status = "Import failed: " + perr;
                }
            }
            if (h.id == "mcp_test" && h.val >= 0 && h.val < (int)st->s.mcp_servers.size() && !st->async_st->mcp_busy.load()) {
                McpServerConfig mc = st->s.mcp_servers[h.val];
                auto ast = st->async_st;
                HWND hw_dlg = hwnd;
                ast->mcp_busy.store(true);
                { std::lock_guard<std::mutex> lk(ast->mu); ast->mcp_status = "Testing " + mc.name + "..."; }
                std::thread([ast, hw_dlg, mc]() {
                    std::vector<McpToolDef> tools;
                    std::string err;
                    bool ok = mcp_list_tools(mc, tools, err);
                    std::string msg = ok ? ("OK (" + std::to_string(tools.size()) + " tools)") : ("Failed: " + err);
                    McpToolCache::instance().set_server_tools(mc.name, tools, msg);
                    { std::lock_guard<std::mutex> lk(ast->mu); ast->mcp_status = mc.name + ": " + msg; }
                    ast->mcp_busy.store(false);
                    if (ast->alive.load()) PostMessageW(hw_dlg, WM_SETTINGS_REFRESH, 0, 0);
                }).detach();
            }
            if (h.id == "mcp_toggle" && h.val >= 0 && h.val < (int)st->s.mcp_servers.size()) {
                st->s.mcp_servers[h.val].enabled = !st->s.mcp_servers[h.val].enabled;
            }
            if (h.id == "mcp_rec") {
                static const char* urls[] = {"https://mcp.exa.ai/mcp","https://huggingface.co/mcp","https://api.githubcopilot.com/mcp/","https://mcp.context7.com/mcp"};
                static const char* names[] = {"Exa","Hugging Face","GitHub","Context7"};
                if (h.val >= 0 && h.val < 4) {
                    st->mcp_add_local = false;
                    SetWindowTextW(st->edit_mcp_url, utf8_to_wide(urls[h.val]).c_str());
                    SetWindowTextW(st->edit_mcp_name, utf8_to_wide(names[h.val]).c_str());
                }
            }
            if (h.id == "mcp_save_new") {
                wchar_t ub[512] = {}, nb[256] = {};
                GetWindowTextW(st->edit_mcp_url, ub, 512);
                GetWindowTextW(st->edit_mcp_name, nb, 256);
                std::string u = wide_to_utf8(ub), n = wide_to_utf8(nb);
                if (!u.empty()) {
                    McpServerConfig mc;
                    if (st->mcp_add_local) {
                        mc.is_local_stdio = true;
                        size_t sp = u.find(' ');
                        mc.command = (sp == std::string::npos) ? u : u.substr(0, sp);
                        mc.args = (sp == std::string::npos) ? "" : u.substr(sp + 1);
                    } else {
                        mc.url = u;
                    }
                    mc.name = n.empty() ? u : n;
                    mc.auth_enabled = st->mcp_new_auth;
                    mc.enabled = true;
                    st->s.mcp_servers.push_back(mc);
                    st->s.mcp_enabled = true;
                    st->mcp_add_view = false;
                    st->scroll_y = 0;
                }
            }
            if (h.id == "mcp_del" && h.val >= 0 && h.val < (int)st->s.mcp_servers.size()) {
                st->s.mcp_servers.erase(st->s.mcp_servers.begin() + h.val);
            }

            // Voice
            if (h.id == "t_vtrans")    st->s.transcribe_voice = !st->s.transcribe_voice;
            if (h.id == "t_vautosend") st->s.voice_auto_send = !st->s.voice_auto_send;
            if (h.id == "t_vboost")    st->s.boost_quiet_speech = !st->s.boost_quiet_speech;
            if (h.id == "t_vnoise")    st->s.noise_suppression = !st->s.noise_suppression;
            if (h.id == "t_vecho")     st->s.echo_cancellation = !st->s.echo_cancellation;
            if (h.id == "t_vgain")     st->s.automatic_gain = !st->s.automatic_gain;
            if (h.id == "t_vtts")      st->s.voice_tts_enabled = !st->s.voice_tts_enabled;
            if (h.id == "v_tts_sapi")  st->s.voice_tts_engine = "sapi";
            if (h.id == "v_tts_piper") st->s.voice_tts_engine = "piper";
            if (h.id == "v_tts_test") {
                st->preview_tts.speak_async("preview", "Hyper Chat voice output is ready and working completely offline.",
                    st->paths, st->s, nullptr);
            }
            if (h.id == "v_loc_whisper") {
                std::string fp = pick_open_file_dialog(hwnd, L"Whisper CLI (*.exe)\0*.exe\0All (*.*)\0*.*\0");
                if (!fp.empty()) st->s.voice_whisper_exe = fp;
            }
            if (h.id == "v_dl_whisper" && !st->async_st->voice_busy.load()) {
                auto ast = st->async_st; auto paths = st->paths; HWND hw_dlg = hwnd;
                ast->cancel_dl.store(false); ast->voice_busy.store(true);
                { std::lock_guard<std::mutex> lk(ast->mu); ast->voice_active_id = "whisper"; ast->voice_status = "Starting whisper.cpp download..."; ast->voice_progress = 0.0; }
                std::thread([ast, paths, hw_dlg]() {
                    std::string out_exe, err;
                    bool ok = download_whisper_engine(paths, ast->cancel_dl, [&](uint64_t d, uint64_t tot, const std::string& ph) {
                        { std::lock_guard<std::mutex> lk(ast->mu); ast->voice_status = ph; ast->voice_progress = tot > 0 ? (double)d / (double)tot : 0.0; }
                        if (ast->alive.load()) PostMessageW(hw_dlg, WM_SETTINGS_REFRESH, 0, 0);
                    }, out_exe, err);
                    { std::lock_guard<std::mutex> lk(ast->mu);
                      if (ok) { ast->whisper_exe_ready = out_exe; ast->voice_status = "whisper-cli.exe installed!"; ast->voice_progress = 1.0; }
                      else { ast->voice_status = "Whisper install failed: " + err; }
                      ast->voice_active_id.clear(); }
                    ast->voice_busy.store(false);
                    if (ast->alive.load()) PostMessageW(hw_dlg, WM_SETTINGS_REFRESH, 0, 0);
                }).detach();
            }
            if (h.id == "v_dl_piper" && !st->async_st->voice_busy.load()) {
                auto ast = st->async_st; auto paths = st->paths; HWND hw_dlg = hwnd;
                ast->cancel_dl.store(false); ast->voice_busy.store(true);
                { std::lock_guard<std::mutex> lk(ast->mu); ast->voice_active_id = "piper"; ast->voice_status = "Starting Piper TTS download..."; ast->voice_progress = 0.0; }
                std::thread([ast, paths, hw_dlg]() {
                    std::string out_exe, err;
                    bool ok = download_piper_engine(paths, ast->cancel_dl, [&](uint64_t d, uint64_t tot, const std::string& ph) {
                        { std::lock_guard<std::mutex> lk(ast->mu); ast->voice_status = ph; ast->voice_progress = tot > 0 ? (double)d / (double)tot : 0.0; }
                        if (ast->alive.load()) PostMessageW(hw_dlg, WM_SETTINGS_REFRESH, 0, 0);
                    }, out_exe, err);
                    { std::lock_guard<std::mutex> lk(ast->mu);
                      if (ok) { ast->piper_exe_ready = out_exe; ast->voice_status = "Piper TTS installed!"; ast->voice_progress = 1.0; }
                      else { ast->voice_status = "Piper install failed: " + err; }
                      ast->voice_active_id.clear(); }
                    ast->voice_busy.store(false);
                    if (ast->alive.load()) PostMessageW(hw_dlg, WM_SETTINGS_REFRESH, 0, 0);
                }).detach();
            }
            if (h.id == "v_use_stt" && !h.extra.empty()) st->s.voice_stt_model = h.extra;
            if (h.id == "v_use_tts" && !h.extra.empty()) { st->s.voice_tts_model = h.extra; st->s.voice_tts_engine = "piper"; }
            if ((h.id == "v_dl_stt" || h.id == "v_dl_tts") && !h.extra.empty() && !st->async_st->voice_busy.load()) {
                bool is_tts = (h.id == "v_dl_tts");
                auto cat = is_tts ? curated_piper_voices() : curated_whisper_models();
                VoiceModelCatalogItem chosen; bool found = false;
                for (const auto& it : cat) if (it.id == h.extra) { chosen = it; found = true; break; }
                if (found) {
                    auto ast = st->async_st; auto paths = st->paths; HWND hw_dlg = hwnd;
                    ast->cancel_dl.store(false); ast->voice_busy.store(true);
                    { std::lock_guard<std::mutex> lk(ast->mu); ast->voice_active_id = chosen.id; ast->voice_status = "Downloading " + chosen.name + "..."; ast->voice_progress = 0.0; }
                    std::thread([ast, paths, hw_dlg, chosen, is_tts]() {
                        std::string out_p, err;
                        bool ok = download_voice_model(paths, chosen, ast->cancel_dl, [&](uint64_t d, uint64_t tot, const std::string& ph) {
                            { std::lock_guard<std::mutex> lk(ast->mu); ast->voice_status = ph; ast->voice_progress = tot > 0 ? (double)d / (double)tot : 0.0; }
                            if (ast->alive.load()) PostMessageW(hw_dlg, WM_SETTINGS_REFRESH, 0, 0);
                        }, out_p, err);
                        { std::lock_guard<std::mutex> lk(ast->mu);
                          if (ok) {
                              if (is_tts) ast->tts_model_ready = chosen.filename;
                              else ast->stt_model_ready = chosen.filename;
                              ast->voice_status = "Downloaded " + chosen.filename + "!";
                              ast->voice_progress = 1.0;
                          } else {
                              ast->voice_status = "Download failed: " + err;
                          }
                          ast->voice_active_id.clear(); }
                        ast->voice_busy.store(false);
                        if (ast->alive.load()) PostMessageW(hw_dlg, WM_SETTINGS_REFRESH, 0, 0);
                    }).detach();
                }
            }
            if (h.id == "v_cancel_dl") st->async_st->cancel_dl.store(true);

            // Data
            if (h.id == "d_export") {
                auto convs = load_all_conversations(st->paths);
                Json root = Json::object();
                Json arr = Json::array();
                for (const auto& c : convs) arr.push_back(conversation_to_json(c));
                root["conversations"] = std::move(arr);
                fs::path out = st->paths.exports_dir / ("hyperchat_backup_" + std::to_string(now_unix()) + ".json");
                write_text_file(out, root.dump(2));
                st->data_status = "Exported " + std::to_string(convs.size()) + " chats to " + out.filename().string();
            }
            if (h.id == "d_clear") {
                if (st->on_clear_chats) st->on_clear_chats();
                st->data_status = "Cleared all saved conversations.";
            }
            if (h.id == "d_open") {
                ShellExecuteW(hwnd, L"open", st->paths.data_dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            }

            // Per-Model Preset & Multimodal mmproj (Developer tab)
            if (h.id == "mp_save" && !st->s.target_model.empty()) {
                sync_settings_edits_to_struct(st);
                ModelPreset mp = st->s.model_presets[st->s.target_model];
                mp.ctx_size = st->s.ctx_size;
                mp.gpu_layers = st->s.gpu_layers;
                mp.device_id = (st->s.preferred_device == "auto") ? "" : st->s.preferred_device;
                mp.engine_backend = st->s.engine_backend;
                mp.temperature = st->s.temperature;
                mp.top_k = st->s.top_k;
                mp.top_p = st->s.top_p;
                mp.min_p = st->s.min_p;
                mp.repeat_penalty = st->s.repeat_penalty;
                mp.extra_args = st->s.extra_server_args;
                st->s.model_presets[st->s.target_model] = std::move(mp);
                st->data_status = "Saved per-model preset for " + st->s.target_model;
            }
            if (h.id == "mp_clear" && !st->s.target_model.empty()) {
                st->s.model_presets.erase(st->s.target_model);
                st->data_status = "Cleared preset for " + st->s.target_model;
            }
            if (h.id == "mp_mmproj" && !st->s.target_model.empty()) {
                std::string fp = pick_open_file_dialog(hwnd, L"GGUF Vision Projector (*.gguf)\0*.gguf\0All (*.*)\0*.*\0");
                if (!fp.empty()) {
                    st->s.model_presets[st->s.target_model].mmproj_file = fp;
                    st->data_status = "Linked mmproj for " + st->s.target_model;
                }
            }

            st->theme = Theme::make(st->s.theme, st->s.accent_color, st->s.appear_rounded_aa, st->s.appear_rich_surfaces);
            if (st->edit_brush) DeleteObject(st->edit_brush);
            st->edit_brush = CreateSolidBrush(st->theme.win_bg_edit);
            apply_dark_titlebar(hwnd, st->theme.is_dark);
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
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
        apply_render_quality(g, st->theme.rounded_aa);

        const Theme& t = st->theme;
        SolidBrush bg(t.bg_popover);
        g.FillRectangle(&bg, 0, 0, W, H);

        Gdiplus::Font fHeader(L"Segoe UI", 11.5f, Gdiplus::FontStyleBold, Gdiplus::UnitPoint);
        Gdiplus::Font fSec(L"Segoe UI", 9.8f, Gdiplus::FontStyleRegular, Gdiplus::UnitPoint);
        Gdiplus::Font fBold(L"Segoe UI", 9.5f, Gdiplus::FontStyleBold, Gdiplus::UnitPoint);
        Gdiplus::Font fReg(L"Segoe UI", 9.2f, Gdiplus::FontStyleRegular, Gdiplus::UnitPoint);
        Gdiplus::Font fSmall(L"Segoe UI", 8.3f, Gdiplus::FontStyleRegular, Gdiplus::UnitPoint);
        Gdiplus::Font fMono(L"Consolas", 8.2f, Gdiplus::FontStyleRegular, Gdiplus::UnitPoint);

        st->hits.clear();

        // Track exact edit box placements computed directly from the same `y` cursor (ZERO overlap!)
        struct EditPlacement { HWND h; int x, y, w, hh; bool show; };
        std::vector<EditPlacement> placements;
        auto schedule_edit = [&](HWND h, float bx, float by, float bw, float bh, float minY, float maxY) {
            int ex = (int)bx + 8;
            int ey = (int)by + 5;
            int ew = std::max(40, (int)bw - 16);
            int eh = std::max(18, (int)bh - 10);
            bool vis = (ey >= (int)minY) && (ey + eh <= (int)maxY);
            placements.push_back({h, ex, ey, ew, eh, vis});
        };

        // Top Header Bar (clean, no duplicate X since native title bar has X)
        draw_text_utf8(g, "Settings", fHeader, RectF(22, 14, 200, 26), t.text_primary);
        Pen divPen(t.border, 1.0f);
        g.DrawLine(&divPen, 0.0f, 48.0f, (float)W, 48.0f);

        bool adv = st->s.show_advanced;
        float contentX = adv ? 226.0f : 24.0f;
        float contentW = (float)W - contentX - 28.0f;
        float clipTop = 50.0f;
        float clipBot = (float)H - 56.0f;

        // Left Sidebar Nav (vector icons — zero tofu boxes!)
        if (adv) {
            g.DrawLine(&divPen, 208.0f, 48.0f, 208.0f, (float)H - 54.0f);
            fill_round_rect(g, 16, 60, 180, 32, 8, t.bg_surface);
            stroke_round_rect(g, 16, 60, 180, 32, 8, t.border);
            draw_icon(g, "search", 24, 69, 14, t.text_muted);
            placements.push_back({st->edit_search, 42, 66, 146, 20, true});

            struct NavItem { const char* icon; const char* label; const char* kw; };
            static const NavItem navs[] = {
                {"sliders", "General",       "general theme enter statistics system advanced"},
                {"sparkle", "Appearance",    "appearance animations transitions hyper mode smooth scroll hover accent font scale"},
                {"chat",    "Chat",          "chat tabs pdf dpi progress scroll title llm"},
                {"models",  "Models",        "models hugging face names family capabilities"},
                {"bolt",    "Performance",   "performance offload offloading gpu ram cpu layers ngl kv cache moe tensor mmap dio mlock threads batch flash attention priority poll vulkan speculative hyper-engine hyperengine experimental"},
                {"agent",   "Agent & Tools", "agent computer use turbo request closed workspace skills install import zip rar folder antigravity swarm code pager skeleton zoom patch low context experimental"},
                {"mcp",     "MCP",           "mcp server web access search internet exa github context7"},
                {"voice",   "Voice",         "voice transcribe speech boost noise echo gain tts"},
                {"data",    "Data",          "data export import clear ram storage"},
                {"dev",     "Developer",     "developer temperature tokens context port logs"},
            };
            float ny = 102.0f;
            for (int i = 0; i < 10; ++i) {
                if (!st->search_query.empty() && std::string(navs[i].kw).find(st->search_query) == std::string::npos) continue;
                RectF nr(14, ny, 182, 32);
                bool active = (st->active_tab == i);
                if (active) fill_surface_rect(g, nr.X, nr.Y, nr.Width, nr.Height, 8, t.bg_surface_active, t);
                Color ic = active ? t.text_primary : t.text_secondary;
                draw_icon(g, navs[i].icon, nr.X + 12, nr.Y + 8, 16, ic);
                draw_text_utf8(g, navs[i].label, active ? fBold : fReg, RectF(nr.X + 36, nr.Y, nr.Width - 42, nr.Height),
                    ic, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentCenter);
                st->hits.push_back({nr, "tab", i});
                ny += 36.0f;
            }
        }

        // Right Content Pane
        g.SetClip(RectF(contentX - 4, clipTop, contentW + 12, clipBot - clipTop));
        float startY = 66.0f;
        float y = startY - (float)st->scroll_y;

        auto draw_toggle_row = [&](const std::string& title, const std::string& desc, bool on, const std::string& id) {
            draw_text_utf8(g, title, fBold, RectF(contentX, y, contentW - 56, 20), t.text_primary);
            if (!desc.empty()) {
                draw_text_utf8(g, desc, fSmall, RectF(contentX, y + 20, contentW - 56, 30), t.text_muted);
            }
            RectF tr(contentX + contentW - 40, y + 4, 40, 24);
            draw_toggle_switch(g, tr.X, tr.Y, on, t);
            st->hits.push_back({tr, id, 0});
            y += desc.empty() ? 38.0f : 56.0f;
        };

        auto draw_edit_box = [&](HWND h, float bx, float by, float bw, float bh) {
            fill_round_rect(g, bx, by, bw, bh, 8, t.bg_surface);
            stroke_round_rect(g, bx, by, bw, bh, 8, t.border);
            schedule_edit(h, bx, by, bw, bh, clipTop + 2, clipBot - 2);
        };

        auto draw_pill_row = [&](const std::string& label, const std::string& desc,
                                 const std::vector<std::pair<std::string, std::string>>& opts,
                                 const std::string& active_id, const std::string& val_prefix = "",
                                 const std::vector<int>& vals = {}) {
            draw_text_utf8(g, label, fBold, RectF(contentX, y, contentW, 18), t.text_primary);
            if (!desc.empty()) draw_text_utf8(g, desc, fSmall, RectF(contentX, y + 19, contentW, 16), t.text_muted);
            float py = y + (desc.empty() ? 22.0f : 38.0f);
            float bw = (contentW - (float)(opts.size() - 1) * 6.0f) / (float)opts.size();
            for (size_t k = 0; k < opts.size(); ++k) {
                RectF br(contentX + k * (bw + 6.0f), py, bw, 28);
                bool sel = (opts[k].first == active_id);
                fill_surface_rect(g, br.X, br.Y, br.Width, br.Height, 6, sel ? t.accent_blue : t.bg_surface, t);
                stroke_surface_rect(g, br.X, br.Y, br.Width, br.Height, 6, sel ? t.accent_blue : t.border, t);
                draw_text_utf8(g, opts[k].second, sel ? fBold : fSmall, br,
                    sel ? Color(255, 255, 255, 255) : t.text_primary,
                    Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
                if (!val_prefix.empty() && k < vals.size()) st->hits.push_back({br, val_prefix, vals[k]});
                else st->hits.push_back({br, opts[k].first, 0});
            }
            y = py + 38.0f;
        };

        int tab = adv ? st->active_tab : 0;

        if (tab == 0) {
            // === GENERAL ===
            draw_text_utf8(g, "Theme", fBold, RectF(contentX, y + 4, 200, 22), t.text_primary);
            float sx = contentX + contentW - 126.0f;
            stroke_round_rect(g, sx, y, 126, 30, 8, t.border);
            const char* ticons[] = {"monitor", "sun", "moon"};
            const char* tids[]   = {"theme_sys", "theme_lgt", "theme_drk"};
            const char* tvals[]  = {"system", "light", "dark"};
            for (int k = 0; k < 3; ++k) {
                RectF seg(sx + k * 42.0f, y, 42.0f, 30.0f);
                if (st->s.theme == tvals[k]) fill_round_rect(g, seg.X + 2, seg.Y + 2, seg.Width - 4, seg.Height - 4, 6, t.bg_surface_active);
                draw_icon(g, ticons[k], seg.X + 13, seg.Y + 7, 16, t.text_primary);
                st->hits.push_back({seg, tids[k], 0});
            }
            y += 48.0f;

            draw_toggle_row("Send message on Enter", "When off, Enter adds a new line and Ctrl + Enter sends.", st->s.send_on_enter, "t_enter");
            draw_toggle_row("Show statistics", "Speed and token counts under each reply.", st->s.show_statistics, "t_stats");

            draw_text_utf8(g, "System message", fBold, RectF(contentX, y, contentW, 20), t.text_primary);
            draw_text_utf8(g, "Tells the model how to respond.", fSmall, RectF(contentX, y + 20, contentW, 18), t.text_muted);
            draw_edit_box(st->edit_sysmsg, contentX, y + 42, contentW, 124);
            y += 182.0f;

            g.DrawLine(&divPen, contentX, y, contentX + contentW, y);
            y += 14.0f;
            {
                bool hm = st->s.is_hyper_mode();
                RectF hcard(contentX, y, contentW, 48);
                fill_surface_rect(g, hcard.X, hcard.Y, hcard.Width, hcard.Height, 8, t.bg_surface, t);
                stroke_surface_rect(g, hcard.X, hcard.Y, hcard.Width, hcard.Height, 8, hm ? t.accent_green : t.border, t);
                draw_text_utf8(g, hm ? "Hyper Mode: ACTIVE (Resource-Free)" : "Animations & Appearance", fBold,
                    RectF(hcard.X + 12, hcard.Y + 6, hcard.Width - 190, 18), hm ? t.accent_green : t.text_primary);
                draw_text_utf8(g, hm ? "All UI animations & effects off for max AI speed."
                                     : (std::to_string(st->s.active_visual_count()) + "/6 visual effects on. Turn all off for Hyper Mode."),
                    fSmall, RectF(hcard.X + 12, hcard.Y + 24, hcard.Width - 190, 18), t.text_muted);
                RectF rGo(hcard.X + hcard.Width - 166, hcard.Y + 10, 154, 28);
                fill_surface_rect(g, rGo.X, rGo.Y, rGo.Width, rGo.Height, 6, hm ? t.bg_surface_active : t.accent_blue, t);
                draw_text_utf8(g, hm ? "Customize..." : "Open Appearance", fSmall, rGo,
                    hm ? t.text_primary : Color(255, 255, 255, 255), Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
                st->hits.push_back({rGo, "goto_appear", 0});
                y += 60.0f;
            }
            draw_toggle_row("Offline mode", "Block all internet requests. Local models, Vision, Voice & local MCP stay active.", st->s.offline_mode, "t_offline");

            g.DrawLine(&divPen, contentX, y, contentX + contentW, y);
            y += 12.0f;
            draw_text_utf8(g, "Windows Notifications", fSec, RectF(contentX, y, contentW, 20), t.accent_blue);
            y += 24.0f;
            draw_toggle_row("Notify when agent asks for permission", "Show a Windows notification when you're away from the chat and approval is needed.", st->s.notify_on_permission, "t_notif_perm");
            draw_toggle_row("Notify when agent finishes", "Show a Windows notification when the lead agent or Compare finishes while you're away.", st->s.notify_on_finish, "t_notif_done");

            draw_toggle_row("Show advanced settings", "", st->s.show_advanced, "t_adv");
        }
        else if (tab == 1) {
            // === APPEARANCE, ANIMATIONS & HYPER MODE ===
            bool hm = st->s.is_hyper_mode();
            RectF banner(contentX, y, contentW, 74);
            fill_surface_rect(g, banner.X, banner.Y, banner.Width, banner.Height, 10, t.bg_surface, t);
            stroke_surface_rect(g, banner.X, banner.Y, banner.Width, banner.Height, 10, hm ? t.accent_green : t.border_strong, t, hm ? 1.8f : 1.0f);
            draw_icon(g, "bolt", banner.X + 14, banner.Y + 16, 20, hm ? t.accent_green : t.accent_blue);
            draw_text_utf8(g, hm ? "HYPER MODE ACTIVE" : "Hyper Mode (Inactive)", fBold,
                RectF(banner.X + 42, banner.Y + 10, banner.Width - 210, 20), hm ? t.accent_green : t.text_primary);
            std::string hsub = hm
                ? "Zero UI timers, zero hover repaints, fast flat GDI, throttled stream paints & lean RAM (-cram 0)."
                : (std::to_string(st->s.active_visual_count()) + " of 6 animations/effects active. Disable all 6 toggles below to unlock Hyper Mode.");
            draw_text_utf8(g, hsub, fSmall, RectF(banner.X + 42, banner.Y + 32, banner.Width - 210, 34), t.text_muted);

            RectF rHmBtn(banner.X + banner.Width - 158, banner.Y + 20, 144, 34);
            fill_surface_rect(g, rHmBtn.X, rHmBtn.Y, rHmBtn.Width, rHmBtn.Height, 8, hm ? t.bg_surface_active : t.accent_green, t);
            draw_text_utf8(g, hm ? "Restore Visuals" : "Enable Hyper Mode", fBold, rHmBtn,
                hm ? t.text_primary : Color(255, 10, 10, 10), Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
            st->hits.push_back({rHmBtn, hm ? "hyper_off" : "hyper_on", 0});
            y += 90.0f;

            draw_text_utf8(g, "Animations & Transitions (turn all off for Hyper Mode)", fSec, RectF(contentX, y, contentW, 22), t.text_muted); y += 28.0f;
            draw_toggle_row("Smooth scrolling", "Interpolated 60fps scroll easing on mouse wheel and auto-scroll (0% idle CPU when settled).", st->s.anim_smooth_scroll, "t_anim_scr");
            draw_toggle_row("Menu & modal transitions", "Smooth slide & fade transitions when opening popovers, model picker, search, and toasts.", st->s.anim_transitions, "t_anim_tr");
            draw_toggle_row("Sidebar glide & streaming pulse", "Animated sidebar collapse/expand and subtle pulsing indicator while generating.", st->s.anim_sidebar_pulse, "t_anim_pl");
            draw_toggle_row("Hover highlights", "Interactive hover highlights & hand cursor on buttons and chats. Off skips all mouse-move repaints.", st->s.anim_hover, "t_anim_hv");

            draw_text_utf8(g, "Appearance & Visual Effects (turn all off for Hyper Mode)", fSec, RectF(contentX, y, contentW, 22), t.text_muted); y += 28.0f;
            draw_toggle_row("Anti-aliased rounded UI", "ClearType smoothing and rounded GDI+ paths. Off uses ultra-fast sharp HighSpeed rendering.", st->s.appear_rounded_aa, "t_app_aa");
            draw_toggle_row("Rich surfaces & overlays", "Elevated bubbles, translucent modal dimmers, and live telemetry badges. Off uses flat zero-overdraw.", st->s.appear_rich_surfaces, "t_app_sf");

            g.DrawLine(&divPen, contentX, y, contentX + contentW, y); y += 16.0f;
            draw_text_utf8(g, "Style & Typography", fSec, RectF(contentX, y, contentW, 22), t.text_muted); y += 28.0f;

            // Accent Color Swatches
            draw_text_utf8(g, "Accent color", fBold, RectF(contentX, y, 200, 20), t.text_primary); y += 26.0f;
            struct AccOpt { const char* id; const char* val; const char* lbl; Color col; };
            static const AccOpt accs[] = {
                {"acc_blue",    "blue",    "Blue",    Color(255, 45, 127, 249)},
                {"acc_purple",  "purple",  "Purple",  Color(255, 139, 92, 246)},
                {"acc_emerald", "emerald", "Emerald", Color(255, 16, 185, 129)},
                {"acc_amber",   "amber",   "Amber",   Color(255, 245, 158, 11)},
                {"acc_crimson", "crimson", "Crimson", Color(255, 239, 68, 68)},
                {"acc_mono",    "mono",    "Mono",    Color(255, 200, 200, 205)},
            };
            float aw = (contentW - 30.0f) / 6.0f;
            for (int k = 0; k < 6; ++k) {
                RectF ar(contentX + k * (aw + 6.0f), y, aw, 32);
                bool sel = (st->s.accent_color == accs[k].val);
                fill_surface_rect(g, ar.X, ar.Y, ar.Width, ar.Height, 8, sel ? t.bg_surface_active : t.bg_surface, t);
                stroke_surface_rect(g, ar.X, ar.Y, ar.Width, ar.Height, 8, sel ? accs[k].col : t.border, t, sel ? 1.8f : 1.0f);
                SolidBrush dot(accs[k].col);
                g.FillEllipse(&dot, ar.X + 9.0f, ar.Y + 10.0f, 11.0f, 11.0f);
                draw_text_utf8(g, accs[k].lbl, fSmall, RectF(ar.X + 24, ar.Y, ar.Width - 26, ar.Height), t.text_primary,
                    Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentCenter);
                st->hits.push_back({ar, accs[k].id, 0});
            }
            y += 48.0f;

            // Font Scale 3-way control
            draw_text_utf8(g, "Text scale", fBold, RectF(contentX, y + 4, 200, 22), t.text_primary);
            float fx = contentX + contentW - 228.0f;
            stroke_surface_rect(g, fx, y, 228, 30, 8, t.border, t);
            const char* flbls[] = {"Compact", "Default", "Large"};
            const char* fids[]  = {"fs_90", "fs_100", "fs_110"};
            const double fvals[] = {0.90, 1.00, 1.10};
            for (int k = 0; k < 3; ++k) {
                RectF seg(fx + k * 76.0f, y, 76.0f, 30.0f);
                bool sel = std::abs(st->s.ui_font_scale - fvals[k]) < 0.04;
                if (sel) fill_surface_rect(g, seg.X + 2, seg.Y + 2, seg.Width - 4, seg.Height - 4, 6, t.bg_surface_active, t);
                draw_text_utf8(g, flbls[k], fSmall, seg, sel ? t.text_primary : t.text_muted,
                    Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
                st->hits.push_back({seg, fids[k], 0});
            }
            y += 48.0f;
        }
        else if (tab == 2) {
            // === CHAT (100% pixel-aligned with ZERO overlap!) ===
            draw_text_utf8(g, "Conversations", fSec, RectF(contentX, y, contentW, 22), t.text_muted); y += 28.0f;
            draw_toggle_row("Conversation tabs", "Show open chats as tabs above the conversation.", st->s.conversation_tabs, "t_tabs");

            draw_text_utf8(g, "Attachments", fSec, RectF(contentX, y, contentW, 22), t.text_muted); y += 28.0f;
            draw_toggle_row("Parse PDF as image", "Parse PDF as image instead of text. Falls back to text for non-vision models.", st->s.parse_pdf_as_image, "t_pdf");
            draw_text_utf8(g, "PDF image DPI", fBold, RectF(contentX, y, contentW, 20), t.text_primary);
            draw_edit_box(st->edit_pdf_dpi, contentX, y + 24, contentW, 32);
            draw_text_utf8(g, "Pixels per inch each PDF page renders as. 108 is default; 216 fits dense tables.", fSmall, RectF(contentX, y + 60, contentW, 18), t.text_muted);
            y += 92.0f;

            draw_text_utf8(g, "While generating", fSec, RectF(contentX, y, contentW, 22), t.text_muted); y += 28.0f;
            draw_toggle_row("Show work in progress", "Expand the thought process and tool calls while generating, and fold again once done.", st->s.show_work_in_progress, "t_wip");
            draw_toggle_row("Disable automatic scroll", "Stop the view from following new content while messages stream.", st->s.disable_auto_scroll, "t_noscroll");

            draw_text_utf8(g, "Titles", fSec, RectF(contentX, y, contentW, 22), t.text_muted); y += 28.0f;
            draw_text_utf8(g, "Conversation title", fBold, RectF(contentX, y, contentW, 20), t.text_primary); y += 26.0f;

            auto draw_radio = [&](const std::string& label, bool sel, const std::string& id) {
                RectF rr(contentX, y, contentW, 24);
                Pen rp(sel ? t.text_primary : t.border_strong, sel ? 4.5f : 1.5f);
                g.DrawEllipse(&rp, contentX + 3.0f, y + 4.0f, 14.0f, 14.0f);
                draw_text_utf8(g, label, fReg, RectF(contentX + 26, y + 2, contentW - 30, 20), t.text_primary);
                st->hits.push_back({rr, id, 0});
                y += 28.0f;
            };
            draw_radio("Use first non-empty line for the conversation title", !st->s.generate_title_with_llm, "r_title_line");
            draw_radio("Generate title with LLM", st->s.generate_title_with_llm, "r_title_llm");
            y += 12.0f;
            draw_text_utf8(g, "LLM title generation prompt", fBold, RectF(contentX, y, contentW, 20), t.text_primary);
            draw_edit_box(st->edit_title_prompt, contentX, y + 24, contentW, 118);
            y += 156.0f;
        }
        else if (tab == 3) {
            // === MODELS ===
            draw_text_utf8(g, "Hugging Face", fSec, RectF(contentX, y, contentW, 22), t.text_muted); y += 28.0f;
            draw_toggle_row("Search Hugging Face models", "Let the search look for models on Hugging Face too, besides the suggested ones.", st->s.search_hf_models, "t_hf");

            RectF rInst(contentX, y, 220, 34);
            fill_round_rect(g, rInst.X, rInst.Y, rInst.Width, rInst.Height, 8, t.accent_blue);
            draw_text_utf8(g, "+ Easy Model Installer", fBold, rInst, Color(255, 255, 255, 255), Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
            st->hits.push_back({rInst, "open_inst", 0});
            y += 48.0f;

            draw_text_utf8(g, "Names", fSec, RectF(contentX, y, contentW, 22), t.text_muted); y += 28.0f;
            draw_text_utf8(g, "Model names", fBold, RectF(contentX, y, contentW, 20), t.text_primary); y += 24.0f;
            RectF dd(contentX, y, contentW, 34);
            fill_round_rect(g, dd.X, dd.Y, dd.Width, dd.Height, 8, t.bg_surface);
            stroke_round_rect(g, dd.X, dd.Y, dd.Width, dd.Height, 8, t.border);
            std::string cur_lbl = st->s.model_name_format == "detailed" ? "Detailed" : (st->s.model_name_format == "raw" ? "Raw" : "Short");
            draw_text_utf8(g, "T  " + cur_lbl, fReg, RectF(dd.X + 12, dd.Y, dd.Width - 36, dd.Height), t.text_primary, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentCenter);
            draw_text_utf8(g, "v", fSmall, RectF(dd.X + dd.Width - 28, dd.Y, 20, dd.Height), t.text_muted, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
            st->hits.push_back({dd, "dd_mname", 0});
            y += 42.0f;

            if (st->model_name_dropdown_open) {
                fill_round_rect(g, contentX, y, contentW, 96, 8, t.bg_surface);
                stroke_round_rect(g, contentX, y, contentW, 96, 8, t.border_strong);
                const char* opts[] = {"Short", "Detailed", "Raw"};
                const char* ids[]  = {"mn_short", "mn_detail", "mn_raw"};
                const char* vals[] = {"short", "detailed", "raw"};
                for (int k = 0; k < 3; ++k) {
                    RectF orow(contentX + 4, y + 4 + k * 30.0f, contentW - 8, 28);
                    if (st->s.model_name_format == vals[k]) fill_round_rect(g, orow.X, orow.Y, orow.Width, orow.Height, 6, t.bg_surface_active);
                    draw_text_utf8(g, opts[k], fReg, RectF(orow.X + 12, orow.Y, orow.Width - 32, orow.Height), t.text_primary, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentCenter);
                    if (st->s.model_name_format == vals[k]) draw_text_utf8(g, "✓", fBold, RectF(orow.X + orow.Width - 26, orow.Y, 20, orow.Height), t.text_primary, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
                    st->hits.push_back({orow, ids[k], 0});
                }
                y += 104.0f;
            }

            draw_toggle_row("Group models by family", "Group models into families (e.g. \"Qwen3.5\") in the model picker.", st->s.group_models_by_family, "t_group");
            draw_toggle_row("Show model modalities & capabilities in models selector", "Show vision, reasoning, and tool badges on model picker rows.", st->s.show_model_capabilities, "t_caps");

            draw_text_utf8(g, "Hardware & Offloading", fSec, RectF(contentX, y, contentW, 22), t.text_muted); y += 26.0f;
            RectF pcard(contentX, y, contentW, 64);
            fill_surface_rect(g, pcard.X, pcard.Y, pcard.Width, pcard.Height, 8, t.bg_surface, t);
            stroke_surface_rect(g, pcard.X, pcard.Y, pcard.Width, pcard.Height, 8, t.border, t);
            draw_text_utf8(g, st->hw.summary(), fBold, RectF(pcard.X + 12, pcard.Y + 8, pcard.Width - 196, 20), t.text_primary, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentNear, true);
            draw_text_utf8(g, "Tune GPU/RAM/CPU layer offloading, KV cache quant, MoE offload, threads & Vulkan flags.", fSmall,
                RectF(pcard.X + 12, pcard.Y + 29, pcard.Width - 196, 28), t.text_muted);
            RectF rPerfBtn(pcard.X + pcard.Width - 174, pcard.Y + 16, 162, 32);
            fill_surface_rect(g, rPerfBtn.X, rPerfBtn.Y, rPerfBtn.Width, rPerfBtn.Height, 6, t.accent_blue, t);
            draw_text_utf8(g, "Performance & Offload ->", fSmall, rPerfBtn, Color(255, 255, 255, 255), Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
            st->hits.push_back({rPerfBtn, "goto_perf", 0});
            y += 78.0f;
        }
        else if (tab == 4) {
            // === PERFORMANCE & OFFLOADING (GPU / RAM / CPU EXPERIMENTATION) ===
            RectF hwcard(contentX, y, contentW, 42);
            fill_surface_rect(g, hwcard.X, hwcard.Y, hwcard.Width, hwcard.Height, 8, t.bg_surface, t);
            stroke_surface_rect(g, hwcard.X, hwcard.Y, hwcard.Width, hwcard.Height, 8, t.border, t);
            draw_text_utf8(g, st->hw.summary() + "  ·  Click 'Apply & Restart Engine' after tweaking", fSmall,
                RectF(hwcard.X + 12, hwcard.Y + 12, hwcard.Width - 24, 20), t.text_secondary, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentNear, true);
            y += 52.0f;

            // 1-Click Offload & Speed Presets
            draw_text_utf8(g, "Quick Presets", fSec, RectF(contentX, y, contentW, 20), t.text_muted); y += 24.0f;
            struct PerfPreset { const char* id; const char* lbl; const char* sub; };
            static const PerfPreset presets[] = {
                {"perf_pre_auto",   "Auto Optimal",   "Full GPU + Polaris"},
                {"perf_pre_vram",   "Max VRAM Save",  "Q8 KV + Fit + 0 RAM"},
                {"perf_pre_hybrid", "Hybrid GPU+RAM", "20 GPU + KV in RAM"},
                {"perf_pre_cpu",    "CPU + RAM Only", "0 VRAM, all cores"},
            };
            float pw = (contentW - 18.0f) / 4.0f;
            for (int k = 0; k < 4; ++k) {
                RectF pr(contentX + k * (pw + 6.0f), y, pw, 44);
                fill_surface_rect(g, pr.X, pr.Y, pr.Width, pr.Height, 8, t.bg_surface, t);
                stroke_surface_rect(g, pr.X, pr.Y, pr.Width, pr.Height, 8, t.border_strong, t);
                draw_text_utf8(g, presets[k].lbl, fBold, RectF(pr.X + 6, pr.Y + 5, pr.Width - 12, 18), t.text_primary, Gdiplus::StringAlignmentCenter);
                draw_text_utf8(g, presets[k].sub, fSmall, RectF(pr.X + 6, pr.Y + 23, pr.Width - 12, 16), t.text_muted, Gdiplus::StringAlignmentCenter);
                st->hits.push_back({pr, presets[k].id, 0});
            }
            y += 58.0f;

            // Dedicated Experimental: Hyper-Engine card
            g.DrawLine(&divPen, contentX, y, contentX + contentW, y); y += 12.0f;
            {
                bool he_on = st->s.hyper_engine_experimental;
                fs::path he_exe = LlamaEngineManager::resolve_hyper_engine_exe(st->paths, st->s);
                std::error_code ec;
                bool he_exists = fs::exists(he_exe, ec);
                float card_h = he_on ? (st->hyper_probe_status.empty() ? 168.0f : 192.0f) : 78.0f;
                fill_stroke_surface_rect(g, contentX, y, contentW, card_h, 10, t.bg_surface, he_on ? t.accent_amber : t.border_strong, t, he_on ? 1.5f : 1.0f);
                draw_text_utf8(g, "Experimental — Hyper-Engine (Custom)", fSec, RectF(contentX + 12, y + 10, contentW - 130, 20), t.accent_amber);
                RectF rHeBadge(contentX + contentW - 114, y + 9, 102, 20);
                fill_stroke_surface_rect(g, rHeBadge.X, rHeBadge.Y, rHeBadge.Width, rHeBadge.Height, 6, t.bg_surface_active, t.accent_amber, t);
                draw_text_utf8(g, "EXPERIMENTAL", fSmall, rHeBadge, t.accent_amber, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);

                draw_text_utf8(g, "Enable Hyper-Engine", fBold, RectF(contentX + 12, y + 36, contentW - 72, 18), t.text_primary);
                draw_text_utf8(g, "Uses your custom hyper-optimized hyper-engine.exe (faster than llama.cpp; not guaranteed on all devices).",
                    fSmall, RectF(contentX + 12, y + 54, contentW - 72, 18), t.text_muted, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentNear, true);
                RectF rHeTog(contentX + contentW - 52, y + 40, 40, 24);
                draw_toggle_switch(g, rHeTog.X, rHeTog.Y, he_on, t);
                st->hits.push_back({rHeTog, "t_hyper_eng", 0});

                if (he_on) {
                    float py = y + 80.0f;
                    float bw2 = (contentW - 30.0f) * 0.5f;
                    RectF bAuto(contentX + 12, py, bw2, 28), bForce(contentX + 18 + bw2, py, bw2, 28);
                    bool is_force = (st->s.engine_backend == "hyper");
                    fill_stroke_surface_rect(g, bAuto.X, bAuto.Y, bAuto.Width, bAuto.Height, 6, !is_force ? t.accent_blue : t.bg_main, !is_force ? t.accent_blue : t.border, t);
                    draw_text_utf8(g, "Auto (Fallback to llama.cpp)", !is_force ? fBold : fSmall, bAuto, !is_force ? Color(255,255,255,255) : t.text_primary, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
                    st->hits.push_back({bAuto, "eng_auto", 0});
                    fill_stroke_surface_rect(g, bForce.X, bForce.Y, bForce.Width, bForce.Height, 6, is_force ? t.accent_amber : t.bg_main, is_force ? t.accent_amber : t.border, t);
                    draw_text_utf8(g, "Force Hyper-Engine", is_force ? fBold : fSmall, bForce, is_force ? Color(255,255,255,255) : t.text_primary, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
                    st->hits.push_back({bForce, "eng_hyper", 0});

                    float ry = py + 38.0f;
                    std::string ptxt = he_exists ? ("Found: " + wide_to_utf8(he_exe.wstring())) : "hyper-engine.exe not found — click Locate...";
                    draw_text_utf8(g, ptxt, fSmall, RectF(contentX + 12, ry + 5, contentW - 208, 18), he_exists ? t.accent_green : t.accent_amber,
                        Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentCenter, true);
                    RectF rLoc(contentX + contentW - 188, ry, 84, 28), rPrb(contentX + contentW - 96, ry, 84, 28);
                    fill_stroke_surface_rect(g, rLoc.X, rLoc.Y, rLoc.Width, rLoc.Height, 6, t.bg_surface_active, t.border, t);
                    draw_text_utf8(g, "Locate...", fSmall, rLoc, t.text_primary, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
                    st->hits.push_back({rLoc, "he_locate", 0});
                    fill_stroke_surface_rect(g, rPrb.X, rPrb.Y, rPrb.Width, rPrb.Height, 6, t.bg_surface_active, t.border, t);
                    draw_text_utf8(g, "Test Probe", fSmall, rPrb, t.accent_blue, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
                    st->hits.push_back({rPrb, "he_probe", 0});

                    if (!st->hyper_probe_status.empty()) {
                        bool okp = st->hyper_probe_status.rfind("PASS:", 0) == 0;
                        draw_text_utf8(g, st->hyper_probe_status, fSmall, RectF(contentX + 12, ry + 34, contentW - 24, 18),
                            okp ? t.accent_green : t.accent_amber, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentCenter, true);
                    }
                }
                y += card_h + 14.0f;
            }

            // Section 1: GPU / RAM / CPU Offloading
            g.DrawLine(&divPen, contentX, y, contentX + contentW, y); y += 12.0f;
            draw_text_utf8(g, "1. GPU / RAM / CPU Offloading", fSec, RectF(contentX, y, contentW, 20), t.accent_blue); y += 26.0f;

            draw_pill_row("Compute Backend (--device)", "Choose pure GPU VRAM, split GPU+RAM hybrid, or pure CPU + System RAM.",
                {{"dev_vk", "GPU (Vulkan)"}, {"dev_hyb", "Hybrid (GPU + RAM)"}, {"dev_cpu", "CPU + RAM Only"}},
                st->s.offload_device == "cpu" ? "dev_cpu" : (st->s.offload_device == "hybrid" ? "dev_hyb" : "dev_vk"));

            // Specific Device Selector (dGPU / iGPU / Multi-GPU / CPU)
            draw_text_utf8(g, "Target Compute Device (dGPU / iGPU / Multi-GPU / CPU)", fBold, RectF(contentX, y, contentW, 18), t.text_primary);
            draw_text_utf8(g, "Pin Main Engine to a specific GPU, integrated GPU, all GPUs, or pure CPU.", fSmall, RectF(contentX, y + 19, contentW, 16), t.text_muted);
            {
                std::vector<std::pair<std::string, std::string>> dbtns;
                dbtns.push_back({"auto", "Auto"});
                for (const auto& cd : st->hw.devices) {
                    if (dbtns.size() >= 5) break;
                    dbtns.push_back({cd.id, cd.is_cpu ? "CPU" : (cd.id + (cd.is_integrated ? " (iGPU)" : " (GPU)"))});
                }
                if (st->hw.devices.size() >= 3) dbtns.push_back({"all", "All GPUs"});
                float dw = (contentW - 6.0f * (float)(dbtns.size() - 1)) / (float)dbtns.size();
                for (size_t k = 0; k < dbtns.size(); ++k) {
                    RectF r(contentX + k * (dw + 6.0f), y + 38, dw, 28);
                    bool sel = (st->s.preferred_device == dbtns[k].first);
                    fill_surface_rect(g, r.X, r.Y, r.Width, r.Height, 6, sel ? t.accent_blue : t.bg_surface, t);
                    stroke_surface_rect(g, r.X, r.Y, r.Width, r.Height, 6, sel ? t.accent_blue : t.border, t);
                    draw_text_utf8(g, dbtns[k].second, fSmall, r, sel ? Color(255,255,255,255) : t.text_primary,
                        Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter, true);
                    st->hits.push_back({r, "pick_dev", (int)k, dbtns[k].first});
                }
            }
            y += 76.0f;

            draw_pill_row("Multi-GPU Split Mode (--split-mode)", "How llama.cpp distributes layers across multiple GPUs when using All GPUs.",
                {{"split_layer", "Layer (Default)"}, {"split_row", "Row (Tensor)"}, {"split_none", "None (Single GPU)"}},
                st->s.split_mode == "row" ? "split_row" : (st->s.split_mode == "none" ? "split_none" : "split_layer"));

            draw_text_utf8(g, "GPU Offload Layers (-ngl)", fBold, RectF(contentX, y, contentW, 18), t.text_primary);
            draw_text_utf8(g, "Layers in GPU VRAM; remaining layers automatically spill to CPU + System RAM (99 = all on GPU).", fSmall, RectF(contentX, y + 19, contentW, 16), t.text_muted);
            draw_edit_box(st->edit_perf_ngl, contentX, y + 38, 86, 30);
            {
                const int nvals[] = {0, 12, 20, 28, 99};
                const char* nlbls[] = {"0 (CPU)", "12", "20", "28", "99 (All)"};
                float bx = contentX + 94.0f;
                float bw = (contentW - 94.0f - 24.0f) / 5.0f;
                for (int k = 0; k < 5; ++k) {
                    RectF r(bx + k * (bw + 6.0f), y + 38, bw, 30);
                    bool sel = (st->s.gpu_layers == nvals[k]);
                    fill_surface_rect(g, r.X, r.Y, r.Width, r.Height, 6, sel ? t.accent_blue : t.bg_surface, t);
                    stroke_surface_rect(g, r.X, r.Y, r.Width, r.Height, 6, sel ? t.accent_blue : t.border, t);
                    draw_text_utf8(g, nlbls[k], fSmall, r, sel ? Color(255, 255, 255, 255) : t.text_primary, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
                    st->hits.push_back({r, "set_ngl", nvals[k]});
                }
            }
            y += 80.0f;

            draw_toggle_row("Offload KV Cache to GPU VRAM (-kvo / -nkvo)", "ON = fast VRAM KV cache. Turn OFF (-nkvo) to keep context cache in System RAM so larger models fit.", st->s.kv_offload_gpu, "t_kvo");
            draw_toggle_row("Offload host tensor ops to GPU (--op-offload)", "ON = faster GPU compute for host tensors. Turn OFF (--no-op-offload) to execute host ops on CPU.", st->s.op_offload_gpu, "t_opo");
            draw_toggle_row("Auto-fit layers & context to VRAM (--fit)", "ON = llama.cpp automatically spills layers to RAM to prevent OOM. OFF = exact manual control.", st->s.fit_vram, "t_fit");

            draw_text_utf8(g, "MoE Expert CPU Offload (--n-cpu-moe / --cpu-moe)", fBold, RectF(contentX, y, contentW, 18), t.text_primary);
            draw_text_utf8(g, "For Mixture-of-Experts models: 0 = GPU, N = first N MoE layers in RAM, -1 = ALL experts in RAM.", fSmall, RectF(contentX, y + 19, contentW, 16), t.text_muted);
            draw_edit_box(st->edit_perf_moe, contentX, y + 38, 86, 30);
            {
                const int mvals[] = {0, 8, 16, -1};
                const char* mlbls[] = {"0 (Off)", "8 layers", "16 layers", "-1 (All RAM)"};
                float bx = contentX + 94.0f;
                float bw = (contentW - 94.0f - 18.0f) / 4.0f;
                for (int k = 0; k < 4; ++k) {
                    RectF r(bx + k * (bw + 6.0f), y + 38, bw, 30);
                    bool sel = (st->s.cpu_moe_layers == mvals[k]);
                    fill_surface_rect(g, r.X, r.Y, r.Width, r.Height, 6, sel ? t.accent_blue : t.bg_surface, t);
                    stroke_surface_rect(g, r.X, r.Y, r.Width, r.Height, 6, sel ? t.accent_blue : t.border, t);
                    draw_text_utf8(g, mlbls[k], fSmall, r, sel ? Color(255, 255, 255, 255) : t.text_primary, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
                    st->hits.push_back({r, "set_moe", mvals[k]});
                }
            }
            y += 80.0f;

            draw_text_utf8(g, "Custom Tensor Offload Override (-ot)", fBold, RectF(contentX, y, contentW, 18), t.text_primary);
            draw_text_utf8(g, "Optional regex to force specific tensors onto CPU/RAM (e.g. blk\\..*\\.ffn_.*=CPU).", fSmall, RectF(contentX, y + 19, contentW, 16), t.text_muted);
            draw_edit_box(st->edit_perf_ot, contentX, y + 38, contentW, 30);
            y += 80.0f;

            // Section 2: Memory & KV Cache Quantization
            g.DrawLine(&divPen, contentX, y, contentX + contentW, y); y += 12.0f;
            draw_text_utf8(g, "2. Memory & KV Cache", fSec, RectF(contentX, y, contentW, 20), t.accent_blue); y += 26.0f;

            draw_pill_row("KV Cache Precision (-ctk / -ctv)", "q8_0 cuts context VRAM/RAM ~50% with near-zero quality loss; q4_0 cuts ~75% for huge contexts.",
                {{"kv_f16", "f16 (Lossless)"}, {"kv_q8", "q8_0 (Save 50%)"}, {"kv_q4", "q4_0 (Save 75%)"}},
                st->s.kv_cache_type == "q8_0" ? "kv_q8" : (st->s.kv_cache_type == "q4_0" ? "kv_q4" : "kv_f16"));

            draw_pill_row("Model Load Mode (--load-mode)", "dio = fastest direct load & low RAM; mmap = OS page cache; mlock = pin in RAM (avoid on 8GB RAM).",
                {{"lm_dio", "dio (Fast)"}, {"lm_mmap", "mmap"}, {"lm_mlock", "mlock"}, {"lm_auto", "auto"}},
                st->s.load_mode == "mmap" ? "lm_mmap" : (st->s.load_mode == "mlock" ? "lm_mlock" : (st->s.load_mode == "auto" ? "lm_auto" : "lm_dio")));

            draw_text_utf8(g, "RAM Prompt Cache (-cram MiB)", fBold, RectF(contentX, y, contentW, 18), t.text_primary);
            draw_text_utf8(g, "0 disables RAM prompt cache (saves up to 256 MB RAM; auto-0 in Hyper Mode).", fSmall, RectF(contentX, y + 19, contentW, 16), t.text_muted);
            draw_edit_box(st->edit_perf_cram, contentX, y + 38, 86, 30);
            {
                const int cvals[] = {0, 256, 512, 1024};
                const char* clbls[] = {"0 (Off)", "256 MB", "512 MB", "1024 MB"};
                float bx = contentX + 94.0f;
                float bw = (contentW - 94.0f - 18.0f) / 4.0f;
                for (int k = 0; k < 4; ++k) {
                    RectF r(bx + k * (bw + 6.0f), y + 38, bw, 30);
                    bool sel = (st->s.cache_ram_mb == cvals[k]);
                    fill_surface_rect(g, r.X, r.Y, r.Width, r.Height, 6, sel ? t.accent_blue : t.bg_surface, t);
                    stroke_surface_rect(g, r.X, r.Y, r.Width, r.Height, 6, sel ? t.accent_blue : t.border, t);
                    draw_text_utf8(g, clbls[k], fSmall, r, sel ? Color(255, 255, 255, 255) : t.text_primary, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
                    st->hits.push_back({r, "set_cram", cvals[k]});
                }
            }
            y += 78.0f;
            draw_toggle_row("Auto-sleep engine after 5 min idle", "Unloads buffers when idle to free RAM/VRAM, waking automatically on your next message.", st->s.engine_sleep_idle, "t_sleep");

            // Section 3: CPU Threading, Batching & Scheduling
            g.DrawLine(&divPen, contentX, y, contentX + contentW, y); y += 12.0f;
            draw_text_utf8(g, "3. CPU Threading, Batching & Scheduling", fSec, RectF(contentX, y, contentW, 20), t.accent_blue); y += 26.0f;

            float qw = (contentW - 24.0f) / 4.0f;
            draw_text_utf8(g, "Gen Threads (-t, 0=auto)", fSmall, RectF(contentX, y, qw, 18), t.text_muted);
            draw_text_utf8(g, "Batch Threads (-tb)", fSmall, RectF(contentX + (qw + 8), y, qw, 18), t.text_muted);
            draw_text_utf8(g, "Batch Size (-b)", fSmall, RectF(contentX + 2 * (qw + 8), y, qw, 18), t.text_muted);
            draw_text_utf8(g, "Micro-Batch (-ub)", fSmall, RectF(contentX + 3 * (qw + 8), y, qw, 18), t.text_muted);
            draw_edit_box(st->edit_perf_threads, contentX, y + 20, qw, 30);
            draw_edit_box(st->edit_perf_tbatch,  contentX + (qw + 8), y + 20, qw, 30);
            draw_edit_box(st->edit_perf_batch,   contentX + 2 * (qw + 8), y + 20, qw, 30);
            draw_edit_box(st->edit_perf_ubatch,  contentX + 3 * (qw + 8), y + 20, qw, 30);
            y += 64.0f;

            draw_pill_row("Flash Attention (-fa)", "Reduces VRAM bandwidth and speeds up long prompts.",
                {{"fa_on", "on (Fastest)"}, {"fa_auto", "auto"}, {"fa_off", "off"}},
                st->s.flash_attn == "auto" ? "fa_auto" : (st->s.flash_attn == "off" ? "fa_off" : "fa_on"));

            draw_pill_row("Engine Priority (--prio)", "Higher thread priority reduces jitter while multitasking.",
                {{"p_low", "Low (-1)"}, {"p_norm", "Normal (0)"}, {"p_med", "Medium (1)"}, {"p_high", "High (2)"}},
                st->s.cpu_priority == -1 ? "p_low" : (st->s.cpu_priority == 0 ? "p_norm" : (st->s.cpu_priority == 1 ? "p_med" : "p_high")),
                "set_prio", {-1, 0, 1, 2});

            draw_pill_row("CPU Polling (--poll)", "0 = 0% idle CPU wait; higher values trade CPU usage for slightly lower token latency.",
                {{"pl_0", "0 (Quiet)"}, {"pl_25", "25"}, {"pl_50", "50 (Default)"}, {"pl_100", "100 (Spin)"}},
                st->s.cpu_poll == 0 ? "pl_0" : (st->s.cpu_poll <= 25 ? "pl_25" : (st->s.cpu_poll <= 50 ? "pl_50" : "pl_100")),
                "set_poll", {0, 25, 50, 100});

            // Section 4: Vulkan Driver Flags & Speculative Decoding
            g.DrawLine(&divPen, contentX, y, contentX + contentW, y); y += 12.0f;
            draw_text_utf8(g, "4. Vulkan Driver & Speculative Decoding", fSec, RectF(contentX, y, contentW, 20), t.accent_blue); y += 26.0f;

            draw_toggle_row("Auto-optimize Vulkan flags for detected GPU", "Automatically enables Polaris Turbo Vulkan flags on RX 580/570/480. Toggling any flag below switches to Manual.", st->s.auto_optimize_hw, "t_autohw");
            bool eff_gfx = st->s.auto_optimize_hw ? st->hw.is_amd_polaris : st->s.vk_allow_graphics_queue;
            bool eff_8b  = st->s.auto_optimize_hw ? st->hw.is_amd_polaris : st->s.vk_avoid_8bit_vectors;
            bool eff_asy = st->s.auto_optimize_hw ? st->hw.is_amd_polaris : st->s.vk_async_transfer;
            bool eff_nma = st->s.auto_optimize_hw ? st->hw.is_amd_polaris : st->s.vk_disable_multi_add;
            draw_toggle_row("GGML_VK_ALLOW_GRAPHICS_QUEUE", "Allows Vulkan compute work on the graphics queue (major Polaris speedup).", eff_gfx, "t_vk_gfx");
            draw_toggle_row("GGML_VK_AVOID_8BIT_VECTORS", "Avoids slow 8-bit integer vector shaders on GCN4/Polaris GPUs.", eff_8b, "t_vk_8b");
            draw_toggle_row("GGML_VK_ASYNC_USE_TRANSFER_QUEUE", "Overlaps PCIe/DMA transfers asynchronously.", eff_asy, "t_vk_asy");
            draw_toggle_row("GGML_VK_DISABLE_MULTI_ADD", "Disables fused multi-add shaders that stall older AMD Vulkan drivers.", eff_nma, "t_vk_nma");

            draw_pill_row("Speculative Decoding (--spec-type)", "Zero-VRAM lossless n-gram drafting accelerates code edits and repetition.",
                {{"sp_nmod", "ngram-mod"}, {"sp_nsimp", "ngram-simple"}, {"sp_ncach", "ngram-cache"}, {"sp_none", "Off"}},
                st->s.spec_type == "ngram-simple" ? "sp_nsimp" : (st->s.spec_type == "ngram-cache" ? "sp_ncach" : (st->s.spec_type == "none" ? "sp_none" : "sp_nmod")));

            // Live CLI Launch Preview Box
            draw_text_utf8(g, "Live Engine Launch Command Preview", fBold, RectF(contentX, y, contentW, 20), t.text_primary); y += 22.0f;
            std::string cmd_prev = LlamaEngineManager::build_launch_preview(st->paths, st->s, st->hw);
            fill_surface_rect(g, contentX, y, contentW, 88, 8, t.bg_code, t);
            stroke_surface_rect(g, contentX, y, contentW, 88, 8, t.border, t);
            draw_text_utf8(g, cmd_prev, fMono, RectF(contentX + 10, y + 8, contentW - 20, 72), t.accent_green);
            y += 98.0f;
        }
        else if (tab == 5) {
            // === AGENT & TOOLS ===
            draw_text_utf8(g, "1. Computer Use", fSec, RectF(contentX, y, contentW, 22), t.accent_blue); y += 26.0f;
            draw_toggle_row("Enable Computer Use", "Allows AI to read/write files and run commands on this PC based on the mode below.", st->s.computer_use_enabled, "t_cu");

            struct CuMode { const char* id; const char* val; const char* title; const char* sub; };
            static const CuMode modes[] = {
                {"cu_turbo",  "turbo",          "Turbo",          "Full PC access, auto-runs"},
                {"cu_req",    "request_review", "Request Review", "Full PC, asks before running"},
                {"cu_cturbo", "closed_turbo",   "Closed Turbo",   "Workspace only, auto-runs"},
                {"cu_creq",   "closed_request", "Closed Request", "Workspace only + asks review"},
            };
            float cw = (contentW - 10.0f) * 0.5f;
            for (int k = 0; k < 4; ++k) {
                float cx = contentX + (k % 2) * (cw + 10.0f);
                float cy = y + (k / 2) * 52.0f;
                RectF mr(cx, cy, cw, 44);
                bool sel = (st->s.computer_use_mode == modes[k].val);
                fill_round_rect(g, mr.X, mr.Y, mr.Width, mr.Height, 8, sel ? t.bg_surface_active : t.bg_surface);
                stroke_round_rect(g, mr.X, mr.Y, mr.Width, mr.Height, 8, sel ? t.accent_blue : t.border, sel ? 1.5f : 1.0f);
                draw_text_utf8(g, modes[k].title, fBold, RectF(mr.X + 10, mr.Y + 5, mr.Width - 20, 18), t.text_primary);
                draw_text_utf8(g, modes[k].sub, fSmall, RectF(mr.X + 10, mr.Y + 23, mr.Width - 20, 16), t.text_muted);
                st->hits.push_back({mr, modes[k].id, 0});
            }
            y += 112.0f;

            draw_text_utf8(g, "Workspace Folder (for Closed Turbo / Closed Request)", fBold, RectF(contentX, y, contentW, 18), t.text_primary);
            draw_edit_box(st->edit_ws_dir, contentX, y + 22, contentW - 96, 32);
            RectF rBr(contentX + contentW - 88, y + 22, 88, 32);
            fill_round_rect(g, rBr.X, rBr.Y, rBr.Width, rBr.Height, 8, t.bg_surface_active);
            draw_text_utf8(g, "Browse...", fSmall, rBr, t.text_primary, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
            st->hits.push_back({rBr, "browse_ws", 0});
            y += 66.0f;

            draw_text_utf8(g, "Allowed Specific Files (optional CSV; blank = whole workspace)", fBold, RectF(contentX, y, contentW, 18), t.text_primary);
            draw_edit_box(st->edit_allowed, contentX, y + 22, contentW, 32);
            y += 64.0f;

            // Git Worktrees quick panel (shows automatically if workspace is a git repo)
            if (!st->wt_cached) {
                st->worktrees = list_git_worktrees(st->s.workspace_dir);
                st->git_branch = detect_git_branch(st->s.workspace_dir);
                st->wt_cached = true;
            }
            if (!st->worktrees.empty()) {
                fill_stroke_surface_rect(g, contentX, y, contentW, 64, 8, t.bg_surface, t.border, t);
                draw_icon(g, "branch", contentX + 10, y + 9, 15, t.accent_blue);
                draw_text_utf8(g, "Git Worktrees (" + std::to_string(st->worktrees.size()) + ")", fBold, RectF(contentX + 30, y + 7, 220, 18), t.text_primary);
                RectF rNewWt(contentX + contentW - 122, y + 5, 112, 22);
                fill_surface_rect(g, rNewWt.X, rNewWt.Y, rNewWt.Width, rNewWt.Height, 6, t.accent_blue, t);
                draw_text_utf8(g, "+ New Worktree", fSmall, rNewWt, Color(255, 255, 255, 255), Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
                st->hits.push_back({rNewWt, "wt_new", 0});
                float wx = contentX + 10;
                for (int k = 0; k < (int)st->worktrees.size() && wx + 90 < contentX + contentW - 10; ++k) {
                    const auto& wt = st->worktrees[k];
                    float ww = std::min(148.0f, measure_text_width(g, wt.branch, fSmall) + 22.0f);
                    RectF wb(wx, y + 32, ww, 24);
                    fill_stroke_surface_rect(g, wb.X, wb.Y, wb.Width, wb.Height, 6,
                        wt.is_current ? t.bg_surface_active : t.bg_main,
                        wt.is_current ? t.accent_blue : t.border, t);
                    draw_text_utf8(g, wt.branch, fSmall, wb, wt.is_current ? t.accent_blue : t.text_primary,
                        Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter, true);
                    st->hits.push_back({wb, "wt_switch", k, wt.path});
                    wx += ww + 6.0f;
                }
                y += 74.0f;
            }

            g.DrawLine(&divPen, contentX, y, contentX + contentW, y); y += 16.0f;
            draw_text_utf8(g, "2. Skills (Antigravity-Style · Strictly On-Demand)", fSec, RectF(contentX, y, contentW, 22), t.accent_blue); y += 26.0f;
            draw_toggle_row("Enable /skill commands", "AI reads ZERO skills by default. Only when you type /skillname does it load that skill.", st->s.skills_enabled, "t_skills");

            // Install toolbar: .md / .zip / .rar, Folder, + New, Open Folder
            {
                RectF rInstF(contentX, y, 174, 30);
                RectF rInstD(contentX + 182, y, 118, 30);
                RectF rNewSk(contentX + 308, y, 74, 30);
                RectF rOpenSk(contentX + 390, y, 112, 30);
                fill_stroke_surface_rect(g, rInstF.X, rInstF.Y, rInstF.Width, rInstF.Height, 7, t.accent_blue, t.accent_blue, t);
                draw_text_utf8(g, "Install (.md / .zip / .rar)", fSmall, rInstF, Color(255,255,255,255), Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
                st->hits.push_back({rInstF, "inst_sk_file", 0});
                fill_stroke_surface_rect(g, rInstD.X, rInstD.Y, rInstD.Width, rInstD.Height, 7, t.bg_surface_active, t.border, t);
                draw_text_utf8(g, "Install Folder", fSmall, rInstD, t.text_primary, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
                st->hits.push_back({rInstD, "inst_sk_dir", 0});
                fill_stroke_surface_rect(g, rNewSk.X, rNewSk.Y, rNewSk.Width, rNewSk.Height, 7, t.bg_surface_active, t.border, t);
                draw_text_utf8(g, "+ New", fSmall, rNewSk, t.text_primary, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
                st->hits.push_back({rNewSk, "new_sk", 0});
                fill_stroke_surface_rect(g, rOpenSk.X, rOpenSk.Y, rOpenSk.Width, rOpenSk.Height, 7, t.bg_surface_active, t.border, t);
                draw_text_utf8(g, "Open Folder", fSmall, rOpenSk, t.text_primary, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
                st->hits.push_back({rOpenSk, "open_sk", 0});
                y += 36.0f;
            }
            draw_text_utf8(g, "Drag & drop any .md file, skill folder, .zip, or .rar onto this window to install.", fSmall, RectF(contentX, y, contentW, 18), t.text_muted);
            y += 22.0f;
            if (!st->skill_status.empty()) {
                draw_text_utf8(g, st->skill_status, fSmall, RectF(contentX, y, contentW, 18),
                    st->skill_status_ok ? t.accent_green : t.accent_amber, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentCenter, true);
                y += 22.0f;
            }

            auto sks = list_skill_names(st->paths.skills_dir);
            for (const auto& sname : sks) {
                bool is_dir = is_folder_skill(st->paths.skills_dir, sname);
                std::string desc = peek_skill_summary(st->paths.skills_dir, sname);
                RectF sr(contentX, y, contentW, 34);
                fill_stroke_surface_rect(g, sr.X, sr.Y, sr.Width, sr.Height, 7, t.bg_surface, t.border, t);
                std::string lbl = "/" + sname + (is_dir ? "  [Folder]" : "  [.md]");
                draw_text_utf8(g, lbl, fBold, RectF(sr.X + 10, sr.Y, 170, sr.Height), t.text_primary, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentCenter, true);
                if (!desc.empty()) {
                    draw_text_utf8(g, desc, fSmall, RectF(sr.X + 184, sr.Y, sr.Width - 224, sr.Height), t.text_muted, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentCenter, true);
                }
                RectF rDel(sr.X + sr.Width - 32, sr.Y + 6, 24, 22);
                draw_text_utf8(g, "×", fBold, rDel, t.accent_red, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
                st->hits.push_back({rDel, "del_sk", 0, sname});
                y += 38.0f;
            }
            y += 10.0f;

            g.DrawLine(&divPen, contentX, y, contentX + contentW, y); y += 16.0f;
            draw_text_utf8(g, "3. Swarming (Lead + Multi-Model Sub-Agents)", fSec, RectF(contentX, y, contentW, 22), t.accent_blue); y += 26.0f;
            draw_toggle_row("Enable Swarming", "Lead model can delegate parallel or DAG wave tasks to specialized sub-agents (Smart VRAM pool prevents OOM).", st->s.swarming_enabled, "t_swarm");
            draw_pill_row("Max Parallel Workers", "Concurrent slots allocated on the worker pool (auto Q8 KV cuts multi-slot VRAM ~50%).",
                {{"sw_2", "2"}, {"sw_3", "3"}, {"sw_4", "4"}},
                st->s.swarm_max_workers <= 2 ? "sw_2" : (st->s.swarm_max_workers == 3 ? "sw_3" : "sw_4"),
                "set_swarm_workers", {2, 3, 4});
            draw_pill_row("Routing Mode", "How Swarm picks models when Lead omits an explicit model.",
                {{"swarm_mode_auto", "Auto (Smart Tier)"}, {"swarm_mode_speed", "Max Speed (Smallest)"}, {"swarm_mode_quality", "Max Quality (Lead)"}},
                st->s.swarm_mode == "speed" ? "swarm_mode_speed" : (st->s.swarm_mode == "quality" ? "swarm_mode_quality" : "swarm_mode_auto"));
            draw_toggle_row("Auto-append Verifier wave on coding tasks", "Instructs Lead to add a final smart Verifier wave depending on all Coder agents.", st->s.swarm_auto_verify, "t_swarm_verify");

            g.DrawLine(&divPen, contentX, y, contentX + contentW, y); y += 16.0f;
            draw_text_utf8(g, "4. Experimental — Code Pager (4K–8K Large Projects)", fSec, RectF(contentX, y, contentW - 110, 22), t.accent_amber);
            RectF rExpBadge(contentX + contentW - 102, y + 1, 102, 20);
            fill_surface_rect(g, rExpBadge.X, rExpBadge.Y, rExpBadge.Width, rExpBadge.Height, 6, t.bg_surface_active, t);
            stroke_surface_rect(g, rExpBadge.X, rExpBadge.Y, rExpBadge.Width, rExpBadge.Height, 6, t.accent_amber, t);
            draw_text_utf8(g, "EXPERIMENTAL", fSmall, rExpBadge, t.accent_amber, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
            y += 28.0f;

            draw_toggle_row("Enable Code Pager [Experimental]", "Replaces full-file reads/writes with AST-lite maps, skeletons, symbol zoom, search, and surgical patches for 4K–8K models.", st->s.code_pager_enabled, "t_code_pager");
            draw_toggle_row("Auto-mask old tool outputs", "Compresses prior tool responses to 1-line summaries inside multi-turn loops to preserve context window.", st->s.code_pager_auto_mask, "t_cp_mask");
            draw_pill_row("Capsule Token Budget", "Max token budget per Code Pager response (Auto uses 30% of context size, clamped 900–3200).",
                {{"cp_auto", "Auto (30% ctx)"}, {"cp_1024", "1024"}, {"cp_2048", "2048"}, {"cp_3072", "3072"}},
                st->s.code_pager_budget_tokens == 1024 ? "cp_1024" : (st->s.code_pager_budget_tokens == 2048 ? "cp_2048" : (st->s.code_pager_budget_tokens == 3072 ? "cp_3072" : "cp_auto")),
                "set_cp_budget", {0, 1024, 2048, 3072});
            if (!st->s.computer_use_enabled) {
                draw_text_utf8(g, "Requires Computer Use enabled to access workspace files.", fSmall, RectF(contentX, y, contentW, 18), t.accent_amber);
                y += 24.0f;
            }
        }
        else if (tab == 6) {
            // === MCP (1-Click Gallery + JSON Paste + Custom) ===
            if (!st->mcp_add_view) {
                draw_toggle_row("Web Access", "Real-time web search & fetch (no API key; auto-disabled offline).", st->s.web_access_enabled, "t_web");
                draw_toggle_row("Enable MCP Servers", "Expose connected MCP tools to the AI agent.", st->s.mcp_enabled, "t_mcp");

                {
                    std::string mstat;
                    { std::lock_guard<std::mutex> lk(st->async_st->mu); mstat = st->async_st->mcp_status; }
                    RectF rPaste(contentX, y, 138, 30), rCust(contentX + 146, y, 126, 30);
                    fill_stroke_surface_rect(g, rPaste.X, rPaste.Y, rPaste.Width, rPaste.Height, 7, t.accent_blue, t.accent_blue, t);
                    draw_text_utf8(g, "Paste JSON Config", fSmall, rPaste, Color(255, 255, 255, 255), Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
                    st->hits.push_back({rPaste, "mcp_paste_json", 0});
                    fill_stroke_surface_rect(g, rCust.X, rCust.Y, rCust.Width, rCust.Height, 7, t.bg_surface_active, t.border, t);
                    draw_text_utf8(g, "+ Custom Server", fSmall, rCust, t.text_primary, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
                    st->hits.push_back({rCust, "mcp_add", 0});
                    bool has_npx = has_cli_tool(L"npx.cmd") || has_cli_tool(L"npx");
                    bool has_uvx = has_cli_tool(L"uvx.exe");
                    std::string rt = std::string("npx ") + (has_npx ? "✓" : "missing") + "  ·  uvx " + (has_uvx ? "✓" : "missing");
                    draw_text_utf8(g, rt, fSmall, RectF(contentX + 280, y, contentW - 280, 30), t.text_muted,
                        Gdiplus::StringAlignmentFar, Gdiplus::StringAlignmentCenter);
                    y += 38.0f;
                    if (!mstat.empty()) {
                        draw_text_utf8(g, mstat, fSmall, RectF(contentX, y, contentW, 20), t.accent_green, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentCenter, true);
                        y += 22.0f;
                    }
                }

                if (!st->s.mcp_servers.empty()) {
                    y += 4.0f;
                    draw_text_utf8(g, "Configured (" + std::to_string(st->s.mcp_servers.size()) + ")", fBold, RectF(contentX, y, contentW, 18), t.text_primary);
                    y += 22.0f;
                    for (int k = 0; k < (int)st->s.mcp_servers.size(); ++k) {
                        const auto& mc = st->s.mcp_servers[k];
                        RectF row(contentX, y, contentW, 48);
                        fill_stroke_surface_rect(g, row.X, row.Y, row.Width, row.Height, 8, t.bg_surface, mc.enabled ? t.border : t.bg_surface_active, t);
                        std::string tag = mc.is_local_stdio ? " [LOCAL]" : " [HTTP]";
                        draw_text_utf8(g, mc.name + tag, fBold, RectF(row.X + 12, row.Y + 5, row.Width - 208, 18), mc.enabled ? t.text_primary : t.text_muted, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentNear, true);
                        std::string sub = mc.is_local_stdio ? (mc.command + " " + mc.args) : mc.url;
                        std::string cs = McpToolCache::instance().get_status(mc.name);
                        if (!cs.empty()) sub = cs + "  ·  " + sub;
                        draw_text_utf8(g, sub, fSmall, RectF(row.X + 12, row.Y + 25, row.Width - 208, 16), t.text_muted, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentNear, true);
                        RectF rTest(row.X + row.Width - 186, row.Y + 10, 52, 26);
                        RectF rTog(row.X + row.Width - 128, row.Y + 10, 52, 26);
                        RectF rDel(row.X + row.Width - 70, row.Y + 10, 58, 26);
                        fill_surface_rect(g, rTest.X, rTest.Y, rTest.Width, rTest.Height, 6, t.bg_surface_active, t);
                        draw_text_utf8(g, "Test", fSmall, rTest, t.accent_blue, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
                        st->hits.push_back({rTest, "mcp_test", k});
                        fill_surface_rect(g, rTog.X, rTog.Y, rTog.Width, rTog.Height, 6, mc.enabled ? t.accent_green : t.bg_surface_active, t);
                        draw_text_utf8(g, mc.enabled ? "On" : "Off", fSmall, rTog, mc.enabled ? Color(255,255,255,255) : t.text_muted, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
                        st->hits.push_back({rTog, "mcp_toggle", k});
                        fill_surface_rect(g, rDel.X, rDel.Y, rDel.Width, rDel.Height, 6, t.accent_red, t);
                        draw_text_utf8(g, "Remove", fSmall, rDel, Color(255,255,255,255), Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
                        st->hits.push_back({rDel, "mcp_del", k});
                        y += 54.0f;
                    }
                }

                g.DrawLine(&divPen, contentX, y + 6, contentX + contentW, y + 6); y += 16.0f;
                draw_text_utf8(g, "1-Click MCP Gallery", fBold, RectF(contentX, y, contentW, 20), t.accent_blue); y += 24.0f;
                auto cat = curated_mcp_catalog(st->s.workspace_dir, wide_to_utf8(st->paths.data_dir.wstring()));
                float cw2 = (contentW - 10.0f) * 0.5f;
                for (size_t k = 0; k < cat.size(); ++k) {
                    float rx = contentX + (k % 2) * (cw2 + 10.0f);
                    float ry = y + (float)(k / 2) * 66.0f;
                    RectF card(rx, ry, cw2, 58);
                    bool added = false;
                    for (const auto& cur : st->s.mcp_servers) if (cur.name == cat[k].name) { added = true; break; }
                    fill_stroke_surface_rect(g, card.X, card.Y, card.Width, card.Height, 8, t.bg_surface, added ? t.accent_green : t.border, t);
                    std::string tag = cat[k].transport == "stdio" ? (cat[k].works_offline ? " · Local" : " · Stdio") : " · HTTP";
                    draw_text_utf8(g, cat[k].name + tag, fBold, RectF(card.X + 10, card.Y + 6, card.Width - 78, 18), t.text_primary, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentNear, true);
                    draw_text_utf8(g, cat[k].desc, fSmall, RectF(card.X + 10, card.Y + 26, card.Width - 78, 26), t.text_muted);
                    RectF rBtn(card.X + card.Width - 62, card.Y + 16, 52, 26);
                    fill_surface_rect(g, rBtn.X, rBtn.Y, rBtn.Width, rBtn.Height, 6, added ? t.accent_green : t.accent_blue, t);
                    draw_text_utf8(g, added ? "Added" : "+ Add", fSmall, rBtn, Color(255,255,255,255), Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
                    if (!added) st->hits.push_back({rBtn, "mcp_cat_add", (int)k, cat[k].id});
                }
                y += (float)((cat.size() + 1) / 2) * 66.0f + 10.0f;
            } else {
                RectF rBack(contentX, y, 120, 28);
                fill_round_rect(g, rBack.X, rBack.Y, rBack.Width, rBack.Height, 14, t.bg_surface_active);
                draw_text_utf8(g, "<  MCP Gallery", fSmall, rBack, t.text_primary, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
                st->hits.push_back({rBack, "mcp_back", 0});
                y += 38.0f;

                draw_pill_row("Transport", "",
                    {{"mcp_mode_http", "Remote HTTP URL"}, {"mcp_mode_local", "Local Stdio Command"}},
                    st->mcp_add_local ? "mcp_mode_local" : "mcp_mode_http");

                draw_text_utf8(g, st->mcp_add_local ? "Command + Args *" : "URL *", fBold, RectF(contentX, y, 220, 18), t.text_primary);
                draw_edit_box(st->edit_mcp_url, contentX, y + 22, contentW, 32);
                y += 66.0f;
                draw_text_utf8(g, "Display name", fBold, RectF(contentX, y, 150, 18), t.text_primary);
                draw_edit_box(st->edit_mcp_name, contentX, y + 22, contentW, 32);
                y += 64.0f;

                if (!st->mcp_add_local) draw_toggle_row("Requires Bearer Auth", "", st->mcp_new_auth, "mcp_auth");
                RectF rAdd(contentX, y, 130, 32);
                fill_round_rect(g, rAdd.X, rAdd.Y, rAdd.Width, rAdd.Height, 8, t.accent_blue);
                draw_text_utf8(g, "Save Server", fBold, rAdd, Color(255, 255, 255, 255), Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
                st->hits.push_back({rAdd, "mcp_save_new", 0});
                y += 44.0f;
            }
        }
        else if (tab == 7) {
            // === VOICE (Real Whisper STT & Piper/SAPI TTS Model Downloads) ===
            std::string vstat, vact; double vprog = 0.0;
            { std::lock_guard<std::mutex> lk(st->async_st->mu); vstat = st->async_st->voice_status; vact = st->async_st->voice_active_id; vprog = st->async_st->voice_progress; }
            std::string w_exe = find_whisper_cli_exe(st->paths, st->s);
            std::string p_exe = find_piper_exe(st->paths, st->s);
            auto inst_stt = scan_installed_whisper_models(st->paths);
            auto inst_tts = scan_installed_piper_voices(st->paths);

            if (st->async_st->voice_busy.load() || !vstat.empty()) {
                fill_stroke_surface_rect(g, contentX, y, contentW, 44, 8, t.bg_surface, t.accent_blue, t);
                draw_text_utf8(g, vstat, fSmall, RectF(contentX + 10, y + 5, contentW - 90, 18), t.text_primary, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentCenter, true);
                fill_round_rect(g, contentX + 10, y + 28, contentW - 90, 7, 3.5f, t.bg_surface_active);
                fill_round_rect(g, contentX + 10, y + 28, std::max(8.0f, (contentW - 90) * (float)vprog), 7, 3.5f, t.accent_blue);
                if (st->async_st->voice_busy.load()) {
                    RectF rCan(contentX + contentW - 72, y + 10, 62, 24);
                    fill_surface_rect(g, rCan.X, rCan.Y, rCan.Width, rCan.Height, 6, t.accent_red, t);
                    draw_text_utf8(g, "Cancel", fSmall, rCan, Color(255,255,255,255), Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
                    st->hits.push_back({rCan, "v_cancel_dl", 0});
                }
                y += 54.0f;
            }

            draw_text_utf8(g, "1. Speech-to-Text (whisper.cpp — Offline)", fSec, RectF(contentX, y, contentW, 22), t.accent_blue); y += 26.0f;
            fill_stroke_surface_rect(g, contentX, y, contentW, 42, 8, t.bg_surface, w_exe.empty() ? t.accent_amber : t.accent_green, t);
            draw_text_utf8(g, w_exe.empty() ? "whisper-cli.exe not installed" : ("Engine ready: " + wide_to_utf8(fs::path(utf8_to_wide(w_exe)).filename().wstring())),
                fBold, RectF(contentX + 12, y, contentW - 220, 42), w_exe.empty() ? t.accent_amber : t.accent_green,
                Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentCenter, true);
            RectF rInstW(contentX + contentW - 196, y + 7, 120, 28), rLocW(contentX + contentW - 70, y + 7, 60, 28);
            fill_surface_rect(g, rInstW.X, rInstW.Y, rInstW.Width, rInstW.Height, 6, t.accent_blue, t);
            draw_text_utf8(g, w_exe.empty() ? "Install (9 MB)" : "Reinstall", fSmall, rInstW, Color(255,255,255,255), Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
            st->hits.push_back({rInstW, "v_dl_whisper", 0});
            fill_surface_rect(g, rLocW.X, rLocW.Y, rLocW.Width, rLocW.Height, 6, t.bg_surface_active, t);
            draw_text_utf8(g, "Locate", fSmall, rLocW, t.text_primary, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
            st->hits.push_back({rLocW, "v_loc_whisper", 0});
            y += 52.0f;

            auto wmodels = curated_whisper_models();
            for (const auto& m : wmodels) {
                bool installed = std::find(inst_stt.begin(), inst_stt.end(), m.filename) != inst_stt.end();
                bool active = installed && (st->s.voice_stt_model == m.filename || (st->s.voice_stt_model.empty() && !inst_stt.empty() && inst_stt[0] == m.filename));
                fill_stroke_surface_rect(g, contentX, y, contentW, 42, 7, t.bg_surface, active ? t.accent_blue : t.border, t);
                draw_text_utf8(g, m.name + "  ·  " + m.size_label, fBold, RectF(contentX + 10, y + 4, contentW - 110, 17), t.text_primary);
                draw_text_utf8(g, m.desc, fSmall, RectF(contentX + 10, y + 21, contentW - 110, 16), t.text_muted);
                RectF rB(contentX + contentW - 94, y + 8, 84, 26);
                fill_surface_rect(g, rB.X, rB.Y, rB.Width, rB.Height, 6, active ? t.accent_green : (installed ? t.bg_surface_active : t.accent_blue), t);
                draw_text_utf8(g, active ? "Active ✓" : (installed ? "Use" : "Download"), fSmall, rB,
                    (active || !installed) ? Color(255,255,255,255) : t.text_primary,
                    Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
                if (!active) st->hits.push_back({rB, installed ? "v_use_stt" : "v_dl_stt", 0, installed ? m.filename : m.id});
                y += 48.0f;
            }

            g.DrawLine(&divPen, contentX, y + 6, contentX + contentW, y + 6); y += 16.0f;
            draw_text_utf8(g, "2. Text-to-Speech (Reply Voice)", fSec, RectF(contentX, y, contentW - 100, 22), t.accent_blue);
            RectF rTestV(contentX + contentW - 96, y - 2, 96, 26);
            fill_surface_rect(g, rTestV.X, rTestV.Y, rTestV.Width, rTestV.Height, 6, t.bg_surface_active, t);
            draw_text_utf8(g, "Test Voice", fSmall, rTestV, t.text_primary, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
            st->hits.push_back({rTestV, "v_tts_test", 0});
            y += 28.0f;

            draw_pill_row("TTS Engine", "Windows SAPI works immediately offline (0 MB). Piper downloads natural neural voices.",
                {{"v_tts_sapi", "Windows SAPI (Built-in)"}, {"v_tts_piper", "Piper Neural TTS"}},
                st->s.voice_tts_engine == "piper" ? "v_tts_piper" : "v_tts_sapi");

            if (st->s.voice_tts_engine == "piper") {
                fill_stroke_surface_rect(g, contentX, y, contentW, 40, 8, t.bg_surface, p_exe.empty() ? t.accent_amber : t.accent_green, t);
                draw_text_utf8(g, p_exe.empty() ? "piper.exe not installed" : "Piper engine ready", fBold,
                    RectF(contentX + 12, y, contentW - 140, 40), p_exe.empty() ? t.accent_amber : t.accent_green,
                    Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentCenter);
                RectF rInstP(contentX + contentW - 122, y + 6, 112, 28);
                fill_surface_rect(g, rInstP.X, rInstP.Y, rInstP.Width, rInstP.Height, 6, t.accent_blue, t);
                draw_text_utf8(g, p_exe.empty() ? "Install (22 MB)" : "Reinstall", fSmall, rInstP, Color(255,255,255,255), Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
                st->hits.push_back({rInstP, "v_dl_piper", 0});
                y += 48.0f;

                auto pvoices = curated_piper_voices();
                for (const auto& pv : pvoices) {
                    bool installed = std::find(inst_tts.begin(), inst_tts.end(), pv.filename) != inst_tts.end();
                    bool active = installed && st->s.voice_tts_model == pv.filename;
                    fill_stroke_surface_rect(g, contentX, y, contentW, 40, 7, t.bg_surface, active ? t.accent_blue : t.border, t);
                    draw_text_utf8(g, pv.name + "  ·  " + pv.size_label, fBold, RectF(contentX + 10, y + 4, contentW - 110, 16), t.text_primary);
                    draw_text_utf8(g, pv.desc, fSmall, RectF(contentX + 10, y + 20, contentW - 110, 16), t.text_muted);
                    RectF rB(contentX + contentW - 94, y + 7, 84, 26);
                    fill_surface_rect(g, rB.X, rB.Y, rB.Width, rB.Height, 6, active ? t.accent_green : (installed ? t.bg_surface_active : t.accent_blue), t);
                    draw_text_utf8(g, active ? "Active ✓" : (installed ? "Use" : "Download"), fSmall, rB,
                        (active || !installed) ? Color(255,255,255,255) : t.text_primary,
                        Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
                    if (!active) st->hits.push_back({rB, installed ? "v_use_tts" : "v_dl_tts", 0, installed ? pv.filename : pv.id});
                    y += 46.0f;
                }
            }

            g.DrawLine(&divPen, contentX, y + 6, contentX + contentW, y + 6); y += 16.0f;
            draw_text_utf8(g, "3. Recording & Behavior", fSec, RectF(contentX, y, contentW, 22), t.accent_blue); y += 26.0f;
            draw_toggle_row("Auto-send after voice recording stops", "Submit the transcribed message immediately.", st->s.voice_auto_send, "t_vautosend");
            draw_toggle_row("Read assistant replies aloud automatically", "Speaks each reply when generation finishes.", st->s.voice_tts_enabled, "t_vtts");
            draw_toggle_row("Boost quiet speech", "Raise quiet mic input up to 8x.", st->s.boost_quiet_speech, "t_vboost");
            draw_toggle_row("Noise suppression", "Gate low-level background hiss.", st->s.noise_suppression, "t_vnoise");
            draw_toggle_row("Automatic gain", "Normalize recording loudness.", st->s.automatic_gain, "t_vgain");
        }
        else if (tab == 8) {
            // === DATA ===
            double ram = get_app_ram_mb();
            char rbuf[256];
            std::snprintf(rbuf, sizeof(rbuf),
                "Hyper Chat RAM: %.1f MB  (vs ~700+ MB in browser!)\nGPU / VRAM used by UI: 0.0 MB (Pure CPU Win32 GDI)\nData folder: %s",
                ram, st->paths.data_dir.string().c_str());
            fill_round_rect(g, contentX, y, contentW, 68, 8, t.bg_surface);
            draw_text_utf8(g, rbuf, fSmall, RectF(contentX + 12, y + 10, contentW - 24, 52), t.text_secondary);
            y += 84.0f;

            RectF bExp(contentX, y, 165, 34), bOpen(contentX + 175, y, 150, 34), bClr(contentX + 335, y, 145, 34);
            fill_round_rect(g, bExp.X, bExp.Y, bExp.Width, bExp.Height, 8, t.bg_surface_active);
            draw_text_utf8(g, "Export All (JSON)", fBold, bExp, t.text_primary, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
            st->hits.push_back({bExp, "d_export", 0});

            fill_round_rect(g, bOpen.X, bOpen.Y, bOpen.Width, bOpen.Height, 8, t.bg_surface_active);
            draw_text_utf8(g, "Open Data Folder", fBold, bOpen, t.text_primary, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
            st->hits.push_back({bOpen, "d_open", 0});

            fill_round_rect(g, bClr.X, bClr.Y, bClr.Width, bClr.Height, 8, t.accent_red);
            draw_text_utf8(g, "Clear All Chats", fBold, bClr, Color(255, 255, 255, 255), Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
            st->hits.push_back({bClr, "d_clear", 0});
            y += 48.0f;
            if (!st->data_status.empty()) draw_text_utf8(g, st->data_status, fSmall, RectF(contentX, y, contentW, 24), t.accent_green);
        }
        else if (tab == 9) {
            // === DEVELOPER ===
            float cw4 = (contentW - 30.0f) / 4.0f;
            draw_text_utf8(g, "Temperature", fSmall, RectF(contentX, y, cw4, 18), t.text_muted, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentNear, true);
            draw_text_utf8(g, "Max Tokens (-1=auto)", fSmall, RectF(contentX + (cw4 + 10.0f), y, cw4, 18), t.text_muted, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentNear, true);
            draw_text_utf8(g, "Context Size", fSmall, RectF(contentX + 2.0f * (cw4 + 10.0f), y, cw4, 18), t.text_muted, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentNear, true);
            draw_text_utf8(g, "Port", fSmall, RectF(contentX + 3.0f * (cw4 + 10.0f), y, cw4, 18), t.text_muted, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentNear, true);
            draw_edit_box(st->edit_dev_temp,   contentX,                       y + 22, cw4, 32);
            draw_edit_box(st->edit_dev_maxtok, contentX + (cw4 + 10.0f),       y + 22, cw4, 32);
            draw_edit_box(st->edit_dev_ctx,    contentX + 2.0f * (cw4 + 10.0f), y + 22, cw4, 32);
            draw_edit_box(st->edit_dev_port,   contentX + 3.0f * (cw4 + 10.0f), y + 22, cw4, 32);
            y += 70.0f;

            draw_text_utf8(g, "Extra llama-server CLI Arguments", fSmall, RectF(contentX, y, contentW, 18), t.text_muted);
            draw_edit_box(st->edit_dev_extra, contentX, y + 22, contentW, 32);
            y += 64.0f;

            float cw3 = (contentW - 20.0f) / 3.0f;
            draw_text_utf8(g, "Presence Penalty", fSmall, RectF(contentX, y, cw3, 18), t.text_muted);
            draw_text_utf8(g, "Frequency Penalty", fSmall, RectF(contentX + cw3 + 10.0f, y, cw3, 18), t.text_muted);
            draw_text_utf8(g, "Seed (-1 = random)", fSmall, RectF(contentX + 2.0f * (cw3 + 10.0f), y, cw3, 18), t.text_muted);
            draw_edit_box(st->edit_dev_pres, contentX, y + 22, cw3, 32);
            draw_edit_box(st->edit_dev_freq, contentX + cw3 + 10.0f, y + 22, cw3, 32);
            draw_edit_box(st->edit_dev_seed, contentX + 2.0f * (cw3 + 10.0f), y + 22, cw3, 32);
            y += 66.0f;

            // Per-Model Preset & Multimodal VLM (--mmproj) card
            {
                bool has_pr = (!st->s.target_model.empty() && st->s.model_presets.count(st->s.target_model) > 0);
                std::string mm = LlamaEngineManager::resolve_mmproj_for_model(st->paths, st->s, st->s.target_model);
                fill_stroke_surface_rect(g, contentX, y, contentW, 88.0f, 8, t.bg_surface, has_pr ? t.accent_blue : t.border, t);
                std::string hdr = "Per-Model Preset & VLM (--mmproj): " + (st->s.target_model.empty() ? "(no model)" : st->s.target_model);
                draw_text_utf8(g, hdr, fBold, RectF(contentX + 12, y + 8, contentW - 24, 18), t.text_primary, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentNear, true);
                std::string sub = std::string(has_pr ? "Custom preset active" : "Inherits global settings")
                    + "  ·  mmproj: " + (mm.empty() ? "(none detected)" : fs::path(utf8_to_wide(mm)).filename().string());
                draw_text_utf8(g, sub, fSmall, RectF(contentX + 12, y + 28, contentW - 24, 16), mm.empty() ? t.text_muted : t.accent_green,
                    Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentNear, true);

                RectF bSave(contentX + 12, y + 52, 168, 26);
                RectF bMm(contentX + 188, y + 52, 130, 26);
                RectF bClr(contentX + 326, y + 52, 102, 26);
                fill_round_rect(g, bSave.X, bSave.Y, bSave.Width, bSave.Height, 6, t.accent_blue);
                draw_text_utf8(g, "Save Current as Preset", fSmall, bSave, Color(255,255,255,255), Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
                st->hits.push_back({bSave, "mp_save", 0});
                fill_stroke_surface_rect(g, bMm.X, bMm.Y, bMm.Width, bMm.Height, 6, t.bg_surface_active, t.border, t);
                draw_text_utf8(g, "Pick mmproj...", fSmall, bMm, t.text_primary, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
                st->hits.push_back({bMm, "mp_mmproj", 0});
                fill_stroke_surface_rect(g, bClr.X, bClr.Y, bClr.Width, bClr.Height, 6, t.bg_surface_active, t.border, t);
                draw_text_utf8(g, "Clear Preset", fSmall, bClr, has_pr ? t.accent_red : t.text_muted, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
                st->hits.push_back({bClr, "mp_clear", 0});
                y += 98.0f;
            }
            if (!st->data_status.empty()) {
                draw_text_utf8(g, st->data_status, fSmall, RectF(contentX, y, contentW, 20), t.accent_green);
                y += 22.0f;
            }

            draw_text_utf8(g, "Engine Logs (recent)", fBold, RectF(contentX, y, contentW, 20), t.text_primary); y += 24.0f;
            fill_round_rect(g, contentX, y, contentW, 220, 8, t.bg_code);
            stroke_round_rect(g, contentX, y, contentW, 220, 8, t.border);
            std::string log_txt;
            if (st->engine) {
                auto ls = st->engine->get_logs_snapshot();
                size_t start = ls.size() > 15 ? ls.size() - 15 : 0;
                for (size_t i = start; i < ls.size(); ++i) log_txt += ls[i] + "\n";
            }
            if (log_txt.empty()) log_txt = "(Connected to external or idle engine - no local stderr captured yet)";
            draw_text_utf8(g, log_txt, fMono, RectF(contentX + 8, y + 8, contentW - 16, 204), t.text_secondary);
            y += 232.0f;
        }

        // Compute exact max scroll from total content height!
        float totalContentH = (y + (float)st->scroll_y) - startY + 24.0f;
        st->max_scroll_y = std::max(0, (int)(totalContentH - (clipBot - clipTop)));
        if (st->scroll_y > st->max_scroll_y) st->scroll_y = st->max_scroll_y;

        g.ResetClip();

        // Bottom Footer Bar
        g.DrawLine(&divPen, 0.0f, (float)H - 54.0f, (float)W, (float)H - 54.0f);
        RectF rRestart((float)W - 320, (float)H - 42, 160, 32);
        fill_round_rect(g, rRestart.X, rRestart.Y, rRestart.Width, rRestart.Height, 8, t.bg_surface_active);
        draw_text_utf8(g, "Apply & Restart Engine", fSmall, rRestart, t.text_primary, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
        st->hits.push_back({rRestart, "save_restart", 0});

        RectF rSave((float)W - 150, (float)H - 42, 126, 32);
        fill_round_rect(g, rSave.X, rSave.Y, rSave.Width, rSave.Height, 8, t.accent_blue);
        draw_text_utf8(g, "Save Changes", fBold, rSave, Color(255, 255, 255, 255), Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
        st->hits.push_back({rSave, "save", 0});

        BitBlt(hdc, 0, 0, W, H, memDC, 0, 0, SRCCOPY);
        SelectObject(memDC, oldBmp);
        DeleteObject(bmp);
        DeleteDC(memDC);
        EndPaint(hwnd, &ps);

        // Apply exact computed EDIT positions cleanly (hide unused ones first, show/move active ones)
        HWND all_edits[] = {
            st->edit_search, st->edit_sysmsg, st->edit_title_prompt, st->edit_pdf_dpi,
            st->edit_ws_dir, st->edit_allowed, st->edit_mcp_url, st->edit_mcp_name,
            st->edit_dev_temp, st->edit_dev_maxtok, st->edit_dev_ctx, st->edit_dev_port, st->edit_dev_extra,
            st->edit_dev_pres, st->edit_dev_freq, st->edit_dev_seed,
            st->edit_perf_ngl, st->edit_perf_moe, st->edit_perf_ot, st->edit_perf_cram,
            st->edit_perf_threads, st->edit_perf_tbatch, st->edit_perf_batch, st->edit_perf_ubatch
        };
        for (HWND h : all_edits) {
            if (!h) continue;
            bool found = false;
            for (const auto& ep : placements) {
                if (ep.h == h && ep.show) {
                    found = true;
                    RECT cur{}; GetWindowRect(h, &cur);
                    POINT pt = {cur.left, cur.top}; ScreenToClient(hwnd, &pt);
                    if (pt.x != ep.x || pt.y != ep.y || (cur.right - cur.left) != ep.w || (cur.bottom - cur.top) != ep.hh) {
                        MoveWindow(h, ep.x, ep.y, ep.w, ep.hh, TRUE);
                    }
                    if (!IsWindowVisible(h)) ShowWindow(h, SW_SHOW);
                    break;
                }
            }
            if (!found && IsWindowVisible(h)) ShowWindow(h, SW_HIDE);
        }
        return 0;
    }
    case WM_DESTROY: {
        if (st) {
            if (st->async_st) {
                st->async_st->alive.store(false);
                st->async_st->cancel_dl.store(true);
            }
            st->preview_tts.stop();
            if (st->edit_brush) DeleteObject(st->edit_brush);
            delete st;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        }
        return 0;
    }
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

inline void open_settings_window(
    HWND owner,
    const Settings& cur,
    const AppPaths& paths,
    const HardwareProfile& hw,
    LlamaEngineManager* engine,
    std::function<void(const Settings&, bool)> on_save,
    std::function<void()> on_clear_chats,
    std::function<void()> on_open_installer) {

    static bool reg = false;
    if (!reg) {
        WNDCLASSW wc{};
        wc.lpfnWndProc = SettingsDialogProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"HyperChatSettingsDlg";
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.style = CS_HREDRAW | CS_VREDRAW;
        RegisterClassW(&wc);
        reg = true;
    }
    auto* st = new SettingsDialogState();
    st->s = cur;
    st->paths = paths;
    st->hw = hw;
    st->engine = engine;
    st->theme = Theme::make(cur.theme, cur.accent_color, cur.appear_rounded_aa, cur.appear_rich_surfaces);
    st->on_save = std::move(on_save);
    st->on_clear_chats = std::move(on_clear_chats);
    st->on_open_installer = std::move(on_open_installer);

    RECT orc{}; GetWindowRect(owner, &orc);
    int w = 820, h = 620;
    int x = orc.left + ((orc.right - orc.left) - w) / 2;
    int y = orc.top + ((orc.bottom - orc.top) - h) / 2;
    HWND dlg = CreateWindowExW(0, L"HyperChatSettingsDlg", L"Hyper Chat - Settings",
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN | WS_VISIBLE,
        x, y, w, h, owner, nullptr, GetModuleHandleW(nullptr), st);
    ShowWindow(dlg, SW_SHOW);
}

} // namespace hc
