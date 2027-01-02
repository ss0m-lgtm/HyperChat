#pragma once
#define NOMINMAX
#include <windows.h>

#include "http_client.hpp"
#include "hw_detect.hpp"
#include "storage.hpp"

#include <atomic>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace hc {

struct HfRepoHit {
    std::string repo_id;
    int64_t downloads = 0;
    std::string summary;
};

struct HfGgufFile {
    std::string filename;
    std::string download_url;
    double size_mb = 0.0;
    int fit_level = 0; // 0=Fast, 1=Tight, 2=Too Big
};

struct PoolSlot {
    std::string id;
    std::string label;
    std::string model_file;
    std::string device_id;      // "Vulkan0" | "Vulkan1" | "all" | "CPU"
    std::string backend;        // "llama" | "hyper"
    int port = 0;
    int ctx_size = 4096;
    int gpu_layers = 99;
    bool has_mmproj = false;
    std::string status = "stopped"; // loading | ready | error | stopped
    std::string status_note;
    double est_vram_mb = 0.0;
    double est_ram_mb = 0.0;
};

class LlamaEngineManager {
public:
    LlamaEngineManager() {
        // Windows Job Object guarantees ZERO orphan llama-server.exe processes on exit/crash
        job_ = CreateJobObjectW(nullptr, nullptr);
        if (job_) {
            JOBOBJECT_EXTENDED_LIMIT_INFORMATION jeli{};
            jeli.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
            SetInformationJobObject(job_, JobObjectExtendedLimitInformation, &jeli, sizeof(jeli));
        }
    }

    ~LlamaEngineManager() {
        stop_all();
        if (job_) CloseHandle(job_);
    }

    std::string base_url(int port) const {
        return "http://127.0.0.1:" + std::to_string(port);
    }

    std::string check_health(int port) const {
        auto r = http_request("GET", base_url(port) + "/health", "", 1500);
        if (r.status == 200) {
            Json j;
            if (Json::parse(r.body, j)) return j.at("status").as_str("ok");
            return "ok";
        }
        if (r.status == 503) return "loading";
        return "offline";
    }

    std::string loaded_model_name() const {
        std::lock_guard<std::mutex> lk(mu_);
        return current_model_;
    }

    bool is_managed() const {
        std::lock_guard<std::mutex> lk(mu_);
        return main_proc_ != nullptr;
    }

    std::vector<std::string> get_logs_snapshot() const {
        std::lock_guard<std::mutex> lk(log_mu_);
        return {logs_.begin(), logs_.end()};
    }

    void append_log(const std::string& line) {
        std::lock_guard<std::mutex> lk(log_mu_);
        logs_.push_back(line);
        while (logs_.size() > 350) logs_.pop_front();
    }

    bool ensure_main_running(
        const AppPaths& paths,
        const Settings& s,
        const HardwareProfile& hw,
        bool force_restart,
        std::string& status_msg) {

        if (!force_restart && check_health(s.server_port) == "ok") {
            std::lock_guard<std::mutex> lk(mu_);
            if (current_model_.empty()) current_model_ = s.target_model;
            status_msg = "Connected to running engine";
            append_log("[HyperChat] Reused active llama-server on port " + std::to_string(s.server_port));
            return true;
        }

        stop_main();
        return launch_instance(paths, s, hw, s.target_model, s.server_port, s.ctx_size, true, status_msg);
    }

    static int swarm_per_slot_ctx(const Settings& s) {
        return (s.ctx_size <= 4096) ? 3072 : 4096;
    }

    void touch_worker_activity() {
        last_worker_activity_ms_.store(GetTickCount64());
    }

    bool has_active_worker() const {
        std::lock_guard<std::mutex> lk(mu_);
        return worker_proc_ != nullptr;
    }

    bool reap_idle_worker(int idle_sec = 120) {
        uint64_t last = 0;
        {
            std::lock_guard<std::mutex> lk(mu_);
            if (!worker_proc_) return false;
            last = last_worker_activity_ms_.load();
        }
        if (last == 0) return false;
        uint64_t elapsed = GetTickCount64() - last;
        if (elapsed >= (uint64_t)std::max(5, idle_sec) * 1000ULL) {
            stop_worker();
            append_log("[HyperChat] Reaped idle swarm worker to free VRAM");
            return true;
        }
        return false;
    }

