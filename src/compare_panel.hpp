#pragma once
#define NOMINMAX
#include <windows.h>

#include "agent_runtime.hpp"
#include "engine_manager.hpp"
#include "http_client.hpp"
#include "hw_detect.hpp"
#include "markdown_render.hpp"
#include "storage.hpp"
#include "ui_theme.hpp"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace hc {

struct CompareColumn {
    // target_kind: "main" | "slot" | "model"
    std::string target_kind = "main";
    std::string slot_id;          // when target_kind == "slot"
    std::string model_file;       // when target_kind == "model"
    std::string device_id = "CPU"; // when target_kind == "model" ("Vulkan0", "Vulkan1", "CPU", ...)
    std::string backend = "llama"; // "llama" | "hyper"
    int ctx_size = 4096;

    // Runtime output
    std::string status = "idle";  // idle | loading | streaming | done | error | stopped
    std::string active_label;
    std::string reasoning;
    std::string content;
    std::string error_msg;
    bool show_reasoning = false;
    double ttft_sec = 0.0;
    double tps = 0.0;
    double elapsed_sec = 0.0;
    int tokens = 0;
    float scroll_y = 0.0f;
    float max_scroll_y = 0.0f;
    RectF body_rect{};
};

struct CompareHit {
    RectF rc;
    std::string kind;
    int idx = 0;
    std::string extra;
};

struct ComparePanel {
    HWND parent = nullptr;
    UINT notify_msg = 0;
    HWND edit_prompt = nullptr;
    WNDPROC orig_prompt_proc = nullptr;
    bool controls_created = false;

    std::function<void(const std::string&)> on_toast;
    std::function<void(const std::string&)> on_copy;

    // Quick-load Pool Slot form state
    int loader_model_idx = 0;
    int loader_dev_idx = 0;
    std::string loader_backend = "llama"; // llama | hyper
    int loader_ctx = 4096;
    std::atomic<bool> loading_slot{false};

    // Compare Arena state
    int num_cols = 2; // 2 or 3
    std::vector<CompareColumn> cols;
    std::string last_prompt;
    mutable std::mutex mu;
    std::atomic<bool> running{false};
    std::atomic<bool> cancel_flag{false};
    std::vector<CompareHit> hits;

    // Layout cache for EDIT placement
    RECT edit_rc{};

    // Floating dropdown popover state for all Compare & Pool selectors
    enum class DropdownKind { None, PoolModel, PoolDev, PoolBk, PoolCtx, ColTarget, ColDev, ColBk };
    DropdownKind dd_kind = DropdownKind::None;
    int dd_col_idx = 0;
    RectF dd_anchor{};
    RectF dd_rect{};
    float dd_scroll_y = 0.0f;
    float dd_max_scroll_y = 0.0f;

    bool has_open_dropdown() const { return dd_kind != DropdownKind::None; }
    void close_dropdown() { dd_kind = DropdownKind::None; dd_scroll_y = 0.0f; dd_max_scroll_y = 0.0f; }
    void toggle_dropdown(DropdownKind k, int col_idx, const RectF& anchor) {
        if (dd_kind == k && dd_col_idx == col_idx) {
            close_dropdown();
        } else {
            dd_kind = k;
            dd_col_idx = col_idx;
            dd_anchor = anchor;
            dd_scroll_y = 0.0f;
            dd_max_scroll_y = 0.0f;
        }
    }

    static ComparePanel* active_panel_for_edit() { return s_edit_owner_; }
    static inline ComparePanel* s_edit_owner_ = nullptr;