    // Smart VRAM Pool for Swarm v2:
    //  - Proper per-slot context + auto q8_0 KV cache on multi-slot pools (saves ~50% KV VRAM)
    //  - Reuses existing worker/main pool across DAG waves (at most 1 VRAM swap cycle!)
    //  - Supports same-model parallelism (briefly upgrades -np when slots > 1)
    int acquire_swarm_batch_port(
        const AppPaths& paths,
        const Settings& s,
        const HardwareProfile& hw,
        const std::string& worker_model_filename,
        int parallel_slots,
        bool& swapped_main_out,
        std::string& note_out,
        std::atomic<bool>* cancel = nullptr) {

        swapped_main_out = false;
        if (cancel && cancel->load()) { note_out = "cancelled"; return s.server_port; }
        int slots = std::clamp(parallel_slots, 1, 4);
        int per_slot = swarm_per_slot_ctx(s);
        int wctx = std::min(16384, slots * per_slot);
        std::string target_m = worker_model_filename.empty() ? s.target_model : worker_model_filename;

        fs::path worker_path = paths.models_dir / target_m;
        if (!fs::exists(worker_path)) {
            target_m = s.target_model;
            worker_path = paths.models_dir / target_m;
            if (!fs::exists(worker_path)) {
                note_out = "fallback to lead (worker model not found)";
                return s.server_port;
            }
        }

        int worker_port = s.server_port + 1;
        {
            std::lock_guard<std::mutex> lk(mu_);
            if (worker_proc_ != nullptr && worker_model_ == target_m && worker_slots_ >= slots && check_health(worker_port) == "ok") {
                touch_worker_activity();
                note_out = "reused dual-GPU pool (" + std::to_string(worker_slots_) + " slots, port " + std::to_string(worker_port) + ")";
                return worker_port;
            }
            if (main_proc_ != nullptr && current_model_ == target_m && main_slots_ >= slots && check_health(s.server_port) == "ok") {
                note_out = (target_m == s.target_model && main_slots_ == 1)
                    ? "shared lead model"
                    : ("reused " + std::to_string(main_slots_) + "-slot pool on " + target_m);
                return s.server_port;
            }
        }

        std::error_code ec;
        double lead_mb = fs::exists(paths.models_dir / s.target_model, ec)
            ? (double)fs::file_size(paths.models_dir / s.target_model, ec) / (1024.0 * 1024.0) : 2600.0;
        double worker_mb = (double)fs::file_size(worker_path, ec) / (1024.0 * 1024.0);
        double usable_vram = (double)hw.vram_mb * 0.88;
        bool dual_fits = (hw.vram_mb >= 2000 && (lead_mb + worker_mb + 950.0) <= usable_vram);

        // Same-model case
        if (target_m == s.target_model) {
            if (slots <= 1) {
                note_out = "shared lead model";
                return s.server_port;
            }
            if (dual_fits) {
                stop_worker();
                std::string msg;
                if (launch_instance(paths, s, hw, target_m, worker_port, wctx, false, msg, slots, cancel)) {
                    note_out = "concurrent dual-GPU pool (" + std::to_string(slots) + " parallel slots, Q8 KV, port " + std::to_string(worker_port) + ")";
                    return worker_port;
                }
                if (cancel && cancel->load()) { note_out = "cancelled"; return s.server_port; }
            }
            if (is_managed()) {
                int cur_slots = 1;
                { std::lock_guard<std::mutex> lk(mu_); cur_slots = main_slots_; }
                if (cur_slots < slots) {
                    stop_worker();
                    stop_main();
                    Sleep(250);
                    if (cancel && cancel->load()) { swapped_main_out = true; note_out = "cancelled"; return s.server_port; }
                    std::string msg;
                    if (launch_instance(paths, s, hw, target_m, s.server_port, wctx, true, msg, slots, cancel)) {
                        swapped_main_out = true;
                        note_out = "parallelized lead (" + std::to_string(slots) + " slots, Q8 KV)";
                        return s.server_port;
                    }
                    if (cancel && cancel->load()) { swapped_main_out = true; note_out = "cancelled"; return s.server_port; }
                    std::string rmsg;
                    launch_instance(paths, s, hw, s.target_model, s.server_port, s.ctx_size, true, rmsg, 1);
                }
            }
            note_out = "shared lead model";
            return s.server_port;
        }

        // Different-model Case 1: Both models fit in VRAM simultaneously (e.g. 4B + 2B on 8GB)
        if (dual_fits) {
            stop_worker();
            std::string msg;
            if (launch_instance(paths, s, hw, target_m, worker_port, wctx, false, msg, slots, cancel)) {
                note_out = "concurrent dual-GPU pool (" + std::to_string(slots) + " parallel slots, Q8 KV, port " + std::to_string(worker_port) + ")";
                return worker_port;
            }
            if (cancel && cancel->load()) { note_out = "cancelled"; return s.server_port; }
        }

        // Different-model Case 2: Swap main port temporarily to fast Worker model (e.g. 9B Lead -> 3x 2B -> restore 9B!)
        if (is_managed()) {
            stop_worker();
            stop_main();
            Sleep(250);
            if (cancel && cancel->load()) { swapped_main_out = true; note_out = "cancelled"; return s.server_port; }
            std::string msg;
            if (launch_instance(paths, s, hw, target_m, s.server_port, wctx, true, msg, slots, cancel)) {
                swapped_main_out = true;
                note_out = "batched VRAM swap (" + std::to_string(slots) + " parallel slots on " + target_m + ")";
                return s.server_port;
            }
            if (cancel && cancel->load()) { swapped_main_out = true; note_out = "cancelled"; return s.server_port; }
            std::string rmsg;
            launch_instance(paths, s, hw, s.target_model, s.server_port, s.ctx_size, true, rmsg, 1);
        }

        note_out = "routed to lead model";
        return s.server_port;
    }

    bool needs_lead_restore(const Settings& s) const {
        std::lock_guard<std::mutex> lk(mu_);
        return !s.target_model.empty() && !current_model_.empty() && (main_proc_ == nullptr || current_model_ != s.target_model || main_slots_ != 1);
    }

    bool restore_lead_after_swarm(
        const AppPaths& paths,
        const Settings& s,
        const HardwareProfile& hw,
        std::string& status_msg) {
        {
            std::lock_guard<std::mutex> lk(mu_);
            if (current_model_ == s.target_model && main_slots_ == 1 && check_health(s.server_port) == "ok") {
                status_msg = "Lead already active";
                return true;
            }
        }
        stop_main();
        Sleep(250);
        return launch_instance(paths, s, hw, s.target_model, s.server_port, s.ctx_size, true, status_msg, 1);
    }

    int acquire_worker_port(
        const AppPaths& paths,
        const Settings& s,
        const HardwareProfile& hw,
        const std::string& worker_model_filename,
        std::string& note_out) {
        bool swapped = false;
        return acquire_swarm_batch_port(paths, s, hw, worker_model_filename, 1, swapped, note_out);
    }

    void stop_worker() {
        std::lock_guard<std::mutex> lk(mu_);
        if (worker_proc_) {
            TerminateProcess(worker_proc_, 0);
            CloseHandle(worker_proc_);
            worker_proc_ = nullptr;
            worker_model_.clear();
            worker_slots_ = 0;
            last_worker_activity_ms_.store(0);
        }
    }

    void stop_main() {
        std::lock_guard<std::mutex> lk(mu_);
        if (main_proc_) {
            TerminateProcess(main_proc_, 0);
            CloseHandle(main_proc_);
            main_proc_ = nullptr;
            current_model_.clear();
            main_slots_ = 1;
        }
    }

    void stop_all() {
        stop_all_pool_slots();
        stop_worker();
        stop_main();
    }

    // --- Multi-Device N-Slot Model Pool (GPU / iGPU / CPU concurrent instances) ---
    std::vector<PoolSlot> list_pool_slots() const {
        std::lock_guard<std::mutex> lk(mu_);
        std::vector<PoolSlot> out;
        out.reserve(pool_slots_.size());
        for (const auto& sp : pool_slots_) out.push_back(sp.info);
        return out;
    }

    bool get_slot_info(const std::string& slot_id, PoolSlot& out) const {
        std::lock_guard<std::mutex> lk(mu_);
        for (const auto& sp : pool_slots_) {
            if (sp.info.id == slot_id) { out = sp.info; return true; }
        }
        return false;
    }

    int get_slot_port(const std::string& slot_id) const {
        std::lock_guard<std::mutex> lk(mu_);
        for (const auto& sp : pool_slots_) {
            if (sp.info.id == slot_id && sp.info.status == "ready") return sp.info.port;
        }
        return 0;
    }

    std::string find_ready_slot(const std::string& model_file, const std::string& device_id, const std::string& backend_pref = "") const {
        std::lock_guard<std::mutex> lk(mu_);
        for (const auto& sp : pool_slots_) {
            if (sp.info.status != "ready") continue;
            if (sp.info.model_file != model_file) continue;
            if (!device_id.empty() && device_id != "auto" && sp.info.device_id != device_id) continue;
            if (!backend_pref.empty() && backend_pref != "auto" && sp.info.backend != backend_pref) continue;
            return sp.info.id;
        }
        return {};
    }

    bool stop_pool_slot(const std::string& slot_id) {
        HANDLE h = nullptr;
        std::string lbl;
        {
            std::lock_guard<std::mutex> lk(mu_);
            for (auto it = pool_slots_.begin(); it != pool_slots_.end(); ++it) {
                if (it->info.id == slot_id) {
                    h = it->proc;
                    lbl = it->info.label;
                    pool_slots_.erase(it);
                    break;
                }
            }
        }
        if (h) {
            TerminateProcess(h, 0);
            CloseHandle(h);
            append_log("[HyperChat] Unloaded pool slot: " + lbl);
            return true;
        }
        return !lbl.empty();
    }

    void stop_all_pool_slots() {
        std::vector<HANDLE> procs;
        {
            std::lock_guard<std::mutex> lk(mu_);
            for (auto& sp : pool_slots_) {
                if (sp.proc) procs.push_back(sp.proc);
            }
            pool_slots_.clear();
        }
        for (HANDLE h : procs) {
            TerminateProcess(h, 0);
            CloseHandle(h);
        }
    }