    static LRESULT CALLBACK PromptSubclassProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        auto* cp = s_edit_owner_;
        if (cp && msg == WM_KEYDOWN && wp == VK_RETURN) {
            bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
            if (!shift && cp->parent && cp->notify_msg) {
                PostMessageW(cp->parent, cp->notify_msg, 2, 0); // 2 = submit compare
                return 0;
            }
        }
        return cp && cp->orig_prompt_proc
            ? CallWindowProcW(cp->orig_prompt_proc, hwnd, msg, wp, lp)
            : DefWindowProcW(hwnd, msg, wp, lp);
    }

    void init_controls(HWND owner, UINT msg, HFONT ui_font, const std::vector<ModelInfo>& models, const HardwareProfile& hw) {
        parent = owner;
        notify_msg = msg;
        if (!controls_created) {
            s_edit_owner_ = this;
            edit_prompt = CreateWindowExW(0, L"EDIT", L"",
                WS_CHILD | ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN,
                0, 0, 100, 44, owner, (HMENU)7201, GetModuleHandleW(nullptr), nullptr);
            if (ui_font) SendMessageW(edit_prompt, WM_SETFONT, (WPARAM)ui_font, TRUE);
            orig_prompt_proc = (WNDPROC)SetWindowLongPtrW(edit_prompt, GWLP_WNDPROC, (LONG_PTR)PromptSubclassProc);
            controls_created = true;
        }
        ensure_default_columns(models, hw);
    }

    void update_font(HFONT ui_font) {
        if (edit_prompt && ui_font) SendMessageW(edit_prompt, WM_SETFONT, (WPARAM)ui_font, TRUE);
    }

    void hide_edits() {
        if (edit_prompt && IsWindowVisible(edit_prompt)) ShowWindow(edit_prompt, SW_HIDE);
    }

    void shutdown() {
        cancel_flag.store(true);
        abort_streams_for(cancel_flag);
    }

    void ensure_default_columns(const std::vector<ModelInfo>& models, const HardwareProfile& hw) {
        std::lock_guard<std::mutex> lk(mu);
        if (cols.size() >= 3) return;
        std::string alt_model = models.empty() ? "" : models[0].filename;
        if (models.size() >= 2) alt_model = models[1].filename;
        std::string alt_dev = "CPU";
        if (hw.devices.size() >= 2 && !hw.devices[1].is_cpu) alt_dev = hw.devices[1].id;

        while (cols.size() < 3) {
            CompareColumn c;
            if (cols.empty()) {
                c.target_kind = "main";
                c.device_id = hw.devices.empty() ? "Vulkan0" : hw.devices[0].id;
            } else {
                c.target_kind = "model";
                c.model_file = alt_model;
                c.device_id = alt_dev;
                c.backend = "llama";
                c.ctx_size = 4096;
            }
            cols.push_back(std::move(c));
        }
        if (loader_dev_idx >= (int)hw.devices.size()) loader_dev_idx = 0;
        if (loader_model_idx >= (int)models.size()) loader_model_idx = 0;
    }

    std::string get_prompt_text() const {
        if (!edit_prompt) return {};
        int len = GetWindowTextLengthW(edit_prompt);
        if (len <= 0) return {};
        std::wstring w(len + 1, L'\0');
        GetWindowTextW(edit_prompt, w.data(), len + 1);
        w.resize(len);
        return wide_to_utf8(w);
    }

    static std::string short_model_name(const std::string& fn) {
        if (fn.empty()) return "(no model)";
        std::string s = fn;
        if (s.size() > 5 && s.substr(s.size() - 5) == ".gguf") s.resize(s.size() - 5);
        if (s.size() > 26) s = s.substr(0, 24) + "..";
        return s;
    }

    void trigger_load_slot(
        LlamaEngineManager& engine,
        const AppPaths& paths,
        const Settings& s,
        const HardwareProfile& hw,
        const std::vector<ModelInfo>& models) {
        if (models.empty()) {
            if (on_toast) on_toast("No GGUF models installed.");
            return;
        }
        if (loading_slot.exchange(true)) return;
        std::string mfile = models[std::clamp(loader_model_idx, 0, (int)models.size() - 1)].filename;
        std::string dev_id = hw.devices.empty() ? "Vulkan0"
            : hw.devices[std::clamp(loader_dev_idx, 0, (int)hw.devices.size() - 1)].id;
        std::string bk = loader_backend;
        int ctx = loader_ctx;
        int ngl = (dev_id == "CPU") ? 0 : s.gpu_layers;
        HWND pw = parent;
        UINT nm = notify_msg;
        if (pw && nm) PostMessageW(pw, nm, 0, 0);

        std::thread([this, &engine, paths, s, hw, mfile, dev_id, bk, ctx, ngl, pw, nm]() {
            std::string sid, err;
            bool ok = engine.start_pool_slot(paths, s, hw, mfile, dev_id, bk, ctx, ngl, sid, err, nullptr);
            loading_slot.store(false);
            if (!ok && on_toast) on_toast("Slot failed: " + err);
            else if (ok && on_toast) on_toast("Loaded " + short_model_name(mfile) + " on " + dev_id);
            if (pw && nm) PostMessageW(pw, nm, 0, 0);
        }).detach();
    }

    void stop_compare() {
        cancel_flag.store(true);
        abort_streams_for(cancel_flag);
    }

    void start_compare(
        LlamaEngineManager& engine,
        const AppPaths& paths,
        const Settings& s,
        const HardwareProfile& hw,
        const std::vector<ModelInfo>& models) {

        if (running.load()) { stop_compare(); return; }
        std::string prompt = get_prompt_text();
        while (!prompt.empty() && (prompt.back() == '\r' || prompt.back() == '\n' || prompt.back() == ' ')) prompt.pop_back();
        if (prompt.empty()) {
            if (on_toast) on_toast("Type a prompt to compare.");
            return;
        }
        ensure_default_columns(models, hw);
        cancel_flag.store(false);
        running.store(true);

        int active_n = std::clamp(num_cols, 2, 3);
        std::vector<CompareColumn> snap;
        {
            std::lock_guard<std::mutex> lk(mu);
            last_prompt = prompt;
            for (int i = 0; i < active_n; ++i) {
                cols[i].status = "loading";
                cols[i].reasoning.clear();
                cols[i].content.clear();
                cols[i].error_msg.clear();
                cols[i].ttft_sec = 0.0;
                cols[i].tps = 0.0;
                cols[i].elapsed_sec = 0.0;
                cols[i].tokens = 0;
                cols[i].scroll_y = 0.0f;
                snap.push_back(cols[i]);
            }
        }
        HWND pw = parent;
        UINT nm = notify_msg;
        if (pw && nm) PostMessageW(pw, nm, 0, 0);

        std::thread([this, &engine, paths, s, hw, prompt, active_n, snap, pw, nm]() {
            std::vector<std::thread> workers;
            for (int idx = 0; idx < active_n; ++idx) {
                workers.emplace_back([this, &engine, paths, s, hw, prompt, col_cfg = snap[idx], idx, pw, nm]() {
                    int port = 0;
                    std::string active_lbl;
                    std::string model_for_preset = s.target_model;

                    if (col_cfg.target_kind == "main") {
                        port = s.server_port;
                        std::string lm = engine.loaded_model_name();
                        if (lm.empty()) lm = s.target_model;
                        model_for_preset = lm;
                        active_lbl = short_model_name(lm) + " [Main :" + std::to_string(port) + "]";
                        if (engine.check_health(port) != "ok") {
                            std::string sm;
                            if (!engine.ensure_main_running(paths, s, hw, false, sm)) {
                                std::lock_guard<std::mutex> lk(mu);
                                cols[idx].status = "error";
                                cols[idx].error_msg = "Main engine offline: " + sm;
                                if (pw && nm) PostMessageW(pw, nm, 0, 0);
                                return;
                            }
                        }
                    } else if (col_cfg.target_kind == "slot") {
                        PoolSlot ps;
                        if (engine.get_slot_info(col_cfg.slot_id, ps) && ps.status == "ready") {
                            port = ps.port;
                            model_for_preset = ps.model_file;
                            active_lbl = ps.label + " [" + ps.backend + "]";
                        } else {
                            std::lock_guard<std::mutex> lk(mu);
                            cols[idx].status = "error";
                            cols[idx].error_msg = "Selected pool slot is no longer running.";
                            if (pw && nm) PostMessageW(pw, nm, 0, 0);
                            return;
                        }
                    } else {
                        // Direct model+device: reuse ready slot or spin up one automatically!
                        model_for_preset = col_cfg.model_file.empty() ? s.target_model : col_cfg.model_file;
                        std::string sid = engine.find_ready_slot(model_for_preset, col_cfg.device_id, col_cfg.backend);
                        if (sid.empty()) {
                            // Also check if Main already matches this exact model+device
                            std::string main_m = engine.loaded_model_name();
                            bool main_cpu = (s.preferred_device == "CPU" || s.offload_device == "cpu");
                            bool want_cpu = (col_cfg.device_id == "CPU");
                            if (main_m == model_for_preset && main_cpu == want_cpu && engine.check_health(s.server_port) == "ok" &&
                                (col_cfg.backend == "llama" || s.engine_backend == col_cfg.backend)) {
                                port = s.server_port;
                                active_lbl = short_model_name(model_for_preset) + " [Main :" + std::to_string(port) + "]";
                            } else {
                                {
                                    std::lock_guard<std::mutex> lk(mu);
                                    cols[idx].active_label = "Loading " + short_model_name(model_for_preset) + " on " + col_cfg.device_id + "...";
                                }
                                if (pw && nm) PostMessageW(pw, nm, 0, 0);
                                std::string err;
                                int ngl = (col_cfg.device_id == "CPU") ? 0 : s.gpu_layers;
                                if (!engine.start_pool_slot(paths, s, hw, model_for_preset, col_cfg.device_id, col_cfg.backend,
                                                            col_cfg.ctx_size, ngl, sid, err, &cancel_flag)) {
                                    std::lock_guard<std::mutex> lk(mu);
                                    cols[idx].status = cancel_flag.load() ? "stopped" : "error";
                                    cols[idx].error_msg = err;
                                    if (pw && nm) PostMessageW(pw, nm, 0, 0);
                                    return;
                                }
                            }
                        }
                        if (port == 0 && !sid.empty()) {
                            PoolSlot ps;
                            if (engine.get_slot_info(sid, ps)) {
                                port = ps.port;
                                active_lbl = ps.label + " [" + ps.backend + "]";
                            }
                        }
                    }

                    if (port <= 0 || cancel_flag.load()) {
                        std::lock_guard<std::mutex> lk(mu);
                        cols[idx].status = cancel_flag.load() ? "stopped" : "error";
                        if (cols[idx].error_msg.empty()) cols[idx].error_msg = "No active engine port.";
                        if (pw && nm) PostMessageW(pw, nm, 0, 0);
                        return;
                    }

                    {
                        std::lock_guard<std::mutex> lk(mu);
                        cols[idx].status = "streaming";
                        cols[idx].active_label = active_lbl;
                    }
                    if (pw && nm) PostMessageW(pw, nm, 0, 0);

                    Settings eff = effective_settings_for_model(s, model_for_preset);
                    Json payload = Json::object();
                    Json msgs = Json::array();
                    if (!eff.system_message.empty()) {
                        Json sm = Json::object(); sm["role"] = "system"; sm["content"] = eff.system_message;
                        msgs.push_back(std::move(sm));
                    }
                    Json um = Json::object(); um["role"] = "user"; um["content"] = prompt;
                    msgs.push_back(std::move(um));
                    payload["messages"] = std::move(msgs);
                    payload["stream"] = true;
                    Json so = Json::object(); so["include_usage"] = true;
                    payload["stream_options"] = std::move(so);
                    payload["temperature"] = eff.temperature;
                    payload["top_p"] = eff.top_p;
                    payload["top_k"] = eff.top_k;
                    payload["min_p"] = eff.min_p;
                    payload["repeat_penalty"] = eff.repeat_penalty;
                    if (eff.presence_penalty != 0.0) payload["presence_penalty"] = eff.presence_penalty;
                    if (eff.frequency_penalty != 0.0) payload["frequency_penalty"] = eff.frequency_penalty;
                    if (eff.seed >= 0) payload["seed"] = (double)eff.seed;
                    if (eff.max_tokens > 0) payload["max_tokens"] = eff.max_tokens;
                    int rbudget = (eff.reasoning_effort == "off") ? 0 : (eff.reasoning_effort == "low" ? 512 : 2048);
                    Json ckw = Json::object(); ckw["enable_thinking"] = (rbudget != 0);
                    payload["chat_template_kwargs"] = std::move(ckw);
                    payload["reasoning_budget_tokens"] = rbudget;

                    ULONGLONG t0 = GetTickCount64();
                    ULONGLONG first_tok = 0;
                    ULONGLONG last_ui = 0;
                    std::string raw_r, raw_c, err_str;
                    int pred_n = 0;
                    double pred_tps = 0.0;

                    http_stream_sse(
                        engine.base_url(port) + "/v1/chat/completions",
                        payload.dump(),
                        cancel_flag,
                        [&](const StreamChunk& sc) {
                            if (!sc.error.empty()) err_str = sc.error;
                            if (!sc.reasoning_delta.empty()) {
                                if (first_tok == 0) first_tok = GetTickCount64();
                                raw_r += sc.reasoning_delta;
                            }
                            if (!sc.content_delta.empty()) {
                                if (first_tok == 0) first_tok = GetTickCount64();
                                raw_c += sc.content_delta;
                            }
                            if (sc.timings.is_object()) {
                                pred_n = sc.timings.at("predicted_n").as_int(pred_n);
                                pred_tps = sc.timings.at("predicted_per_second").as_double(pred_tps);
                            }
                            ULONGLONG now = GetTickCount64();
                            if (sc.done || now - last_ui >= 85) {
                                last_ui = now;
                                std::string ith, ivis;
                                extract_inline_think(raw_c, ith, ivis);
                                std::string tot_r = raw_r;
                                if (!ith.empty()) { if (!tot_r.empty()) tot_r += "\n"; tot_r += ith; }
                                double el = std::max(0.01, (now - t0) / 1000.0);
                                int toks = pred_n > 0 ? pred_n : estimate_tokens(raw_r + raw_c);
                                double tps_v = pred_tps > 0.0 ? pred_tps : (toks > 0 ? toks / el : 0.0);
                                std::lock_guard<std::mutex> lk(mu);
                                cols[idx].reasoning = tot_r;
                                cols[idx].content = ivis;
                                cols[idx].tokens = toks;
                                cols[idx].tps = tps_v;
                                cols[idx].elapsed_sec = el;
                                if (first_tok > 0) cols[idx].ttft_sec = (first_tok - t0) / 1000.0;
                                if (!err_str.empty()) cols[idx].error_msg = err_str;
                                if (pw && nm) PostMessageW(pw, nm, 0, 0);
                            }
                        });

                    double el = std::max(0.01, (GetTickCount64() - t0) / 1000.0);
                    std::string ith, ivis;
                    extract_inline_think(raw_c, ith, ivis);
                    std::string tot_r = raw_r;
                    if (!ith.empty()) { if (!tot_r.empty()) tot_r += "\n"; tot_r += ith; }
                    int toks = pred_n > 0 ? pred_n : estimate_tokens(raw_r + raw_c);
                    double tps_v = pred_tps > 0.0 ? pred_tps : (toks > 0 ? toks / el : 0.0);
                    {
                        std::lock_guard<std::mutex> lk(mu);
                        cols[idx].reasoning = tot_r;
                        cols[idx].content = ivis;
                        cols[idx].tokens = toks;
                        cols[idx].tps = tps_v;
                        cols[idx].elapsed_sec = el;
                        if (first_tok > 0) cols[idx].ttft_sec = (first_tok - t0) / 1000.0;
                        if (!err_str.empty()) {
                            cols[idx].status = "error";
                            cols[idx].error_msg = err_str;
                        } else if (cancel_flag.load()) {
                            cols[idx].status = "stopped";
                        } else {
                            cols[idx].status = "done";
                        }
                    }
                    if (pw && nm) PostMessageW(pw, nm, 0, 0);
                });
            }
            for (auto& w : workers) if (w.joinable()) w.join();
            running.store(false);
            if (pw && nm) PostMessageW(pw, nm, 0, 0);
        }).detach();
    }

    void paint(
        Graphics& g,
        float mainX, float mainW, float topY, float H,
        const Theme& t,
        const Settings& s,
        const HardwareProfile& hw,
        const std::vector<ModelInfo>& models,
        const LlamaEngineManager& engine,
        float fs) {

        hits.clear();
        ensure_default_columns(models, hw);

        Gdiplus::Font fTitle(L"Segoe UI", 13.0f * fs, Gdiplus::FontStyleBold, Gdiplus::UnitPoint);
        Gdiplus::Font fBold(L"Segoe UI", 9.2f * fs, Gdiplus::FontStyleBold, Gdiplus::UnitPoint);
        Gdiplus::Font fSmall(L"Segoe UI", 8.2f * fs, Gdiplus::FontStyleRegular, Gdiplus::UnitPoint);
        Gdiplus::Font fMicro(L"Segoe UI", 7.4f * fs, Gdiplus::FontStyleBold, Gdiplus::UnitPoint);

        float pad = 16.0f;
        float x = mainX + pad;
        float w = std::max(300.0f, mainW - pad * 2.0f);
        float y = topY + 12.0f;

        // === 1. HEADER + DEVICE INVENTORY ===
        draw_text_utf8(g, "Compare & Multi-Device Model Pool", fTitle, RectF(x, y, w - 210.0f, 26.0f), t.text_primary);
        // Column count toggle (2 / 3 cols) + Clear
        float rx = x + w;
        RectF rClr(rx - 62, y, 62, 26); rx -= 68;
        RectF r3c(rx - 62, y, 62, 26); rx -= 66;
        RectF r2c(rx - 62, y, 62, 26);
        fill_stroke_surface_rect(g, r2c.X, r2c.Y, r2c.Width, r2c.Height, 6, num_cols == 2 ? t.accent_blue : t.bg_surface, num_cols == 2 ? t.accent_blue : t.border, t);
        draw_text_utf8(g, "2 Cols", fSmall, r2c, num_cols == 2 ? Color(255,255,255,255) : t.text_primary, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
        hits.push_back({r2c, "cmp_cols", 2, ""});

        fill_stroke_surface_rect(g, r3c.X, r3c.Y, r3c.Width, r3c.Height, 6, num_cols == 3 ? t.accent_blue : t.bg_surface, num_cols == 3 ? t.accent_blue : t.border, t);
        draw_text_utf8(g, "3 Cols", fSmall, r3c, num_cols == 3 ? Color(255,255,255,255) : t.text_primary, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
        hits.push_back({r3c, "cmp_cols", 3, ""});

        fill_stroke_surface_rect(g, rClr.X, rClr.Y, rClr.Width, rClr.Height, 6, t.bg_surface, t.border, t);
        draw_text_utf8(g, "Clear", fSmall, rClr, t.text_secondary, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
        hits.push_back({rClr, "cmp_clear", 0, ""});
        y += 30.0f;

        // Device badges strip
        std::string dev_line = "Devices: ";
        for (size_t i = 0; i < hw.devices.size(); ++i) {
            if (i > 0) dev_line += "  |  ";
            dev_line += hw.devices[i].short_label();
        }
        draw_text_utf8(g, dev_line, fSmall, RectF(x, y, w, 18.0f), t.text_muted, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentCenter, true);
        y += 22.0f;

        // === 2. MULTI-DEVICE MODEL POOL BAR ===
        auto slots = engine.list_pool_slots();
        float pool_h = slots.empty() ? 46.0f : 86.0f;
        fill_stroke_surface_rect(g, x, y, w, pool_h, 10, t.bg_surface, t.border, t);

        // Loader row inside pool card
        float ly = y + 8.0f;
        float lx = x + 10.0f;
        std::string lm_lbl = models.empty() ? "(no models)" : short_model_name(models[std::clamp(loader_model_idx, 0, (int)models.size() - 1)].filename);
        std::string ld_lbl = hw.devices.empty() ? "Vulkan0" : hw.devices[std::clamp(loader_dev_idx, 0, (int)hw.devices.size() - 1)].id;
        std::string lb_lbl = (loader_backend == "hyper") ? "HyperEngine" : "llama.cpp";
        std::string lc_lbl = std::to_string(loader_ctx / 1024) + "K ctx";

        auto draw_pill = [&](float pw_px, const std::string& txt, const std::string& kind, int idx_v, bool accent = false, bool open_hl = false) {
            RectF r(lx, ly, pw_px, 28.0f);
            Color bgc = accent ? t.accent_blue : (open_hl ? t.bg_surface_active : t.bg_main);
            Color bdc = accent ? t.accent_blue : (open_hl ? t.accent_blue : t.border_strong);
            fill_stroke_surface_rect(g, r.X, r.Y, r.Width, r.Height, 6, bgc, bdc, t);
            draw_text_utf8(g, txt, fSmall, RectF(r.X + 6, r.Y, r.Width - 12, r.Height),
                accent ? Color(255,255,255,255) : t.text_primary, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter, true);
            hits.push_back({r, kind, idx_v, ""});
            lx += pw_px + 6.0f;
        };
        float model_w = std::clamp(w - 392.0f, 120.0f, 260.0f);
        draw_pill(model_w, lm_lbl + " ▾", "pool_dd_model", 0, false, dd_kind == DropdownKind::PoolModel);
        draw_pill(88.0f, ld_lbl + " ▾", "pool_dd_dev", 0, false, dd_kind == DropdownKind::PoolDev);
        draw_pill(96.0f, lb_lbl + " ▾", "pool_dd_bk", 0, false, dd_kind == DropdownKind::PoolBk);
        draw_pill(68.0f, lc_lbl + " ▾", "pool_dd_ctx", 0, false, dd_kind == DropdownKind::PoolCtx);
        draw_pill(104.0f, loading_slot.load() ? "Loading..." : "+ Load Slot", "pool_load", 0, true);

        // Active pool slot pills row
        if (!slots.empty()) {
            float sx = x + 10.0f;
            float sy = y + 44.0f;
            float avail_w = w - 20.0f;
            // Main engine indicator chip
            {
                std::string mm = engine.loaded_model_name();
                if (mm.empty()) mm = s.target_model;
                std::string mchip = "Main :" + std::to_string(s.server_port) + " " + short_model_name(mm);
                float cw = std::min(190.0f, measure_text_width(g, mchip, fMicro) + 22.0f);
                RectF r(sx, sy, cw, 30.0f);
                fill_stroke_surface_rect(g, r.X, r.Y, r.Width, r.Height, 6, t.bg_main, t.border, t);
                draw_text_utf8(g, mchip, fMicro, RectF(r.X + 8, r.Y, r.Width - 16, r.Height), t.text_secondary, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentCenter, true);
                sx += cw + 6.0f;
            }
            for (size_t i = 0; i < slots.size() && sx + 100.0f < x + avail_w; ++i) {
                const auto& sl = slots[i];
                bool is_rdy = (sl.status == "ready");
                std::string sl_txt = (is_rdy ? "● " : "◌ ") + sl.label + " :" + std::to_string(sl.port);
                float cw = std::min(220.0f, measure_text_width(g, sl_txt, fMicro) + 38.0f);
                RectF r(sx, sy, cw, 30.0f);
                fill_stroke_surface_rect(g, r.X, r.Y, r.Width, r.Height, 6, t.bg_surface_active, is_rdy ? t.accent_green : t.accent_amber, t);
                draw_text_utf8(g, sl_txt, fMicro, RectF(r.X + 8, r.Y, r.Width - 30, r.Height),
                    is_rdy ? t.text_primary : t.accent_amber, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentCenter, true);
                RectF rX(r.X + r.Width - 24, r.Y + 3, 20, 24);
                draw_text_utf8(g, "×", fBold, rX, t.accent_red, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
                hits.push_back({rX, "pool_unload", (int)i, sl.id});
                sx += cw + 6.0f;
            }
        }
        y += pool_h + 12.0f;

        // === 3. COMPARE COLUMNS ===
        float comp_h = 74.0f;
        float cols_h = std::max(140.0f, H - y - comp_h - 14.0f);
        int active_n = std::clamp(num_cols, 2, 3);
        float gap = 10.0f;
        float col_w = (w - gap * (active_n - 1)) / (float)active_n;

        // Find fastest completed column for winner badge
        int fastest_idx = -1;
        double best_tps = 0.0;
        {
            std::lock_guard<std::mutex> lk(mu);
            int done_cnt = 0;
            for (int i = 0; i < active_n; ++i) {
                if (cols[i].status == "done" && cols[i].tps > 0.0) {
                    ++done_cnt;
                    if (cols[i].tps > best_tps) { best_tps = cols[i].tps; fastest_idx = i; }
                }
            }
            if (done_cnt < 2) fastest_idx = -1;
        }

        for (int i = 0; i < active_n; ++i) {
            CompareColumn col_snap;
            {
                std::lock_guard<std::mutex> lk(mu);
                col_snap = cols[i];
            }
            float cx = x + i * (col_w + gap);
            RectF card(cx, y, col_w, cols_h);
            Color border_c = (i == fastest_idx) ? t.accent_green : (col_snap.status == "streaming" ? t.accent_blue : t.border);
            fill_stroke_surface_rect(g, card.X, card.Y, card.Width, card.Height, 10, t.bg_surface, border_c, t, i == fastest_idx ? 1.5f : 1.0f);

            // Column Header: Target selector pills
            float hy = card.Y + 8.0f;
            std::string tgt_lbl;
            if (col_snap.target_kind == "main") {
                tgt_lbl = "Main: " + short_model_name(s.target_model);
            } else if (col_snap.target_kind == "slot") {
                PoolSlot ps;
                tgt_lbl = engine.get_slot_info(col_snap.slot_id, ps) ? ("Slot: " + ps.label) : "Slot (stopped)";
            } else {
                tgt_lbl = short_model_name(col_snap.model_file);
            }

            float copy_w = 48.0f;
            float dev_pill_w = (col_snap.target_kind == "model") ? 72.0f : 0.0f;
            float bk_pill_w  = (col_snap.target_kind == "model") ? 54.0f : 0.0f;
            float tgt_w = std::max(80.0f, col_w - 20.0f - copy_w - dev_pill_w - bk_pill_w - (col_snap.target_kind == "model" ? 14.0f : 6.0f));

            bool tgt_open = (dd_kind == DropdownKind::ColTarget && dd_col_idx == i);
            RectF rTgt(cx + 8, hy, tgt_w, 26);
            fill_stroke_surface_rect(g, rTgt.X, rTgt.Y, rTgt.Width, rTgt.Height, 6,
                tgt_open ? t.bg_surface_active : t.bg_main, tgt_open ? t.accent_blue : t.border_strong, t);
            draw_text_utf8(g, tgt_lbl + " ▾", fSmall, RectF(rTgt.X + 6, rTgt.Y, rTgt.Width - 12, rTgt.Height),
                t.text_primary, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentCenter, true);
            hits.push_back({rTgt, "col_dd_target", i, ""});

            float hx = rTgt.X + rTgt.Width + 4.0f;
            if (col_snap.target_kind == "model") {
                bool dev_open = (dd_kind == DropdownKind::ColDev && dd_col_idx == i);
                RectF rDev(hx, hy, dev_pill_w, 26);
                fill_stroke_surface_rect(g, rDev.X, rDev.Y, rDev.Width, rDev.Height, 6,
                    dev_open ? t.bg_surface_active : t.bg_main, dev_open ? t.accent_blue : t.border, t);
                draw_text_utf8(g, col_snap.device_id + " ▾", fMicro, rDev, t.accent_blue, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter, true);
                hits.push_back({rDev, "col_dd_dev", i, ""});
                hx += dev_pill_w + 4.0f;

                bool bk_open = (dd_kind == DropdownKind::ColBk && dd_col_idx == i);
                RectF rBk(hx, hy, bk_pill_w, 26);
                fill_stroke_surface_rect(g, rBk.X, rBk.Y, rBk.Width, rBk.Height, 6,
                    bk_open ? t.bg_surface_active : t.bg_main, bk_open ? t.accent_blue : t.border, t);
                draw_text_utf8(g, (col_snap.backend == "hyper" ? "Hyper" : "llama") + std::string(" ▾"), fMicro, rBk,
                    col_snap.backend == "hyper" ? t.accent_amber : t.text_secondary, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
                hits.push_back({rBk, "col_dd_bk", i, ""});
                hx += bk_pill_w + 4.0f;
            }
            RectF rCp(card.X + card.Width - copy_w - 8, hy, copy_w, 26);
            fill_stroke_surface_rect(g, rCp.X, rCp.Y, rCp.Width, rCp.Height, 6, t.bg_surface_active, t.border, t);
            draw_text_utf8(g, "Copy", fMicro, rCp, t.text_secondary, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
            hits.push_back({rCp, "col_copy", i, ""});

            // Metrics strip
            float my = hy + 30.0f;
            char mbuf[160];
            if (col_snap.status == "idle") {
                std::snprintf(mbuf, sizeof(mbuf), "Ready - enter a prompt below");
            } else if (col_snap.status == "loading") {
                std::snprintf(mbuf, sizeof(mbuf), "%s", col_snap.active_label.empty() ? "Loading slot..." : col_snap.active_label.c_str());
            } else if (col_snap.status == "error") {
                std::snprintf(mbuf, sizeof(mbuf), "Error");
            } else {
                std::snprintf(mbuf, sizeof(mbuf), "TTFT %.2fs · %.1f tok/s · %d tok · %.1fs",
                    col_snap.ttft_sec, col_snap.tps, col_snap.tokens, col_snap.elapsed_sec);
            }
            float badge_w = (i == fastest_idx) ? 68.0f : 0.0f;
            draw_text_utf8(g, mbuf, fMicro, RectF(cx + 10, my, col_w - 20.0f - badge_w, 18.0f),
                col_snap.status == "error" ? t.accent_red : (col_snap.status == "streaming" ? t.accent_blue : t.text_muted),
                Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentCenter, true);
            if (i == fastest_idx) {
                RectF rWin(cx + col_w - 72, my, 64, 18);
                fill_surface_rect(g, rWin.X, rWin.Y, rWin.Width, rWin.Height, 5, t.accent_green, t);
                draw_text_utf8(g, "FASTEST", fMicro, rWin, Color(255, 10, 14, 18), Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
            }

            Pen sep(t.border, 1.0f);
            float bodyY = my + 22.0f;
            g.DrawLine(&sep, cx + 6, bodyY, cx + col_w - 6, bodyY);
            bodyY += 6.0f;

            // Scrollable response body
            RectF bodyR(cx + 10, bodyY, col_w - 20, std::max(40.0f, (card.Y + card.Height) - bodyY - 8.0f));
            {
                std::lock_guard<std::mutex> lk(mu);
                cols[i].body_rect = bodyR;
            }
            g.SetClip(bodyR);
            float curY = bodyR.Y - col_snap.scroll_y;
            float content_start = curY;

            if (!col_snap.reasoning.empty()) {
                RectF rReas(bodyR.X, curY, bodyR.Width, 22);
                fill_surface_rect(g, rReas.X, rReas.Y, rReas.Width, rReas.Height, 5, t.bg_main, t);
                draw_text_utf8(g, col_snap.show_reasoning ? "▾ Hide reasoning" : "▸ Show reasoning", fMicro,
                    RectF(rReas.X + 8, rReas.Y, rReas.Width - 16, rReas.Height), t.accent_blue,
                    Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentCenter);
                if (rReas.Y + rReas.Height >= bodyR.Y && rReas.Y <= bodyR.Y + bodyR.Height) {
                    hits.push_back({rReas, "col_toggle_reason", i, ""});
                }
                curY += 26.0f;
                if (col_snap.show_reasoning) {
                    auto rlay = layout_markdown_rich(g, col_snap.reasoning, bodyR.Width - 8.0f, 8.2f * fs);
                    draw_markdown_layout(g, rlay, bodyR.X + 4.0f, curY, 8.2f * fs, t, t.text_muted);
                    curY += rlay.total_height + 10.0f;
                }
            }

            if (!col_snap.error_msg.empty()) {
                auto elay = layout_markdown_rich(g, col_snap.error_msg, bodyR.Width, 8.8f * fs);
                draw_markdown_layout(g, elay, bodyR.X, curY, 8.8f * fs, t, t.accent_red);
                curY += elay.total_height + 8.0f;
            } else if (!col_snap.content.empty()) {
                auto clay = layout_markdown_rich(g, col_snap.content, bodyR.Width, 9.2f * fs);
                draw_markdown_layout(g, clay, bodyR.X, curY, 9.2f * fs, t, t.text_primary);
                curY += clay.total_height + 12.0f;
            } else if (col_snap.status == "streaming") {
                draw_text_utf8(g, "Generating...", fSmall, RectF(bodyR.X, curY, bodyR.Width, 20), t.text_muted);
                curY += 24.0f;
            }
            g.ResetClip();

            float total_h = curY - content_start;
            float max_sc = std::max(0.0f, total_h - bodyR.Height);
            {
                std::lock_guard<std::mutex> lk(mu);
                cols[i].max_scroll_y = max_sc;
                if (cols[i].scroll_y > max_sc) cols[i].scroll_y = max_sc;
            }
        }

        // === 4. BOTTOM PROMPT BAR ===
        float by = H - comp_h - 8.0f;
        fill_stroke_surface_rect(g, x, by, w, comp_h, 12, t.bg_surface, t.border_strong, t);
        float btn_w = 136.0f;
        edit_rc.left   = (LONG)(x + 12.0f);
        edit_rc.top    = (LONG)(by + 10.0f);
        edit_rc.right  = (LONG)(x + w - btn_w - 18.0f);
        edit_rc.bottom = (LONG)(by + comp_h - 10.0f);

        bool is_run = running.load();
        RectF rRun(x + w - btn_w - 10.0f, by + (comp_h - 38.0f) * 0.5f, btn_w, 38.0f);
        fill_surface_rect(g, rRun.X, rRun.Y, rRun.Width, rRun.Height, 9, is_run ? t.accent_red : t.accent_blue, t);
        draw_text_utf8(g, is_run ? "■ Stop All" : "Compare ▸", fBold, rRun, Color(255, 255, 255, 255),
            Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
        hits.push_back({rRun, "cmp_run", 0, ""});

        if (edit_prompt) {
            int ew = std::max(80, (int)(edit_rc.right - edit_rc.left));
            int eh = std::max(28, (int)(edit_rc.bottom - edit_rc.top));
            RECT cur{}; GetWindowRect(edit_prompt, &cur);
            POINT pt{cur.left, cur.top}; ScreenToClient(parent, &pt);
            if (pt.x != edit_rc.left || pt.y != edit_rc.top || (cur.right - cur.left) != ew || (cur.bottom - cur.top) != eh) {
                MoveWindow(edit_prompt, edit_rc.left, edit_rc.top, ew, eh, TRUE);
            }
            if (!IsWindowVisible(edit_prompt)) ShowWindow(edit_prompt, SW_SHOW);
        }

        // === 5. FLOATING DROPDOWN POPOVER (painted last so it sits cleanly on top) ===
        if (dd_kind != DropdownKind::None) {
            struct DdItem {
                std::string label;
                std::string sub;
                bool selected = false;
                bool is_header = false;
                std::string kind;
                int val = 0;
                std::string extra;
            };
            std::vector<DdItem> items;
            float min_w = std::max(150.0f, dd_anchor.Width);

            if (dd_kind == DropdownKind::PoolModel) {
                min_w = std::max(min_w, 290.0f);
                for (int k = 0; k < (int)models.size(); ++k) {
                    char sb[64];
                    std::snprintf(sb, sizeof(sb), "%.1f GB%s", models[k].size_mb / 1024.0,
                        models[k].has_mmproj ? " · VLM" : "");
                    items.push_back({models[k].filename, sb, k == loader_model_idx, false, "dd_set_pool_model", k, ""});
                }
                if (items.empty()) items.push_back({"(No GGUF models installed)", "", false, true, "", 0, ""});
            } else if (dd_kind == DropdownKind::PoolDev) {
                min_w = std::max(min_w, 240.0f);
                for (int k = 0; k < (int)hw.devices.size(); ++k) {
                    items.push_back({hw.devices[k].id, hw.devices[k].name, k == loader_dev_idx, false, "dd_set_pool_dev", k, ""});
                }
            } else if (dd_kind == DropdownKind::PoolBk) {
                min_w = std::max(min_w, 180.0f);
                items.push_back({"llama.cpp", "Vulkan / CPU (all GPUs)", loader_backend == "llama", false, "dd_set_pool_bk", 0, "llama"});
                items.push_back({"HyperEngine", "Experimental fast Vulkan", loader_backend == "hyper", false, "dd_set_pool_bk", 0, "hyper"});
            } else if (dd_kind == DropdownKind::PoolCtx) {
                min_w = std::max(min_w, 140.0f);
                const int ctxs[] = {2048, 4096, 8192, 16384};
                for (int cv : ctxs) {
                    items.push_back({std::to_string(cv / 1024) + "K (" + std::to_string(cv) + ")", "", loader_ctx == cv, false, "dd_set_pool_ctx", cv, ""});
                }
            } else if (dd_kind == DropdownKind::ColTarget && dd_col_idx >= 0 && dd_col_idx < (int)cols.size()) {
                min_w = std::max(min_w, 290.0f);
                CompareColumn cur_c;
                { std::lock_guard<std::mutex> lk(mu); cur_c = cols[dd_col_idx]; }
                items.push_back({"ACTIVE ENGINES", "", false, true, "", 0, ""});
                items.push_back({"Main Engine (:" + std::to_string(s.server_port) + ")", short_model_name(s.target_model),
                    cur_c.target_kind == "main", false, "dd_set_col_main", dd_col_idx, ""});
                for (const auto& sl : slots) {
                    items.push_back({"Slot: " + sl.label, ":" + std::to_string(sl.port) + " · " + sl.backend,
                        cur_c.target_kind == "slot" && cur_c.slot_id == sl.id, false, "dd_set_col_slot", dd_col_idx, sl.id});
                }
                items.push_back({"AUTO-LOAD MODEL", "", false, true, "", 0, ""});
                for (const auto& m : models) {
                    char sb[64];
                    std::snprintf(sb, sizeof(sb), "%.1f GB", m.size_mb / 1024.0);
                    items.push_back({m.filename, sb, cur_c.target_kind == "model" && cur_c.model_file == m.filename,
                        false, "dd_set_col_model", dd_col_idx, m.filename});
                }
            } else if (dd_kind == DropdownKind::ColDev && dd_col_idx >= 0 && dd_col_idx < (int)cols.size()) {
                min_w = std::max(min_w, 240.0f);
                std::string cur_d;
                { std::lock_guard<std::mutex> lk(mu); cur_d = cols[dd_col_idx].device_id; }
                for (const auto& d : hw.devices) {
                    items.push_back({d.id, d.name, cur_d == d.id, false, "dd_set_col_dev", dd_col_idx, d.id});
                }
            } else if (dd_kind == DropdownKind::ColBk && dd_col_idx >= 0 && dd_col_idx < (int)cols.size()) {
                min_w = std::max(min_w, 180.0f);
                std::string cur_b;
                { std::lock_guard<std::mutex> lk(mu); cur_b = cols[dd_col_idx].backend; }
                items.push_back({"llama.cpp", "Vulkan / CPU", cur_b == "llama", false, "dd_set_col_bk", dd_col_idx, "llama"});
                items.push_back({"HyperEngine", "Experimental fast Vulkan", cur_b == "hyper", false, "dd_set_col_bk", dd_col_idx, "hyper"});
            }

            float total_h = 10.0f;
            for (const auto& it : items) total_h += it.is_header ? 22.0f : (it.sub.empty() ? 28.0f : 36.0f);
            float max_h = std::min(300.0f, std::max(120.0f, H - (dd_anchor.Y + dd_anchor.Height) - 18.0f));
            float pop_h = std::min(total_h, max_h);
            float pop_w = std::min(min_w, w - 16.0f);
            float pop_x = std::clamp(dd_anchor.X, mainX + 8.0f, mainX + mainW - pop_w - 8.0f);
            float pop_y = dd_anchor.Y + dd_anchor.Height + 4.0f;
            if (pop_y + pop_h > H - 10.0f) pop_y = std::max(topY + 8.0f, dd_anchor.Y - pop_h - 4.0f);

            dd_rect = RectF(pop_x, pop_y, pop_w, pop_h);
            dd_max_scroll_y = std::max(0.0f, total_h - pop_h);
            dd_scroll_y = std::clamp(dd_scroll_y, 0.0f, dd_max_scroll_y);

            fill_stroke_surface_rect(g, dd_rect.X, dd_rect.Y, dd_rect.Width, dd_rect.Height, 10, t.bg_popover, t.border_strong, t, 1.2f);
            // Catch clicks anywhere outside the dropdown to close cleanly
            hits.push_back({RectF(mainX, topY, mainW, H - topY), "dd_close_outside", 0, ""});
            // Block clicks inside dropdown background from falling through
            hits.push_back({dd_rect, "dd_noop", 0, ""});

            RectF clipR(dd_rect.X + 4, dd_rect.Y + 4, dd_rect.Width - 8, dd_rect.Height - 8);
            g.SetClip(clipR);
            float iy = dd_rect.Y + 5.0f - dd_scroll_y;
            for (const auto& it : items) {
                float ih = it.is_header ? 22.0f : (it.sub.empty() ? 28.0f : 36.0f);
                RectF ir(dd_rect.X + 5.0f, iy, dd_rect.Width - 10.0f, ih - 2.0f);
                if (ir.Y + ir.Height >= clipR.Y && ir.Y <= clipR.Y + clipR.Height) {
                    if (it.is_header) {
                        draw_text_utf8(g, it.label, fMicro, RectF(ir.X + 8, ir.Y + 3, ir.Width - 16, ir.Height - 3),
                            t.text_muted, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentCenter, true);
                    } else {
                        if (it.selected) {
                            fill_stroke_surface_rect(g, ir.X, ir.Y, ir.Width, ir.Height, 6, t.bg_surface_active, t.accent_blue, t);
                        }
                        std::string prefix = it.selected ? "✓ " : "   ";
                        if (it.sub.empty()) {
                            draw_text_utf8(g, prefix + it.label, it.selected ? fBold : fSmall,
                                RectF(ir.X + 6, ir.Y, ir.Width - 12, ir.Height),
                                it.selected ? t.accent_blue : t.text_primary,
                                Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentCenter, true);
                        } else {
                            draw_text_utf8(g, prefix + it.label, it.selected ? fBold : fSmall,
                                RectF(ir.X + 6, ir.Y + 2, ir.Width - 12, 16),
                                it.selected ? t.accent_blue : t.text_primary,
                                Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentNear, true);
                            draw_text_utf8(g, "   " + it.sub, fMicro,
                                RectF(ir.X + 6, ir.Y + 18, ir.Width - 12, 14),
                                t.text_muted, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentNear, true);
                        }
                        // Clamp hit rect to visible clip area so scrolled-out items cannot be clicked
                        RectF hrc(ir.X, std::max(ir.Y, clipR.Y), ir.Width,
                            std::max(0.0f, std::min(ir.Y + ir.Height, clipR.Y + clipR.Height) - std::max(ir.Y, clipR.Y)));
                        if (hrc.Height > 2.0f) hits.push_back({hrc, it.kind, it.val, it.extra});
                    }
                }
                iy += ih;
            }
            g.ResetClip();
        }
    }

    bool handle_wheel(int mx, int my, int delta) {
        if (dd_kind != DropdownKind::None && pt_in_rect(mx, my, dd_rect)) {
            float step = ((float)delta / 120.0f) * 54.0f;
            dd_scroll_y = std::clamp(dd_scroll_y - step, 0.0f, dd_max_scroll_y);
            return true;
        }
        std::lock_guard<std::mutex> lk(mu);
        int active_n = std::clamp(num_cols, 2, 3);
        for (int i = 0; i < active_n && i < (int)cols.size(); ++i) {
            if (pt_in_rect(mx, my, cols[i].body_rect)) {
                float step = ((float)delta / 120.0f) * 72.0f;
                cols[i].scroll_y = std::clamp(cols[i].scroll_y - step, 0.0f, cols[i].max_scroll_y);
                return true;
            }
        }
        return false;
    }

    bool handle_click(
        int mx, int my,
        LlamaEngineManager& engine,
        const AppPaths& paths,
        const Settings& s,
        const HardwareProfile& hw,
        const std::vector<ModelInfo>& models) {

        for (int i = (int)hits.size() - 1; i >= 0; --i) {
            const auto& h = hits[i];
            if (!pt_in_rect(mx, my, h.rc)) continue;

            if (h.kind == "dd_noop") return true;
            if (h.kind == "dd_close_outside") { close_dropdown(); return true; }

            // Dropdown item selections
            if (h.kind == "dd_set_pool_model") { loader_model_idx = h.idx; close_dropdown(); return true; }
            if (h.kind == "dd_set_pool_dev")   { loader_dev_idx = h.idx; close_dropdown(); return true; }
            if (h.kind == "dd_set_pool_bk")    { loader_backend = h.extra; close_dropdown(); return true; }
            if (h.kind == "dd_set_pool_ctx")   { loader_ctx = h.idx; close_dropdown(); return true; }
            if (h.kind == "dd_set_col_main" && h.idx >= 0 && h.idx < (int)cols.size()) {
                { std::lock_guard<std::mutex> lk(mu); cols[h.idx].target_kind = "main"; cols[h.idx].slot_id.clear(); }
                close_dropdown(); return true;
            }
            if (h.kind == "dd_set_col_slot" && h.idx >= 0 && h.idx < (int)cols.size()) {
                { std::lock_guard<std::mutex> lk(mu); cols[h.idx].target_kind = "slot"; cols[h.idx].slot_id = h.extra; }
                close_dropdown(); return true;
            }
            if (h.kind == "dd_set_col_model" && h.idx >= 0 && h.idx < (int)cols.size()) {
                { std::lock_guard<std::mutex> lk(mu); cols[h.idx].target_kind = "model"; cols[h.idx].model_file = h.extra; }
                close_dropdown(); return true;
            }
            if (h.kind == "dd_set_col_dev" && h.idx >= 0 && h.idx < (int)cols.size()) {
                { std::lock_guard<std::mutex> lk(mu); cols[h.idx].device_id = h.extra; }
                close_dropdown(); return true;
            }
            if (h.kind == "dd_set_col_bk" && h.idx >= 0 && h.idx < (int)cols.size()) {
                { std::lock_guard<std::mutex> lk(mu); cols[h.idx].backend = h.extra; }
                close_dropdown(); return true;
            }

            // Dropdown opener pills
            if (h.kind == "pool_dd_model") { toggle_dropdown(DropdownKind::PoolModel, 0, h.rc); return true; }
            if (h.kind == "pool_dd_dev")   { toggle_dropdown(DropdownKind::PoolDev, 0, h.rc); return true; }
            if (h.kind == "pool_dd_bk")    { toggle_dropdown(DropdownKind::PoolBk, 0, h.rc); return true; }
            if (h.kind == "pool_dd_ctx")   { toggle_dropdown(DropdownKind::PoolCtx, 0, h.rc); return true; }
            if (h.kind == "col_dd_target") { toggle_dropdown(DropdownKind::ColTarget, h.idx, h.rc); return true; }
            if (h.kind == "col_dd_dev")    { toggle_dropdown(DropdownKind::ColDev, h.idx, h.rc); return true; }
            if (h.kind == "col_dd_bk")     { toggle_dropdown(DropdownKind::ColBk, h.idx, h.rc); return true; }

            close_dropdown();
            if (h.kind == "cmp_cols") { num_cols = h.idx; return true; }
            if (h.kind == "cmp_clear") {
                if (running.load()) stop_compare();
                std::lock_guard<std::mutex> lk(mu);
                for (auto& c : cols) {
                    c.status = "idle"; c.reasoning.clear(); c.content.clear(); c.error_msg.clear();
                    c.ttft_sec = c.tps = c.elapsed_sec = 0.0; c.tokens = 0; c.scroll_y = 0.0f;
                }
                return true;
            }
            if (h.kind == "cmp_run") { start_compare(engine, paths, s, hw, models); return true; }
            if (h.kind == "pool_load") {
                trigger_load_slot(engine, paths, s, hw, models);
                return true;
            }
            if (h.kind == "pool_unload") {
                engine.stop_pool_slot(h.extra);
                if (on_toast) on_toast("Unloaded slot.");
                return true;
            }
            if (h.kind == "col_toggle_reason" && h.idx >= 0 && h.idx < (int)cols.size()) {
                std::lock_guard<std::mutex> lk(mu);
                cols[h.idx].show_reasoning = !cols[h.idx].show_reasoning;
                return true;
            }
            if (h.kind == "col_copy" && h.idx >= 0 && h.idx < (int)cols.size()) {
                std::string txt;
                {
                    std::lock_guard<std::mutex> lk(mu);
                    txt = cols[h.idx].content;
                }
                if (on_copy) on_copy(txt);
                if (on_toast) on_toast(txt.empty() ? "Nothing to copy." : "Copied response.");
                return true;
            }
        }
        if (has_open_dropdown()) { close_dropdown(); return true; }
        return false;
    }
};

} // namespace hc