    bool start_pool_slot(
        const AppPaths& paths,
        const Settings& base_s,
        const HardwareProfile& hw,
        const std::string& model_file,
        const std::string& device_id,
        const std::string& backend_pref,
        int ctx_size,
        int gpu_layers,
        std::string& slot_id_out,
        std::string& err_out,
        std::atomic<bool>* cancel = nullptr) {

        fs::path model_path = paths.models_dir / model_file;
        std::error_code ec;
        if (!fs::exists(model_path, ec)) {
            err_out = "Model not found: " + model_file;
            return false;
        }

        // Reuse existing identical ready slot if already loaded
        std::string existing = find_ready_slot(model_file, device_id, backend_pref);
        if (!existing.empty()) {
            slot_id_out = existing;
            err_out = "Reused active slot";
            return true;
        }

        // Pick next unused port starting at server_port + 2
        int chosen_port = base_s.server_port + 2;
        std::string slot_id;
        {
            std::lock_guard<std::mutex> lk(mu_);
            bool used = true;
            while (used) {
                used = false;
                for (const auto& sp : pool_slots_) {
                    if (sp.info.port == chosen_port) { used = true; ++chosen_port; break; }
                }
            }
            slot_id = "slot_" + std::to_string(++next_slot_seq_);
            PoolSlot ps;
            ps.id = slot_id;
            ps.model_file = model_file;
            ps.device_id = device_id.empty() ? "Vulkan0" : device_id;
            ps.backend = (backend_pref == "hyper") ? "hyper" : "llama";
            ps.port = chosen_port;
            ps.ctx_size = std::clamp(ctx_size > 0 ? ctx_size : 4096, 512, 32768);
            ps.gpu_layers = (ps.device_id == "CPU") ? 0 : std::clamp(gpu_layers >= 0 ? gpu_layers : 99, 0, 999);
            auto mi = parse_model_info(model_path, hw);
            ps.label = mi.family + (mi.size_badge.empty() ? "" : (" " + mi.size_badge)) + " [" + ps.device_id + "]";
            double fmb = (double)fs::file_size(model_path, ec) / (1024.0 * 1024.0);
            if (ps.device_id == "CPU") { ps.est_ram_mb = fmb + 380.0; ps.est_vram_mb = 0.0; }
            else { ps.est_vram_mb = fmb + 380.0; ps.est_ram_mb = 180.0; }
            ps.status = "loading";
            ps.status_note = "Starting on port " + std::to_string(chosen_port) + "...";
            pool_slots_.push_back({ps, nullptr});
        }
        slot_id_out = slot_id;

        Settings slot_s = effective_settings_for_model(base_s, model_file);
        slot_s.preferred_device = device_id.empty() ? "Vulkan0" : device_id;
        if (slot_s.preferred_device == "CPU") {
            slot_s.offload_device = "cpu";
            slot_s.gpu_layers = 0;
        } else {
            slot_s.offload_device = "vulkan";
            if (gpu_layers >= 0) slot_s.gpu_layers = gpu_layers;
        }
        if (backend_pref == "hyper") {
            slot_s.hyper_engine_experimental = true;
            slot_s.engine_backend = "hyper";
        } else if (backend_pref == "llama") {
            slot_s.engine_backend = "llama";
        }

        std::string probe_note;
        bool use_hyper = select_hyper_engine(paths, slot_s, hw, model_path, ctx_size, 1, probe_note, slot_s.preferred_device);
        if (!use_hyper && !fs::exists(paths.llama_server_exe, ec)) {
            err_out = "llama-server.exe not found";
            stop_pool_slot(slot_id);
            return false;
        }

        std::string mmproj = resolve_mmproj_for_model(paths, slot_s, model_file);
        bool has_mm = !mmproj.empty();

        // Set Polaris Vulkan env flags for llama.cpp
        auto set_env_local = [&](const wchar_t* name, bool on) { SetEnvironmentVariableW(name, on ? L"1" : nullptr); };
        bool use_polaris_gfx = slot_s.auto_optimize_hw ? hw.is_amd_polaris : slot_s.vk_allow_graphics_queue;
        bool use_no8bit = slot_s.auto_optimize_hw ? hw.is_amd_polaris : slot_s.vk_avoid_8bit_vectors;
        bool use_async = slot_s.auto_optimize_hw ? hw.is_amd_polaris : slot_s.vk_async_transfer;
        bool use_nomadd = slot_s.auto_optimize_hw ? hw.is_amd_polaris : slot_s.vk_disable_multi_add;
        set_env_local(L"GGML_VK_ALLOW_GRAPHICS_QUEUE", use_polaris_gfx);
        set_env_local(L"GGML_VK_AVOID_8BIT_VECTORS", use_no8bit);
        set_env_local(L"GGML_VK_ASYNC_USE_TRANSFER_QUEUE", use_async);
        set_env_local(L"GGML_VK_DISABLE_MULTI_ADD", use_nomadd);

        SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
        HANDLE hRead = nullptr, hWrite = nullptr;
        CreatePipe(&hRead, &hWrite, &sa, 0);
        SetHandleInformation(hRead, HANDLE_FLAG_INHERIT, 0);

        STARTUPINFOW si{};
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
        si.wShowWindow = SW_HIDE;
        si.hStdOutput = hWrite;
        si.hStdError = hWrite;

        std::wstring cmdline = use_hyper
            ? build_hyper_launch_args_w(paths, slot_s, hw, model_file, chosen_port, ctx_size)
            : build_launch_args_w(paths, slot_s, hw, model_file, chosen_port, ctx_size, false, 1, slot_s.preferred_device);
        fs::path workdir = use_hyper ? resolve_hyper_engine_exe(paths, slot_s).parent_path() : paths.llama_server_exe.parent_path();
        append_log("[HyperChat] Pool slot " + slot_id + " (" + (use_hyper ? "HyperEngine" : "llama.cpp") + "): " + wide_to_utf8(cmdline));

        PROCESS_INFORMATION pi{};
        BOOL ok = CreateProcessW(nullptr, cmdline.data(), nullptr, nullptr, TRUE,
            CREATE_NO_WINDOW, nullptr, workdir.c_str(), &si, &pi);
        CloseHandle(hWrite);
        if (!ok) {
            CloseHandle(hRead);
            err_out = "CreateProcessW failed (" + std::to_string(GetLastError()) + ")";
            stop_pool_slot(slot_id);
            return false;
        }
        if (job_) AssignProcessToJobObject(job_, pi.hProcess);
        CloseHandle(pi.hThread);

        {
            std::lock_guard<std::mutex> lk(mu_);
            for (auto& sp : pool_slots_) {
                if (sp.info.id == slot_id) {
                    sp.proc = pi.hProcess;
                    sp.info.backend = use_hyper ? "hyper" : "llama";
                    sp.info.has_mmproj = has_mm && !use_hyper;
                    break;
                }
            }
        }

        std::thread([this, hRead]() {
            char buf[2048];
            std::string acc;
            DWORD n = 0;
            while (ReadFile(hRead, buf, sizeof(buf) - 1, &n, nullptr) && n > 0) {
                buf[n] = '\0';
                acc.append(buf, n);
                size_t nl;
                while ((nl = acc.find('\n')) != std::string::npos) {
                    std::string line = acc.substr(0, nl);
                    acc.erase(0, nl + 1);
                    if (!line.empty() && line.back() == '\r') line.pop_back();
                    if (!line.empty()) append_log(line);
                }
            }
            CloseHandle(hRead);
        }).detach();

        for (int i = 0; i < 450; ++i) {
            if (cancel && cancel->load()) {
                stop_pool_slot(slot_id);
                err_out = "Cancelled";
                return false;
            }
            DWORD exit_code = STILL_ACTIVE;
            if (GetExitCodeProcess(pi.hProcess, &exit_code) && exit_code != STILL_ACTIVE) {
                err_out = "Slot exited early (code " + std::to_string(exit_code) + ")";
                stop_pool_slot(slot_id);
                return false;
            }
            if (i % 2 == 0) {
                std::string health = check_health(chosen_port);
                if (health == "ok") {
                    std::lock_guard<std::mutex> lk(mu_);
                    for (auto& sp : pool_slots_) {
                        if (sp.info.id == slot_id) {
                            sp.info.status = "ready";
                            sp.info.status_note = "Ready on " + sp.info.device_id + " (:" + std::to_string(chosen_port) + ")";
                            break;
                        }
                    }
                    return true;
                }
                if (health == "error") {
                    err_out = "Slot reported load error";
                    stop_pool_slot(slot_id);
                    return false;
                }
            }
            Sleep(200);
        }
        err_out = "Timed out waiting for slot /health";
        stop_pool_slot(slot_id);
        return false;
    }

    // --- Easy Model Installer: Curated + Live Hugging Face GGUF Search ---
    static std::vector<HfRepoHit> curated_models() {
        return {
            {"unsloth/Qwen3.5-0.8B-GGUF", 150000, "Tiny 0.8B — Ultra-fast (~90+ tok/s), great Swarm worker"},
            {"unsloth/Qwen3.5-2B-GGUF",   280000, "Compact 2B — Very fast (~45-55 tok/s on 8GB GPU)"},
            {"unsloth/Qwen3.5-4B-GGUF",   620000, "Balanced 4B — Best daily coding & chat on 8GB GPU"},
            {"unsloth/Qwen3.5-9B-GGUF",   540000, "Smart 9B — High reasoning & coding (fits 8GB VRAM @ 4K)"},
            {"Qwen/Qwen2.5-Coder-7B-Instruct-GGUF", 900000, "Pure Coder 7B — Fast non-thinking coding specialist"},
            {"bartowski/Meta-Llama-3.1-8B-Instruct-GGUF", 850000, "Llama 3.1 8B — Classic fast non-thinking chat"},
            {"unsloth/gemma-4-E4B-it-GGUF", 310000, "Gemma 4 E4B — Strong multimodal & long-context fit"},
        };
    }

    static std::vector<HfRepoHit> search_hf_gguf(const std::string& query) {
        std::vector<HfRepoHit> hits;
        std::string encoded;
        for (unsigned char c : query) {
            if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '/') encoded.push_back((char)c);
            else if (c == ' ') encoded += "%20";
            else {
                char b[8]; std::snprintf(b, sizeof(b), "%%%02X", (unsigned)c);
                encoded += b;
            }
        }
        std::string url = "https://huggingface.co/api/models?search=" + encoded + "+GGUF&limit=12&sort=downloads&direction=-1";
        auto r = http_request("GET", url, "", 10000);
        Json j;
        if (r.status == 200 && Json::parse(r.body, j) && j.is_array()) {
            for (const auto& item : j.aval) {
                std::string id = item.at("id").as_str();
                if (id.empty()) continue;
                HfRepoHit h;
                h.repo_id = id;
                h.downloads = item.at("downloads").as_i64(0);
                h.summary = "Downloads: " + std::to_string(h.downloads);
                hits.push_back(std::move(h));
            }
        }
        return hits;
    }

    static std::vector<HfGgufFile> list_hf_repo_ggufs(const std::string& repo_id, const HardwareProfile& hw) {
        std::vector<HfGgufFile> files;
        std::string url = "https://huggingface.co/api/models/" + repo_id + "/tree/main";
        auto r = http_request("GET", url, "", 10000);
        Json j;
        if (r.status == 200 && Json::parse(r.body, j) && j.is_array()) {
            for (const auto& item : j.aval) {
                std::string p = item.at("path").as_str();
                if (p.size() < 6 || p.substr(p.size() - 5) != ".gguf") continue;
                std::string low = p;
                std::transform(low.begin(), low.end(), low.begin(), [](unsigned char c) { return (char)std::tolower(c); });
                if (low.find("mmproj") != std::string::npos) continue;
                HfGgufFile f;
                f.filename = p;
                f.size_mb = (double)item.at("size").as_i64(0) / (1024.0 * 1024.0);
                f.fit_level = hw.classify_model_fit(f.size_mb);
                f.download_url = "https://huggingface.co/" + repo_id + "/resolve/main/" + p;
                files.push_back(std::move(f));
            }
        }
        std::sort(files.begin(), files.end(), [](const HfGgufFile& a, const HfGgufFile& b) {
            return a.size_mb < b.size_mb;
        });
        return files;
    }

    static fs::path resolve_hyper_engine_exe(const AppPaths& paths, const Settings& s) {
        std::error_code ec;
        if (!s.hyper_engine_path.empty()) {
            fs::path p(utf8_to_wide(s.hyper_engine_path));
            if (fs::exists(p, ec)) return p;
        }
        if (!s.workspace_dir.empty()) {
            fs::path wp = fs::path(utf8_to_wide(s.workspace_dir)) / L"hyper-engine.exe";
            if (fs::exists(wp, ec)) return wp;
        }
        fs::path app_he = paths.app_dir / L"hyper-engine.exe";
        if (fs::exists(app_he, ec)) return app_he;
        if (!paths.hyper_engine_exe.empty() && fs::exists(paths.hyper_engine_exe, ec)) return paths.hyper_engine_exe;
        return app_he;
    }

    // Probe HyperEngine (~5 ms GGUF header + GPU check) to decide whether to accelerate or fall back to llama.cpp
    static bool probe_hyper_engine(const AppPaths& paths, const Settings& s, const fs::path& model_path, int ctx_size, std::string& info_out) {
        fs::path he_exe = resolve_hyper_engine_exe(paths, s);
        if (!fs::exists(he_exe) || !fs::exists(model_path)) {
            info_out = "hyper-engine.exe or model missing";
            return false;
        }
        SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
        HANDLE hRead = nullptr, hWrite = nullptr;
        CreatePipe(&hRead, &hWrite, &sa, 0);
        SetHandleInformation(hRead, HANDLE_FLAG_INHERIT, 0);

        STARTUPINFOW si{};
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
        si.wShowWindow = SW_HIDE;
        si.hStdOutput = hWrite;
        si.hStdError  = hWrite;

        std::wostringstream cmd;
        cmd << L"\"" << he_exe.wstring() << L"\" --probe \"" << model_path.wstring()
            << L"\" -c " << std::max(512, ctx_size);
        std::wstring cmd_s = cmd.str();
        PROCESS_INFORMATION pi{};
        BOOL ok = CreateProcessW(nullptr, cmd_s.data(), nullptr, nullptr, TRUE,
            CREATE_NO_WINDOW, nullptr, he_exe.parent_path().c_str(), &si, &pi);
        CloseHandle(hWrite);
        if (!ok) {
            CloseHandle(hRead);
            info_out = "probe spawn failed";
            return false;
        }

        WaitForSingleObject(pi.hProcess, 5000);
        DWORD code = 2;
        GetExitCodeProcess(pi.hProcess, &code);
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);

        char buf[1024];
        DWORD n = 0;
        info_out.clear();
        while (ReadFile(hRead, buf, sizeof(buf) - 1, &n, nullptr) && n > 0) {
            buf[n] = '\0';
            info_out += buf;
        }
        CloseHandle(hRead);
        while (!info_out.empty() && (info_out.back() == '\r' || info_out.back() == '\n')) info_out.pop_back();
        return (code == 0);
    }

    static std::string resolve_mmproj_for_model(const AppPaths& paths, const Settings& s, const std::string& model_file) {
        std::string explicit_mm;
        auto it = s.model_presets.find(model_file);
        if (it != s.model_presets.end()) explicit_mm = it->second.mmproj_file;
        return find_matching_mmproj(paths.models_dir, model_file, explicit_mm);
    }

    static bool select_hyper_engine(
        const AppPaths& paths, const Settings& base_s, const HardwareProfile& hw,
        const fs::path& model_path, int ctx_size, int parallel_slots, std::string& probe_note,
        const std::string& explicit_device_id = "") {
        std::string mfile = model_path.filename().string();
        Settings s = effective_settings_for_model(base_s, mfile);
        std::string dev = !explicit_device_id.empty() ? explicit_device_id : s.preferred_device;
        if (!s.hyper_engine_experimental || s.engine_backend == "llama") {
            probe_note = "experimental hyper-engine disabled";
            return false;
        }
        fs::path he_exe = resolve_hyper_engine_exe(paths, s);
        std::error_code ec;
        if (!fs::exists(he_exe, ec)) {
            probe_note = "hyper-engine.exe not found";
            return false;
        }
        if (parallel_slots > 1) { probe_note = "multi-slot swarm uses llama.cpp"; return false; }
        if (dev == "CPU" || dev == "all" || (!dev.empty() && dev != "auto" && dev != "Vulkan0")) {
            probe_note = "device " + dev + " uses llama.cpp";
            return false;
        }
        if (s.engine_backend == "hyper") {
            probe_note = "forced experimental hyper-engine";
            return true;
        }
        if (s.offload_device != "vulkan" || s.gpu_layers == 0 || hw.vram_mb < 1500) {
            probe_note = "CPU/hybrid mode uses llama.cpp";
            return false;
        }
        if (!resolve_mmproj_for_model(paths, s, mfile).empty()) {
            probe_note = "multimodal mmproj uses llama.cpp";
            return false;
        }
        return probe_hyper_engine(paths, s, model_path, ctx_size, probe_note);
    }

    static int compute_effective_ctx(
        const AppPaths& paths, const Settings& s, const HardwareProfile& hw,
        const std::string& model_file, int requested_ctx = -1) {
        int effective_ctx = (requested_ctx > 0) ? requested_ctx : s.ctx_size;
        if (effective_ctx < 512) effective_ctx = 512;
        std::error_code ec;
        double mb = 2600.0;
        if (!model_file.empty()) {
            fs::path model_path = paths.models_dir / model_file;
            if (fs::exists(model_path, ec)) mb = (double)fs::file_size(model_path, ec) / (1024.0 * 1024.0);
        }
        if (s.auto_ctx_window && !s.fit_vram && s.offload_device != "cpu" && hw.vram_mb >= 2000) {
            int rec = hw.recommended_ctx_for_model(mb);
            if (effective_ctx > rec && mb > hw.vram_mb * 0.55) effective_ctx = rec;
        }
        return effective_ctx;
    }

    int current_active_ctx(const AppPaths& paths, const Settings& s, const HardwareProfile& hw) const {
        std::lock_guard<std::mutex> lk(mu_);
        if (active_ctx_ > 0 && current_model_ == s.target_model) return active_ctx_;
        return compute_effective_ctx(paths, s, hw, s.target_model, s.ctx_size);
    }

    static std::wstring build_hyper_launch_args_w(
        const AppPaths& paths, const Settings& s, const HardwareProfile& hw,
        const std::string& model_file, int port, int ctx_size) {
        fs::path he_exe = resolve_hyper_engine_exe(paths, s);
        fs::path model_path = paths.models_dir / model_file;
        int effective_ctx = compute_effective_ctx(paths, s, hw, model_file, ctx_size);
        std::wostringstream cmd;
        cmd << L"\"" << he_exe.wstring() << L"\""
            << L" -m \"" << model_path.wstring() << L"\""
            << L" -c " << effective_ctx
            << L" --host 127.0.0.1 --port " << port;
        if (s.spec_type == "none" || !s.ngram_spec_enabled) {
            cmd << L" --no-spec";
        }
        return cmd.str();
    }

    // Single source of truth for llama-server CLI args & Vulkan env vars (used by BOTH launch & Settings preview!)
    static std::wstring build_launch_args_w(
        const AppPaths& paths,
        const Settings& base_s,
        const HardwareProfile& hw,
        const std::string& model_file,
        int port,
        int ctx_size,
        bool is_main,
        int parallel_slots = 1,
        const std::string& explicit_device_id = "") {

        Settings s = effective_settings_for_model(base_s, model_file);
        fs::path model_path = paths.models_dir / model_file;
        int req_ctx = (ctx_size > 0 && ctx_size != base_s.ctx_size) ? ctx_size : s.ctx_size;
        int effective_ctx = compute_effective_ctx(paths, s, hw, model_file, req_ctx);

        std::string dev = !explicit_device_id.empty() ? explicit_device_id : s.preferred_device;
        bool use_cpu_only = (dev == "CPU") || (dev == "auto" && (s.offload_device == "cpu" || hw.vram_mb < 1024));

        int cram_mb = (s.low_ram_no_cram || s.is_hyper_mode()) ? 0 : std::max(0, s.cache_ram_mb);
        int threads = (s.cpu_threads > 0) ? s.cpu_threads
            : ((use_cpu_only || s.offload_device == "hybrid") ? std::max(2, hw.cpu_cores) : hw.recommended_threads);

        std::wostringstream cmd;
        cmd << L"\"" << paths.llama_server_exe.wstring() << L"\""
            << L" -m \"" << model_path.wstring() << L"\""
            << L" -c " << effective_ctx
            << L" -np " << std::max(1, parallel_slots)
            << L" -fa " << utf8_to_wide(s.flash_attn.empty() ? "on" : s.flash_attn)
            << L" -t " << threads;

        // Multimodal VLM vision projector (--mmproj)
        std::string mmproj = resolve_mmproj_for_model(paths, s, model_file);
        if (!mmproj.empty()) {
            fs::path mmp(utf8_to_wide(mmproj));
            if (!mmp.is_absolute()) mmp = paths.models_dir / mmp;
            std::error_code ec;
            if (fs::exists(mmp, ec)) {
                cmd << L" --mmproj \"" << mmp.wstring() << L"\"";
            }
        }

        if (s.cpu_threads_batch > 0) cmd << L" -tb " << s.cpu_threads_batch;
        if (s.batch_size > 0 && s.batch_size != 2048) cmd << L" -b " << s.batch_size;
        if (s.ubatch_size > 0 && s.ubatch_size != 512) cmd << L" -ub " << s.ubatch_size;

        cmd << L" --poll " << std::max(0, std::min(100, s.cpu_poll))
            << L" --prio " << std::max(-1, std::min(2, s.cpu_priority))
            << L" --no-webui"
            << (parallel_slots <= 1 ? L" --no-cont-batching" : L"")
            << L" -cram " << cram_mb
            << L" --load-mode " << utf8_to_wide(s.load_mode.empty() ? "dio" : s.load_mode)
            << L" --reasoning-format deepseek"
            << L" --host 127.0.0.1 --port " << port;

        if (s.engine_sleep_idle && is_main) {
            cmd << L" --sleep-idle-seconds 300";
        }

        // GPU / Multi-GPU / iGPU / Hybrid / CPU+RAM Offloading
        if (use_cpu_only) {
            cmd << L" --device none -ngl 0";
        } else {
            int ngl = std::max(0, std::min(999, s.gpu_layers));
            if (dev == "all") {
                cmd << L" -ngl " << ngl;
            } else {
                std::string vk_dev = (dev.empty() || dev == "auto") ? "Vulkan0" : dev;
                cmd << L" --device " << utf8_to_wide(vk_dev) << L" -ngl " << ngl;
            }
            if (!s.split_mode.empty() && s.split_mode != "layer") {
                cmd << L" --split-mode " << utf8_to_wide(s.split_mode);
            }
            cmd << (s.fit_vram ? L" --fit on" : L" --fit off");
        }

        // KV Cache & Host Op Offloading (GPU VRAM vs System RAM)
        if (!s.kv_offload_gpu) cmd << L" -nkvo";
        if (!s.op_offload_gpu) cmd << L" --no-op-offload";
        std::string eff_kv = s.kv_cache_type.empty() ? "f16" : s.kv_cache_type;
        if (parallel_slots > 1 && eff_kv == "f16") eff_kv = "q8_0";
        if (eff_kv != "f16") {
            std::wstring kt = utf8_to_wide(eff_kv);
            cmd << L" -ctk " << kt << L" -ctv " << kt;
        }

        // MoE CPU Expert Offloading & Custom Tensor Overrides
        if (s.cpu_moe_layers < 0) cmd << L" --cpu-moe";
        else if (s.cpu_moe_layers > 0) cmd << L" --n-cpu-moe " << s.cpu_moe_layers;
        if (!s.override_tensor.empty()) cmd << L" -ot " << utf8_to_wide(s.override_tensor);

        // Speculative decoding (also enabled on worker instances for zero-VRAM coding speedup!)
        std::string spec = s.spec_type.empty() ? (s.ngram_spec_enabled ? "ngram-mod" : "none") : s.spec_type;
        if (spec != "none") {
            if (spec == "ngram-mod") {
                cmd << L" --spec-type ngram-mod --spec-ngram-mod-n-min 12 --spec-ngram-mod-n-max 48 --spec-ngram-mod-n-match 10";
            } else {
                cmd << L" --spec-type " << utf8_to_wide(spec);
            }
        }

        if (!s.extra_server_args.empty()) {
            cmd << L" " << utf8_to_wide(s.extra_server_args);
        }
        return cmd.str();
    }

    static std::string build_launch_preview(const AppPaths& paths, const Settings& s, const HardwareProfile& hw) {
        std::error_code ec;
        fs::path he_exe = resolve_hyper_engine_exe(paths, s);
        if (s.hyper_engine_experimental && s.engine_backend != "llama" && fs::exists(he_exe, ec)) {
            std::string hcmd = wide_to_utf8(build_hyper_launch_args_w(paths, s, hw, s.target_model, s.server_port, s.ctx_size));
            size_t sp = hcmd.find(" -m ");
            if (sp != std::string::npos) hcmd = "hyper-engine.exe" + hcmd.substr(sp);
            return std::string("ENGINE: [EXPERIMENTAL] Hyper-Engine (")
                + (s.engine_backend == "hyper" ? "forced" : "auto fallback -> llama.cpp") + ")\n" + hcmd;
        }
        bool use_gfx = s.auto_optimize_hw ? hw.is_amd_polaris : s.vk_allow_graphics_queue;
        bool use_no8 = s.auto_optimize_hw ? hw.is_amd_polaris : s.vk_avoid_8bit_vectors;
        bool use_asy = s.auto_optimize_hw ? hw.is_amd_polaris : s.vk_async_transfer;
        bool use_nma = s.auto_optimize_hw ? hw.is_amd_polaris : s.vk_disable_multi_add;
        std::ostringstream env;
        if (s.offload_device != "cpu") {
            env << "VK_ENV: ";
            bool any = false;
            auto add = [&](const char* k, bool on) { if (on) { if (any) env << " "; env << k << "=1"; any = true; } };
            add("ALLOW_GFX_Q", use_gfx);
            add("AVOID_8BIT", use_no8);
            add("ASYNC_XFER", use_asy);
            add("NO_MULTI_ADD", use_nma);
            if (!any) env << "(all off)";
            env << "\n";
        } else {
            env << "MODE: Pure CPU + System RAM (0 MB VRAM)\n";
        }
        std::string full = wide_to_utf8(build_launch_args_w(paths, s, hw, s.target_model, s.server_port, s.ctx_size, true, 1));
        size_t sp = full.find(" -m ");
        if (sp != std::string::npos) full = "llama-server.exe" + full.substr(sp);
        return env.str() + full;
    }

private:
    bool launch_instance(
        const AppPaths& paths,
        const Settings& s,
        const HardwareProfile& hw,
        const std::string& model_file,
        int port,
        int ctx_size,
        bool is_main,
        std::string& status_msg,
        int parallel_slots = 1,
        std::atomic<bool>* cancel = nullptr) {

        fs::path model_path = paths.models_dir / model_file;
        if (!fs::exists(model_path)) {
            status_msg = "Model not found: " + model_file;
            return false;
        }

        std::string probe_note;
        bool use_hyper = select_hyper_engine(paths, s, hw, model_path, ctx_size, parallel_slots, probe_note);
        if (use_hyper) {
            append_log("[HyperChat] HyperEngine probe PASS: " + probe_note);
        } else {
            append_log("[HyperChat] Using llama.cpp (" + probe_note + ")");
            if (!fs::exists(paths.llama_server_exe)) {
                status_msg = "llama-server.exe not found at " + wide_to_utf8(paths.llama_server_exe.wstring());
                return false;
            }
        }

        // Build custom environment block with Polaris/Vulkan optimizations (for llama.cpp)
        auto set_env_local = [&](const wchar_t* name, bool on) {
            SetEnvironmentVariableW(name, on ? L"1" : nullptr);
        };
        bool use_polaris_gfx = s.auto_optimize_hw ? hw.is_amd_polaris : s.vk_allow_graphics_queue;
        bool use_no8bit = s.auto_optimize_hw ? hw.is_amd_polaris : s.vk_avoid_8bit_vectors;
        bool use_async = s.auto_optimize_hw ? hw.is_amd_polaris : s.vk_async_transfer;
        bool use_nomadd = s.auto_optimize_hw ? hw.is_amd_polaris : s.vk_disable_multi_add;
        set_env_local(L"GGML_VK_ALLOW_GRAPHICS_QUEUE", use_polaris_gfx);
        set_env_local(L"GGML_VK_AVOID_8BIT_VECTORS", use_no8bit);
        set_env_local(L"GGML_VK_ASYNC_USE_TRANSFER_QUEUE", use_async);
        set_env_local(L"GGML_VK_DISABLE_MULTI_ADD", use_nomadd);

        auto spawn_backend = [&](bool as_hyper) -> bool {
            SECURITY_ATTRIBUTES sa{};
            sa.nLength = sizeof(sa);
            sa.bInheritHandle = TRUE;
            HANDLE hRead = nullptr, hWrite = nullptr;
            CreatePipe(&hRead, &hWrite, &sa, 0);
            SetHandleInformation(hRead, HANDLE_FLAG_INHERIT, 0);

            STARTUPINFOW si{};
            si.cb = sizeof(si);
            si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
            si.wShowWindow = SW_HIDE;
            si.hStdOutput = hWrite;
            si.hStdError = hWrite;
            si.hStdInput = nullptr;

            PROCESS_INFORMATION pi{};
            std::wstring cmdline = as_hyper
                ? build_hyper_launch_args_w(paths, s, hw, model_file, port, ctx_size)
                : build_launch_args_w(paths, s, hw, model_file, port, ctx_size, is_main, parallel_slots);
            fs::path workdir = as_hyper ? resolve_hyper_engine_exe(paths, s).parent_path() : paths.llama_server_exe.parent_path();
            append_log(std::string("[HyperChat] Launch (") + (as_hyper ? "HyperEngine" : "llama.cpp") + "): " + wide_to_utf8(cmdline));

            BOOL ok = CreateProcessW(nullptr, cmdline.data(), nullptr, nullptr, TRUE,
                CREATE_NO_WINDOW, nullptr, workdir.c_str(), &si, &pi);
            CloseHandle(hWrite);

            if (!ok) {
                CloseHandle(hRead);
                status_msg = "CreateProcessW failed (" + std::to_string(GetLastError()) + ")";
                return false;
            }

            if (job_) AssignProcessToJobObject(job_, pi.hProcess);
            CloseHandle(pi.hThread);

            {
                std::lock_guard<std::mutex> lk(mu_);
                if (is_main) {
                    main_proc_ = pi.hProcess;
                    current_model_ = model_file;
                    main_slots_ = parallel_slots;
                    active_ctx_ = compute_effective_ctx(paths, s, hw, model_file, ctx_size);
                } else {
                    worker_proc_ = pi.hProcess;
                    worker_model_ = model_file;
                    worker_slots_ = parallel_slots;
                    last_worker_activity_ms_.store(GetTickCount64());
                }
            }

            std::thread([this, hRead]() {
                char buf[2048];
                std::string acc;
                DWORD n = 0;
                while (ReadFile(hRead, buf, sizeof(buf) - 1, &n, nullptr) && n > 0) {
                    buf[n] = '\0';
                    acc.append(buf, n);
                    size_t nl;
                    while ((nl = acc.find('\n')) != std::string::npos) {
                        std::string line = acc.substr(0, nl);
                        acc.erase(0, nl + 1);
                        if (!line.empty() && line.back() == '\r') line.pop_back();
                        if (!line.empty()) append_log(line);
                    }
                }
                CloseHandle(hRead);
            }).detach();

            // Wait up to 90s for /health == ok (handles 9B loading cleanly; aborts quickly on cancel!)
            for (int i = 0; i < 450; ++i) {
                if (cancel && cancel->load()) {
                    if (is_main) stop_main(); else stop_worker();
                    status_msg = "Cancelled";
                    return false;
                }
                DWORD exit_code = STILL_ACTIVE;
                if (GetExitCodeProcess(pi.hProcess, &exit_code) && exit_code != STILL_ACTIVE) {
                    status_msg = "Engine exited early (code " + std::to_string(exit_code) + ")";
                    return false;
                }
                if (i % 2 == 0) {
                    std::string health = check_health(port);
                    if (health == "ok") {
                        status_msg = std::string("Ready on ") + hw.gpu_name + (as_hyper ? " [HyperEngine]" : " [llama.cpp]");
                        return true;
                    }
                    if (health == "error") {
                        status_msg = "Engine reported load error";
                        return false;
                    }
                }
                Sleep(200);
            }
            status_msg = "Timed out waiting for engine /health";
            return false;
        };

        if (spawn_backend(use_hyper)) return true;
        if (cancel && cancel->load()) return false;

        // Automatic safety fallback: if HyperEngine failed in "auto" mode, seamlessly start llama-server.exe!
        if (use_hyper && s.engine_backend != "hyper" && fs::exists(paths.llama_server_exe)) {
            append_log("[HyperChat] HyperEngine failed (" + status_msg + ") -> falling back to llama.cpp!");
            if (is_main) stop_main(); else stop_worker();
            Sleep(200);
            return spawn_backend(false);
        }
        return false;
    }

    HANDLE job_ = nullptr;
    mutable std::mutex mu_;
    HANDLE main_proc_ = nullptr;
    HANDLE worker_proc_ = nullptr;
    std::string current_model_;
    std::string worker_model_;
    int main_slots_ = 1;
    int worker_slots_ = 0;
    int active_ctx_ = 0;
    std::atomic<uint64_t> last_worker_activity_ms_{0};

    struct PoolSlotProc {
        PoolSlot info;
        HANDLE proc = nullptr;
    };
    std::vector<PoolSlotProc> pool_slots_;
    int next_slot_seq_ = 0;

    mutable std::mutex log_mu_;
    std::deque<std::string> logs_;
};

} // namespace hc
