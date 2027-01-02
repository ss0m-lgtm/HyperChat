#pragma once
#include "hw_detect.hpp"
#include "json.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <random>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

namespace hc {

namespace fs = std::filesystem;

struct Attachment {
    std::string name;
    std::string path;
    std::string content;
    uint64_t size_bytes = 0;
    bool is_image = false;
    std::string mime_type;
};

struct ToolCallEvent {
    std::string id;
    std::string name;
    std::string arguments;
    std::string output;
    std::string status = "done"; // pending_review | running | done | denied | error
};

struct SwarmWorkerResult {
    std::string name;
    std::string role;
    std::string model;
    std::string skill;
    std::string task;
    std::string reasoning;
    std::string output;
    std::string status = "done"; // queued | running | done | error
    double tps = 0.0;
    double elapsed = 0.0;
    int wave = 1;
    std::vector<ToolCallEvent> tool_calls;
};

struct MessageStats {
    int tokens = 0;
    double elapsed = 0.0;
    double tps = 0.0;
    int prompt_tokens = 0;
    double prompt_tps = 0.0;
    std::string model;
    int draft_accepted = 0;
    int draft_total = 0;
};

struct ChatMessage {
    std::string id;
    std::string role = "user"; // user | assistant
    std::string content;
    std::string reasoning;
    std::string active_skill;
    std::vector<Attachment> attachments;
    std::vector<ToolCallEvent> tool_calls;
    std::vector<SwarmWorkerResult> swarm_results;
    MessageStats stats;
    int64_t timestamp = 0;
    bool reasoning_expanded = false;
    bool reasoning_user_override = false;
};

struct Conversation {
    std::string id;
    std::string title = "New chat";
    std::string system_message;
    std::vector<ChatMessage> messages;
    int64_t created_at = 0;
    int64_t updated_at = 0;
    double avg_prefill_tps = 0.0;
    double avg_decode_tps = 0.0;
    int speed_samples = 0;
};

struct McpServerConfig {
    std::string name;
    std::string url;
    bool is_local_stdio = false;
    std::string command;
    std::string args;
    std::string description;
    bool auth_enabled = false;
    std::string auth_token;
    bool enabled = true;
};

struct ModelInfo {
    std::string filename;
    std::string full_path;
    std::string family;     // e.g. "Qwen3.5"
    std::string size_badge; // e.g. "4B"
    std::string quant;      // e.g. "Q4_K_M"
    double size_mb = 0.0;
    bool has_reasoning = true;
    bool has_tools = true;
    bool has_vision = false;
    bool has_mmproj = false;
    std::string mmproj_file;
    int fit_level = 0;      // 0=Fast, 1=Tight, 2=Too Big
};

struct ModelPreset {
    int ctx_size = 0;              // 0 = inherit global
    int gpu_layers = -1;           // -1 = inherit global
    std::string device_id;         // "" = inherit global ("Vulkan0" | "Vulkan1" | "all" | "CPU")
    std::string engine_backend;    // "" = inherit global ("llama" | "auto" | "hyper")
    std::string mmproj_file;       // "" = auto-detect in models_dir
    double temperature = -1.0;     // <0 = inherit global
    int top_k = -1;                // <0 = inherit global
    double top_p = -1.0;           // <0 = inherit global
    double min_p = -1.0;           // <0 = inherit global
    double repeat_penalty = -1.0;  // <0 = inherit global
    std::string extra_args;

    bool is_empty() const {
        return ctx_size <= 0 && gpu_layers < 0 && device_id.empty() && engine_backend.empty() &&
               mmproj_file.empty() && temperature < 0.0 && top_k < 0 && top_p < 0.0 &&
               min_p < 0.0 && repeat_penalty < 0.0 && extra_args.empty();
    }
};

struct Settings {
    // General (Screenshots 6 & 7)
    std::string theme = "dark"; // system | light | dark
    bool send_on_enter = true;
    bool show_statistics = true;
    std::string system_message = "You are a helpful assistant. Answer briefly and ask when something is unclear.";
    bool show_advanced = true;
    bool offline_mode = false;
    bool notify_on_permission = true;
    bool notify_on_finish = true;

    // Appearance, Animations & Hyper Mode
    bool anim_smooth_scroll = true;
    bool anim_transitions = true;
    bool anim_sidebar_pulse = true;
    bool anim_hover = true;
    bool appear_rounded_aa = true;
    bool appear_rich_surfaces = true;
    std::string accent_color = "blue"; // blue | purple | emerald | amber | crimson | mono
    double ui_font_scale = 1.0;        // 0.90 | 1.00 | 1.10

    bool is_hyper_mode() const {
        return !anim_smooth_scroll && !anim_transitions && !anim_sidebar_pulse &&
               !anim_hover && !appear_rounded_aa && !appear_rich_surfaces;
    }

    int active_visual_count() const {
        return (int)anim_smooth_scroll + (int)anim_transitions + (int)anim_sidebar_pulse +
               (int)anim_hover + (int)appear_rounded_aa + (int)appear_rich_surfaces;
    }

    void set_hyper_mode(bool on) {
        bool v = !on;
        anim_smooth_scroll = v;
        anim_transitions = v;
        anim_sidebar_pulse = v;
        anim_hover = v;
        appear_rounded_aa = v;
        appear_rich_surfaces = v;
    }

    // Chat (Screenshots 8 & 9)
    bool conversation_tabs = false;
    bool parse_pdf_as_image = true;
    int pdf_image_dpi = 108;
    bool show_work_in_progress = true;
    bool disable_auto_scroll = false;
    bool generate_title_with_llm = true;
    std::string title_prompt =
        "Based on the following interaction, generate a short, concise title (maximum 6-8 words) that captures the main topic. Return ONLY the title text, nothing else. Do not use quotes.\n\nUser: {{USER}}\n\nAssistant: {{ASSISTANT}}\n\nTitle:";
    std::string reasoning_effort = "medium"; // off | low | medium | high | max
    bool hyper_context = false;              // Ultra-concise context-saving mode

    // Models (Screenshots 10 & 11)
    bool search_hf_models = true;
    std::string model_name_format = "short"; // short | detailed | raw
    bool group_models_by_family = true;
    bool show_model_capabilities = true;
    std::string target_model;
    int ctx_size = 8192;
    bool auto_ctx_window = true;
    bool auto_optimize_hw = true;
    bool vk_allow_graphics_queue = true;
    bool vk_avoid_8bit_vectors = true;
    bool vk_async_transfer = true;
    bool vk_disable_multi_add = true;
    bool ngram_spec_enabled = true;
    bool low_ram_no_cram = false;
    bool engine_sleep_idle = false;

    // Performance & Offloading (GPU / RAM / CPU experimentation)
    bool hyper_engine_experimental = false; // Opt-in Experimental custom hyper-engine.exe
    std::string hyper_engine_path;          // Optional explicit path override (blank = auto-discover)
    std::string engine_backend = "llama";   // llama | auto (HyperEngine + fallback) | hyper (force)
    std::string offload_device = "vulkan"; // vulkan | hybrid | cpu
    std::string preferred_device = "auto"; // auto | Vulkan0 | Vulkan1 | all | CPU
    std::string split_mode = "layer";      // layer | row | none
    int gpu_layers = 99;                   // -ngl (0 = all CPU/RAM, 99 = all GPU)
    bool kv_offload_gpu = true;            // true = -kvo (VRAM), false = -nkvo (System RAM)
    bool op_offload_gpu = true;            // true = --op-offload, false = --no-op-offload
    bool fit_vram = false;                 // --fit on/off (auto-spill layers to RAM)
    int cpu_moe_layers = 0;                // 0 = off, -1 = --cpu-moe (all MoE on CPU), >0 = --n-cpu-moe N
    std::string override_tensor;           // -ot e.g. blk\..*\.ffn_.*=CPU
    std::string kv_cache_type = "f16";     // f16 | q8_0 | q4_0
    std::string load_mode = "dio";         // dio | mmap | mlock | auto
    int cache_ram_mb = 256;                // -cram MiB (0 = disabled, saves RAM)
    int cpu_threads = 0;                   // 0 = auto recommended, >0 = explicit -t
    int cpu_threads_batch = 0;             // 0 = same as -t, >0 = explicit -tb
    int batch_size = 2048;                 // -b logical batch
    int ubatch_size = 512;                 // -ub physical micro-batch
    std::string flash_attn = "on";         // on | auto | off
    int cpu_priority = 2;                  // -1=low, 0=normal, 1=medium, 2=high
    int cpu_poll = 0;                      // 0..100 (0 = 0% idle CPU)
    std::string spec_type = "ngram-mod";   // ngram-mod | ngram-simple | ngram-cache | none

    // Hyper Agent & Tools (User's 3 Toggleable Superpowers!)
    bool computer_use_enabled = false;
    std::string computer_use_mode = "closed_request"; // turbo | request_review | closed_turbo | closed_request
    std::string workspace_dir;
    std::string allowed_files_csv;

    bool skills_enabled = true;  // Strictly on-demand when user types /skill

    bool swarming_enabled = false;
    int swarm_max_workers = 3;
    std::string swarm_mode = "auto";     // auto | speed | quality
    bool swarm_auto_verify = false;      // Instruct Lead to append Verifier wave on coding tasks
    int swarm_worker_timeout_sec = 90;   // Per-worker SSE receive timeout

    // Experimental: Code Pager (Low-Context Coding Engine for 4K-8K models)
    bool code_pager_enabled = false;
    bool code_pager_auto_mask = true;
    int code_pager_budget_tokens = 0; // 0 = Auto (clamp(ctx_size * 30 / 100, 900, 3200)), or 1024/2048/3072

    // MCP (Screenshots 12 & 13)
    bool mcp_enabled = false;
    bool web_access_enabled = false;
    std::vector<McpServerConfig> mcp_servers;

    // Voice (Whisper STT + Windows SAPI / Piper Neural TTS)
    bool transcribe_voice = true;
    bool boost_quiet_speech = true;
    bool noise_suppression = false;
    bool echo_cancellation = false;
    bool automatic_gain = false;
    bool voice_tts_enabled = false;
    std::string voice_whisper_exe;
    std::string voice_stt_model;
    std::string voice_piper_exe;
    std::string voice_tts_model;
    std::string voice_tts_engine = "sapi"; // sapi | piper
    bool voice_auto_send = false;
    std::string voice_language = "auto";

    // Developer / Sampling
    double temperature = 0.7;
    double top_p = 0.9;
    int top_k = 40;
    double min_p = 0.05;
    double repeat_penalty = 1.05;
    double presence_penalty = 0.0;
    double frequency_penalty = 0.0;
    int64_t seed = -1; // -1 = random
    int max_tokens = -1; // -1 = unlimited (full remaining context window)
    int server_port = 8080;
    std::string extra_server_args;
    std::unordered_map<std::string, ModelPreset> model_presets;

    // Vision Studio (Image & Video generation via stable-diffusion.cpp)
    std::string vision_sd_cli_path;
    std::string vision_extra_models_dir;
    std::string vision_mode = "image";     // image | video
    std::string vision_recipe = "auto";    // auto | sd15 | sdxl | flux | wan | custom
    std::string vision_model;
    std::string vision_vae;
    std::string vision_clip_l;
    std::string vision_t5xxl;
    std::string vision_lora_dir;
    std::string vision_init_image;
    int vision_width = 512;
    int vision_height = 512;
    int vision_steps = 20;
    double vision_cfg_scale = 7.0;
    std::string vision_sampler = "euler_a";
    std::string vision_scheduler = "discrete";
    int64_t vision_seed = -1;
    int vision_batch = 1;
    int vision_clip_skip = -1;
    double vision_strength = 0.75;
    int vision_video_frames = 33;
    int vision_video_fps = 16;
    double vision_flow_shift = 3.0;
    std::string vision_video_format = "avi"; // avi | webp | webm
    bool vision_offload_cpu = true;
    bool vision_clip_on_cpu = true;
    bool vision_vae_tiling = true;
    bool vision_vae_on_cpu = false;
    bool vision_flash_attn = true;
    bool vision_auto_pause_llm = true;
    std::string vision_weight_type = "auto"; // auto | f16 | q8_0 | q4_0 | q4_k
    int vision_threads = 0;
    bool vision_advanced_mode = false;
    double vision_guidance = 3.5;
    std::string vision_rng = "cuda"; // cuda | std_default
    std::string vision_extra_args;
};

inline int64_t now_unix() {
    return std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}

inline std::string make_id() {
    static std::mt19937_64 rng((uint64_t)std::chrono::high_resolution_clock::now().time_since_epoch().count());
    static const char* hex = "0123456789abcdef";
    std::string out(12, '0');
    uint64_t v = rng();
    for (int i = 0; i < 12; ++i) {
        out[i] = hex[(v >> ((i * 4) % 60)) & 0xF];
        if (i == 7) v = rng();
    }
    return out;
}

inline std::string relative_time_str(int64_t ts) {
    int64_t diff = std::max<int64_t>(0, now_unix() - ts);
    if (diff < 60) return "just now";
    if (diff < 3600) {
        int64_t m = diff / 60;
        return std::to_string(m) + (m == 1 ? " minute ago" : " minutes ago");
    }
    if (diff < 86400) {
        int64_t h = diff / 3600;
        return std::to_string(h) + (h == 1 ? " hour ago" : " hours ago");
    }
    int64_t d = diff / 86400;
    return std::to_string(d) + (d == 1 ? " day ago" : " days ago");
}

inline int estimate_tokens(const std::string& s) {
    if (s.empty()) return 0;
    return std::max(1, (int)(s.size() / 4));
}

inline std::string read_text_file(const fs::path& p) {
    std::ifstream ifs(p, std::ios::binary);
    if (!ifs) return {};
    std::ostringstream oss;
    oss << ifs.rdbuf();
    return oss.str();
}

inline bool write_text_file(const fs::path& p, const std::string& content) {
    std::error_code ec;
    fs::create_directories(p.parent_path(), ec);
    std::ofstream ofs(p, std::ios::binary | std::ios::trunc);
    if (!ofs) return false;
    ofs.write(content.data(), (std::streamsize)content.size());
    return ofs.good();
}

inline std::string base64_encode(const std::string& raw) {
    static const char* kTbl = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((raw.size() + 2) / 3) * 4);
    size_t i = 0;
    while (i + 3 <= raw.size()) {
        uint32_t v = ((uint8_t)raw[i] << 16) | ((uint8_t)raw[i + 1] << 8) | (uint8_t)raw[i + 2];
        out.push_back(kTbl[(v >> 18) & 63]);
        out.push_back(kTbl[(v >> 12) & 63]);
        out.push_back(kTbl[(v >> 6) & 63]);
        out.push_back(kTbl[v & 63]);
        i += 3;
    }
    if (i < raw.size()) {
        uint32_t v = ((uint8_t)raw[i] << 16);
        if (i + 1 < raw.size()) v |= ((uint8_t)raw[i + 1] << 8);
        out.push_back(kTbl[(v >> 18) & 63]);
        out.push_back(kTbl[(v >> 12) & 63]);
        out.push_back((i + 1 < raw.size()) ? kTbl[(v >> 6) & 63] : '=');
        out.push_back('=');
    }
    return out;
}

inline std::string guess_image_mime(const fs::path& p) {
    std::string ext = p.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return (char)std::tolower(c); });
    if (ext == ".png") return "image/png";
    if (ext == ".jpg" || ext == ".jpeg") return "image/jpeg";
    if (ext == ".webp") return "image/webp";
    if (ext == ".gif") return "image/gif";
    if (ext == ".bmp") return "image/bmp";
    return {};
}

inline std::string find_matching_mmproj(const fs::path& models_dir, const std::string& model_file, const std::string& explicit_mmproj = "") {
    std::error_code ec;
    if (!explicit_mmproj.empty()) {
        fs::path ep(utf8_to_wide(explicit_mmproj));
        if (fs::exists(ep, ec)) return explicit_mmproj;
        fs::path mp = models_dir / ep;
        if (fs::exists(mp, ec)) return mp.filename().string();
    }
    if (model_file.empty() || !fs::exists(models_dir, ec)) return {};

    std::vector<std::string> mmprojs;
    for (const auto& entry : fs::directory_iterator(models_dir, ec)) {
        if (!entry.is_regular_file() || entry.path().extension() != ".gguf") continue;
        std::string fn = entry.path().filename().string();
        std::string low = fn;
        std::transform(low.begin(), low.end(), low.begin(), [](unsigned char c) { return (char)std::tolower(c); });
        if (low.find("mmproj") != std::string::npos) mmprojs.push_back(fn);
    }
    if (mmprojs.empty()) return {};

    auto tokenize = [](const std::string& s) {
        std::vector<std::string> toks;
        std::string cur;
        for (unsigned char c : s) {
            if (std::isalnum(c)) cur.push_back((char)std::tolower(c));
            else if (!cur.empty()) { toks.push_back(cur); cur.clear(); }
        }
        if (!cur.empty()) toks.push_back(cur);
        return toks;
    };
    auto mtoks = tokenize(model_file);
    std::string mlow = model_file;
    std::transform(mlow.begin(), mlow.end(), mlow.begin(), [](unsigned char c) { return (char)std::tolower(c); });
    bool looks_vlm = (mlow.find("vl") != std::string::npos || mlow.find("vision") != std::string::npos ||
                      mlow.find("gemma4") != std::string::npos || mlow.find("gemma-4") != std::string::npos ||
                      mlow.find("llava") != std::string::npos || mlow.find("minicpm") != std::string::npos ||
                      mlow.find("qwen2.5-vl") != std::string::npos || mlow.find("qwen3-vl") != std::string::npos ||
                      mlow.find("qwen3.5") != std::string::npos);

    std::string best;
    int best_score = 0;
    for (const auto& cand : mmprojs) {
        auto ctoks = tokenize(cand);
        int score = 0;
        for (const auto& t : ctoks) {
            if (t == "mmproj" || t == "gguf" || t == "f16" || t == "bf16" || t == "q8" || t == "f32" || t.size() < 2) continue;
            if (std::find(mtoks.begin(), mtoks.end(), t) != mtoks.end()) score += (t.size() >= 4 ? 3 : 2);
        }
        if (score > best_score) { best_score = score; best = cand; }
    }
    if (best_score >= 2) return best;
    if (mmprojs.size() == 1 && looks_vlm) return mmprojs[0];
    return {};
}

inline Settings effective_settings_for_model(const Settings& base, const std::string& model_file) {
    Settings eff = base;
    if (model_file.empty()) return eff;
    auto it = base.model_presets.find(model_file);
    if (it == base.model_presets.end()) return eff;
    const auto& pr = it->second;
    if (pr.ctx_size > 0) eff.ctx_size = pr.ctx_size;
    if (pr.gpu_layers >= 0) eff.gpu_layers = pr.gpu_layers;
    if (!pr.device_id.empty()) {
        eff.preferred_device = pr.device_id;
        if (pr.device_id == "CPU") { eff.offload_device = "cpu"; eff.gpu_layers = 0; }
        else if (eff.offload_device == "cpu") { eff.offload_device = "vulkan"; }
    }
    if (!pr.engine_backend.empty()) {
        eff.engine_backend = pr.engine_backend;
        if (pr.engine_backend != "llama") eff.hyper_engine_experimental = true;
    }
    if (pr.temperature >= 0.0) eff.temperature = pr.temperature;
    if (pr.top_k >= 0) eff.top_k = pr.top_k;
    if (pr.top_p >= 0.0) eff.top_p = pr.top_p;
    if (pr.min_p >= 0.0) eff.min_p = pr.min_p;
    if (pr.repeat_penalty >= 0.0) eff.repeat_penalty = pr.repeat_penalty;
    if (!pr.extra_args.empty()) {
        eff.extra_server_args = eff.extra_server_args.empty() ? pr.extra_args : (eff.extra_server_args + " " + pr.extra_args);
    }
    return eff;
}

struct AppPaths {
    fs::path app_dir;
    fs::path data_dir;
    fs::path chats_dir;
    fs::path exports_dir;
    fs::path swarm_logs_dir;
    fs::path skills_dir;
    fs::path models_dir;
    fs::path llama_server_exe;
    fs::path hyper_engine_exe;
    fs::path settings_file;
    fs::path vision_dir;
    fs::path vision_bin_dir;
    fs::path vision_models_dir;
    fs::path vision_outputs_dir;
    fs::path voice_dir;
    fs::path voice_bin_dir;
    fs::path voice_models_dir;
    fs::path voice_tts_dir;
    fs::path voice_tmp_dir;

    static AppPaths resolve() {
        AppPaths p;
        p.app_dir = get_exe_dir();
        // If running from build/ or similar, step up if src/ exists in parent
        if (fs::exists(p.app_dir.parent_path() / "src") && !fs::exists(p.app_dir / "src")) {
            p.app_dir = p.app_dir.parent_path();
        }
        p.data_dir = p.app_dir / "data";
        p.chats_dir = p.data_dir / "chats";
        p.exports_dir = p.data_dir / "exports";
        p.swarm_logs_dir = p.data_dir / "swarm_logs";
        p.skills_dir = p.app_dir / "skills";
        p.settings_file = p.data_dir / "settings.json";
        p.vision_dir = p.app_dir / "vision";
        p.vision_bin_dir = p.vision_dir / "bin";
        p.vision_models_dir = p.vision_dir / "models";
        p.vision_outputs_dir = p.data_dir / "vision_outputs";
        p.voice_dir = p.app_dir / "voice";
        p.voice_bin_dir = p.voice_dir / "bin";
        p.voice_models_dir = p.voice_dir / "models";
        p.voice_tts_dir = p.voice_dir / "tts";
        p.voice_tmp_dir = p.data_dir / "voice_tmp";

        // Auto-discover llama-server.exe and models/ (local first, then sibling ../local-llm)
        fs::path local_models = p.app_dir / "models";
        fs::path sibling_models = p.app_dir.parent_path() / "local-llm" / "models";
        if (fs::exists(local_models) && !fs::is_empty(local_models)) {
            p.models_dir = local_models;
        } else if (fs::exists(sibling_models)) {
            p.models_dir = sibling_models;
        } else {
            p.models_dir = local_models;
        }

        fs::path local_srv = p.app_dir / "llama" / "llama-server.exe";
        fs::path sibling_srv = p.app_dir.parent_path() / "local-llm" / "llama" / "llama-server.exe";
        if (fs::exists(local_srv)) p.llama_server_exe = local_srv;
        else if (fs::exists(sibling_srv)) p.llama_server_exe = sibling_srv;
        else p.llama_server_exe = local_srv;

        fs::path local_he = p.app_dir / "hyper-engine.exe";
        fs::path sibling_he = p.app_dir.parent_path() / "HyperEngine" / "build" / "hyper-engine.exe";
        if (fs::exists(local_he)) p.hyper_engine_exe = local_he;
        else if (fs::exists(sibling_he)) p.hyper_engine_exe = sibling_he;
        else p.hyper_engine_exe = local_he;

        std::error_code ec;
        fs::create_directories(p.data_dir, ec);
        fs::create_directories(p.chats_dir, ec);
        fs::create_directories(p.exports_dir, ec);
        fs::create_directories(p.swarm_logs_dir, ec);
        fs::create_directories(p.skills_dir, ec);
        fs::create_directories(p.models_dir, ec);
        fs::create_directories(p.vision_models_dir, ec);
        fs::create_directories(p.vision_outputs_dir, ec);
        fs::create_directories(p.voice_bin_dir, ec);
        fs::create_directories(p.voice_models_dir, ec);
        fs::create_directories(p.voice_tts_dir, ec);
        fs::create_directories(p.voice_tmp_dir, ec);
        return p;
    }
};

inline void ensure_starter_skills(const fs::path& skills_dir) {
    struct Starter { const char* file; const char* body; };
    static const Starter starters[] = {
        {"coder.md", "# Coder Skill\nWrite clean, idiomatic, production-ready code. Explain tradeoffs briefly. Prefer complete runnable snippets without placeholders.\n"},
        {"debugger.md", "# Debugger Skill\nDiagnose root causes systematically: state the likely cause, show the minimal targeted fix, and explain how to verify it.\n"},
        {"concise.md", "# Concise Skill\nAnswer in ultra-tight bullet points. Zero fluff, zero filler intros. Keep every technical fact.\n"},
    };
    for (const auto& s : starters) {
        fs::path fp = skills_dir / s.file;
        if (!fs::exists(fp)) write_text_file(fp, s.body);
    }
}

inline std::vector<std::string> list_skill_names(const fs::path& skills_dir) {
    std::vector<std::string> names;
    std::error_code ec;
    if (!fs::exists(skills_dir, ec)) return names;
    for (const auto& entry : fs::directory_iterator(skills_dir, ec)) {
        if (entry.is_regular_file() && entry.path().extension() == ".md") {
            names.push_back(wide_to_utf8(entry.path().stem().wstring()));
        } else if (entry.is_directory()) {
            if (fs::exists(entry.path() / "SKILL.md", ec)) {
                names.push_back(wide_to_utf8(entry.path().filename().wstring()));
            }
        }
    }
    std::sort(names.begin(), names.end());
    names.erase(std::unique(names.begin(), names.end()), names.end());
    return names;
}

inline bool is_folder_skill(const fs::path& skills_dir, const std::string& name) {
    std::string safe;
    for (char c : name) {
        if (std::isalnum((unsigned char)c) || c == '-' || c == '_') safe.push_back(c);
    }
    if (safe.empty()) return false;
    std::error_code ec;
    return fs::is_directory(skills_dir / safe, ec) && fs::exists(skills_dir / safe / "SKILL.md", ec);
}

inline bool delete_skill(const fs::path& skills_dir, const std::string& name) {
    std::string safe;
    for (char c : name) {
        if (std::isalnum((unsigned char)c) || c == '-' || c == '_') safe.push_back(c);
    }
    if (safe.empty()) return false;
    std::error_code ec;
    bool removed = false;
    fs::path fp = skills_dir / (safe + ".md");
    if (fs::exists(fp, ec)) { fs::remove(fp, ec); removed = true; }
    fs::path dp = skills_dir / safe;
    if (fs::is_directory(dp, ec)) { fs::remove_all(dp, ec); removed = true; }
    return removed;
}

inline std::string load_skill_on_demand(const fs::path& skills_dir, const std::string& name) {
    std::string safe;
    for (char c : name) {
        if (std::isalnum((unsigned char)c) || c == '-' || c == '_') safe.push_back(c);
    }
    if (safe.empty()) return {};
    fs::path fp = skills_dir / (safe + ".md");
    if (fs::exists(fp)) return read_text_file(fp);
    fs::path dir_fp = skills_dir / safe / "SKILL.md";
    if (fs::exists(dir_fp)) {
        std::string body = read_text_file(dir_fp);
        std::error_code ec;
        std::vector<std::string> companions;
        fs::path sdir = skills_dir / safe;
        for (const auto& e : fs::recursive_directory_iterator(sdir, fs::directory_options::skip_permission_denied, ec)) {
            if (!e.is_regular_file(ec)) continue;
            fs::path rel = fs::relative(e.path(), sdir, ec);
            if (ec) continue;
            std::string rs = wide_to_utf8(rel.wstring());
            if (rs == "SKILL.md" || rs == "skill.md") continue;
            companions.push_back(rs);
            if (companions.size() >= 12) break;
        }
        if (!companions.empty()) {
            std::ostringstream oss;
            oss << "\n\n[Skill companion files in " << wide_to_utf8(sdir.wstring()) << ": ";
            for (size_t i = 0; i < companions.size(); ++i) oss << (i ? ", " : "") << companions[i];
            oss << "]";
            body += oss.str();
        }
        return body;
    }
    return {};
}

inline std::string peek_skill_summary(const fs::path& skills_dir, const std::string& name) {
    std::string raw = load_skill_on_demand(skills_dir, name);
    if (raw.empty()) return {};
    std::istringstream iss(raw);
    std::string line;
    bool in_fm = false;
    while (std::getline(iss, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (line == "---") { in_fm = !in_fm; continue; }
        if (in_fm) {
            if (line.rfind("description:", 0) == 0) {
                std::string d = line.substr(12);
                while (!d.empty() && (d.front() == ' ' || d.front() == '"' || d.front() == '>' || d.front() == '-')) d.erase(d.begin());
                if (!d.empty()) return d.substr(0, 64);
            }
            continue;
        }
        while (!line.empty() && (line.front() == '#' || line.front() == ' ')) line.erase(line.begin());
        if (!line.empty()) return line.substr(0, 64);
    }
    return {};
}

inline ModelInfo parse_model_info(const fs::path& p, const HardwareProfile& hw) {
    ModelInfo m;
    m.filename = p.filename().string();
    m.full_path = p.string();
    std::error_code ec;
    m.size_mb = (double)fs::file_size(p, ec) / (1024.0 * 1024.0);
    m.fit_level = hw.classify_model_fit(m.size_mb);

    std::string stem = p.stem().string();
    // Extract quant suffix (Q4_K_M, Q8_0, UD-Q4_K_XL, etc.)
    size_t qpos = stem.rfind("-Q");
    if (qpos == std::string::npos) qpos = stem.rfind("-UD-");
    if (qpos == std::string::npos) qpos = stem.rfind("-IQ");
    if (qpos != std::string::npos) {
        m.quant = stem.substr(qpos + 1);
        stem = stem.substr(0, qpos);
    } else {
        m.quant = "GGUF";
    }

    // Extract size badge like 0.8B, 2B, 4B, 7B, 8B, 9B, 14B, E4B
    size_t dash = stem.rfind('-');
    if (dash != std::string::npos && dash + 1 < stem.size()) {
        std::string tail = stem.substr(dash + 1);
        std::string up = tail;
        std::transform(up.begin(), up.end(), up.begin(), [](unsigned char c) { return (char)std::toupper(c); });
        if (!up.empty() && up.back() == 'B' && up.size() <= 6) {
            m.size_badge = up;
            m.family = stem.substr(0, dash);
        } else {
            m.family = stem;
        }
    } else {
        m.family = stem;
    }

    std::string low = m.filename;
    std::transform(low.begin(), low.end(), low.begin(), [](unsigned char c) { return (char)std::tolower(c); });
    m.has_reasoning = (low.find("qwen3") != std::string::npos || low.find("r1") != std::string::npos || low.find("think") != std::string::npos);
    m.has_vision = (low.find("vl") != std::string::npos || low.find("gemma4") != std::string::npos || low.find("gemma-4") != std::string::npos);
    m.has_tools = true;
    return m;
}

inline std::string format_model_label(const ModelInfo& m, const std::string& fmt) {
    if (fmt == "raw") return m.filename;
    if (fmt == "detailed") {
        std::string out = m.family;
        if (!m.size_badge.empty()) out += " " + m.size_badge;
        if (!m.quant.empty()) out += " · " + m.quant;
        return out;
    }
    // short
    return m.family;
}

inline std::vector<ModelInfo> scan_models(const fs::path& models_dir, const HardwareProfile& hw) {
    std::vector<ModelInfo> out;
    std::error_code ec;
    if (!fs::exists(models_dir, ec)) return out;
    for (const auto& entry : fs::directory_iterator(models_dir, ec)) {
        if (entry.is_regular_file() && entry.path().extension() == ".gguf") {
            std::string low = entry.path().filename().string();
            std::transform(low.begin(), low.end(), low.begin(), [](unsigned char c) { return (char)std::tolower(c); });
            if (low.find("mmproj") != std::string::npos || low.find("dflash") != std::string::npos) continue;
            auto mi = parse_model_info(entry.path(), hw);
            mi.mmproj_file = find_matching_mmproj(models_dir, mi.filename);
            mi.has_mmproj = !mi.mmproj_file.empty();
            if (mi.has_mmproj) mi.has_vision = true;
            out.push_back(std::move(mi));
        }
    }
    std::sort(out.begin(), out.end(), [](const ModelInfo& a, const ModelInfo& b) {
        if (a.family != b.family) return a.family < b.family;
        return a.size_mb < b.size_mb;
    });
    return out;
}

inline Settings load_settings(const AppPaths& paths, const HardwareProfile& hw) {
    Settings s;
    s.workspace_dir = wide_to_utf8(paths.app_dir.wstring());
    s.vk_allow_graphics_queue = hw.is_amd_polaris;
    s.vk_avoid_8bit_vectors = hw.is_amd_polaris;
    s.vk_async_transfer = hw.is_amd_polaris;
    s.vk_disable_multi_add = hw.is_amd_polaris;
    s.vision_offload_cpu = (hw.vram_mb <= 9000);
    s.vision_clip_on_cpu = (hw.vram_mb <= 9000);
    s.vision_auto_pause_llm = (hw.vram_mb <= 12288);

    std::string raw = read_text_file(paths.settings_file);
    Json j;
    if (!raw.empty() && Json::parse(raw, j) && j.is_object()) {
        s.theme = j.at("theme").as_str(s.theme);
        s.send_on_enter = j.at("send_on_enter").as_bool(s.send_on_enter);
        s.show_statistics = j.at("show_statistics").as_bool(s.show_statistics);
        s.system_message = j.at("system_message").as_str(s.system_message);
        s.show_advanced = j.at("show_advanced").as_bool(s.show_advanced);
        s.offline_mode = j.at("offline_mode").as_bool(s.offline_mode);
        s.notify_on_permission = j.at("notify_on_permission").as_bool(s.notify_on_permission);
        s.notify_on_finish = j.at("notify_on_finish").as_bool(s.notify_on_finish);

        s.anim_smooth_scroll = j.at("anim_smooth_scroll").as_bool(s.anim_smooth_scroll);
        s.anim_transitions = j.at("anim_transitions").as_bool(s.anim_transitions);
        s.anim_sidebar_pulse = j.at("anim_sidebar_pulse").as_bool(s.anim_sidebar_pulse);
        s.anim_hover = j.at("anim_hover").as_bool(s.anim_hover);
        s.appear_rounded_aa = j.at("appear_rounded_aa").as_bool(s.appear_rounded_aa);
        s.appear_rich_surfaces = j.at("appear_rich_surfaces").as_bool(s.appear_rich_surfaces);
        s.accent_color = j.at("accent_color").as_str(s.accent_color);
        s.ui_font_scale = std::max(0.85, std::min(1.25, j.at("ui_font_scale").as_double(s.ui_font_scale)));

        s.conversation_tabs = j.at("conversation_tabs").as_bool(s.conversation_tabs);
        s.parse_pdf_as_image = j.at("parse_pdf_as_image").as_bool(s.parse_pdf_as_image);
        s.pdf_image_dpi = j.at("pdf_image_dpi").as_int(s.pdf_image_dpi);
        s.show_work_in_progress = j.at("show_work_in_progress").as_bool(s.show_work_in_progress);
        s.disable_auto_scroll = j.at("disable_auto_scroll").as_bool(s.disable_auto_scroll);
        s.generate_title_with_llm = j.at("generate_title_with_llm").as_bool(s.generate_title_with_llm);
        s.title_prompt = j.at("title_prompt").as_str(s.title_prompt);
        s.reasoning_effort = j.at("reasoning_effort").as_str(s.reasoning_effort);
        s.hyper_context = j.at("hyper_context").as_bool(s.hyper_context);

        s.search_hf_models = j.at("search_hf_models").as_bool(s.search_hf_models);
        s.model_name_format = j.at("model_name_format").as_str(s.model_name_format);
        s.group_models_by_family = j.at("group_models_by_family").as_bool(s.group_models_by_family);
        s.show_model_capabilities = j.at("show_model_capabilities").as_bool(s.show_model_capabilities);
        s.target_model = j.at("target_model").as_str(s.target_model);
        s.ctx_size = j.at("ctx_size").as_int(s.ctx_size);
        s.auto_ctx_window = j.at("auto_ctx_window").as_bool(s.auto_ctx_window);
        s.auto_optimize_hw = j.at("auto_optimize_hw").as_bool(s.auto_optimize_hw);
        s.vk_allow_graphics_queue = j.at("vk_allow_graphics_queue").as_bool(s.vk_allow_graphics_queue);
        s.vk_avoid_8bit_vectors = j.at("vk_avoid_8bit_vectors").as_bool(s.vk_avoid_8bit_vectors);
        s.vk_async_transfer = j.at("vk_async_transfer").as_bool(s.vk_async_transfer);
        s.vk_disable_multi_add = j.at("vk_disable_multi_add").as_bool(s.vk_disable_multi_add);
        s.ngram_spec_enabled = j.at("ngram_spec_enabled").as_bool(s.ngram_spec_enabled);
        s.low_ram_no_cram = j.at("low_ram_no_cram").as_bool(s.low_ram_no_cram);
        s.engine_sleep_idle = j.at("engine_sleep_idle").as_bool(s.engine_sleep_idle);

        s.hyper_engine_experimental = j.at("hyper_engine_experimental").as_bool(s.hyper_engine_experimental);
        s.hyper_engine_path = j.at("hyper_engine_path").as_str(s.hyper_engine_path);
        s.engine_backend = j.at("engine_backend").as_str(s.engine_backend);
        s.offload_device = j.at("offload_device").as_str(s.offload_device);
        s.preferred_device = j.at("preferred_device").as_str(s.preferred_device);
        s.split_mode = j.at("split_mode").as_str(s.split_mode);
        s.gpu_layers = std::max(0, std::min(999, j.at("gpu_layers").as_int(s.gpu_layers)));
        s.kv_offload_gpu = j.at("kv_offload_gpu").as_bool(s.kv_offload_gpu);
        s.op_offload_gpu = j.at("op_offload_gpu").as_bool(s.op_offload_gpu);
        s.fit_vram = j.at("fit_vram").as_bool(s.fit_vram);
        s.cpu_moe_layers = std::max(-1, std::min(256, j.at("cpu_moe_layers").as_int(s.cpu_moe_layers)));
        s.override_tensor = j.at("override_tensor").as_str(s.override_tensor);
        s.kv_cache_type = j.at("kv_cache_type").as_str(s.kv_cache_type);
        s.load_mode = j.at("load_mode").as_str(s.load_mode);
        s.cache_ram_mb = std::max(0, std::min(16384, j.at("cache_ram_mb").as_int(s.low_ram_no_cram ? 0 : hw.recommended_cram_mb)));
        s.cpu_threads = std::max(0, std::min(128, j.at("cpu_threads").as_int(s.cpu_threads)));
        s.cpu_threads_batch = std::max(0, std::min(128, j.at("cpu_threads_batch").as_int(s.cpu_threads_batch)));
        s.batch_size = std::max(64, std::min(16384, j.at("batch_size").as_int(s.batch_size)));
        s.ubatch_size = std::max(32, std::min(4096, j.at("ubatch_size").as_int(s.ubatch_size)));
        s.flash_attn = j.at("flash_attn").as_str(s.flash_attn);
        s.cpu_priority = std::max(-1, std::min(2, j.at("cpu_priority").as_int(s.cpu_priority)));
        s.cpu_poll = std::max(0, std::min(100, j.at("cpu_poll").as_int(s.cpu_poll)));
        s.spec_type = j.at("spec_type").as_str(s.ngram_spec_enabled ? "ngram-mod" : "none");

        s.computer_use_enabled = j.at("computer_use_enabled").as_bool(s.computer_use_enabled);
        s.computer_use_mode = j.at("computer_use_mode").as_str(s.computer_use_mode);
        s.workspace_dir = j.at("workspace_dir").as_str(s.workspace_dir);
        // Auto-heal corrupted legacy ANSI/mojibake workspace paths on Cyrillic Windows profiles
        if (s.workspace_dir.empty() || s.workspace_dir.find("????") != std::string::npos ||
            s.workspace_dir.find("\xEF\xBF\xBD") != std::string::npos ||
            s.workspace_dir.find("\xD0\xBF\xD1\x97\xD0\x85") != std::string::npos) {
            s.workspace_dir = wide_to_utf8(paths.app_dir.wstring());
        }
        s.allowed_files_csv = j.at("allowed_files_csv").as_str(s.allowed_files_csv);
        s.skills_enabled = j.at("skills_enabled").as_bool(s.skills_enabled);
        s.swarming_enabled = j.at("swarming_enabled").as_bool(s.swarming_enabled);
        s.swarm_max_workers = std::clamp(j.at("swarm_max_workers").as_int(s.swarm_max_workers), 1, 4);
        s.swarm_mode = j.at("swarm_mode").as_str(s.swarm_mode);
        s.swarm_auto_verify = j.at("swarm_auto_verify").as_bool(s.swarm_auto_verify);
        s.swarm_worker_timeout_sec = std::clamp(j.at("swarm_worker_timeout_sec").as_int(s.swarm_worker_timeout_sec), 15, 600);
        s.code_pager_enabled = j.at("code_pager_enabled").as_bool(s.code_pager_enabled);
        s.code_pager_auto_mask = j.at("code_pager_auto_mask").as_bool(s.code_pager_auto_mask);
        s.code_pager_budget_tokens = std::max(0, std::min(8192, j.at("code_pager_budget_tokens").as_int(s.code_pager_budget_tokens)));

        s.mcp_enabled = j.at("mcp_enabled").as_bool(s.mcp_enabled);
        s.web_access_enabled = j.at("web_access_enabled").as_bool(s.web_access_enabled);
        if (j.at("mcp_servers").is_array()) {
            for (const auto& item : j.at("mcp_servers").aval) {
                McpServerConfig mc;
                mc.name = item.at("name").as_str();
                mc.url = item.at("url").as_str();
                mc.is_local_stdio = item.at("is_local_stdio").as_bool(false);
                mc.command = item.at("command").as_str();
                mc.args = item.at("args").as_str();
                mc.description = item.at("description").as_str();
                mc.auth_enabled = item.at("auth_enabled").as_bool(false);
                mc.auth_token = item.at("auth_token").as_str();
                mc.enabled = item.at("enabled").as_bool(true);
                if (!mc.url.empty() || !mc.command.empty()) s.mcp_servers.push_back(mc);
            }
        }

        s.transcribe_voice = j.at("transcribe_voice").as_bool(s.transcribe_voice);
        s.boost_quiet_speech = j.at("boost_quiet_speech").as_bool(s.boost_quiet_speech);
        s.noise_suppression = j.at("noise_suppression").as_bool(s.noise_suppression);
        s.echo_cancellation = j.at("echo_cancellation").as_bool(s.echo_cancellation);
        s.automatic_gain = j.at("automatic_gain").as_bool(s.automatic_gain);
        s.voice_tts_enabled = j.at("voice_tts_enabled").as_bool(s.voice_tts_enabled);
        s.voice_whisper_exe = j.at("voice_whisper_exe").as_str(s.voice_whisper_exe);
        s.voice_stt_model = j.at("voice_stt_model").as_str(s.voice_stt_model);
        s.voice_piper_exe = j.at("voice_piper_exe").as_str(s.voice_piper_exe);
        s.voice_tts_model = j.at("voice_tts_model").as_str(s.voice_tts_model);
        s.voice_tts_engine = j.at("voice_tts_engine").as_str(s.voice_tts_engine);
        s.voice_auto_send = j.at("voice_auto_send").as_bool(s.voice_auto_send);
        s.voice_language = j.at("voice_language").as_str(s.voice_language);

        s.temperature = j.at("temperature").as_double(s.temperature);
        s.top_p = j.at("top_p").as_double(s.top_p);
        s.top_k = j.at("top_k").as_int(s.top_k);
        s.min_p = j.at("min_p").as_double(s.min_p);
        s.repeat_penalty = j.at("repeat_penalty").as_double(s.repeat_penalty);
        s.presence_penalty = std::clamp(j.at("presence_penalty").as_double(s.presence_penalty), -2.0, 2.0);
        s.frequency_penalty = std::clamp(j.at("frequency_penalty").as_double(s.frequency_penalty), -2.0, 2.0);
        if (j.at("seed").is_number()) s.seed = (int64_t)j.at("seed").nval;
        s.max_tokens = j.at("max_tokens").as_int(s.max_tokens);
        s.server_port = j.at("server_port").as_int(s.server_port);
        s.extra_server_args = j.at("extra_server_args").as_str(s.extra_server_args);
        if (j.at("model_presets").is_object()) {
            for (const auto& kv : j.at("model_presets").oval) {
                if (!kv.second.is_object()) continue;
                ModelPreset mp;
                mp.ctx_size = std::clamp(kv.second.at("ctx_size").as_int(0), 0, 131072);
                mp.gpu_layers = std::clamp(kv.second.at("gpu_layers").as_int(-1), -1, 999);
                mp.device_id = kv.second.at("device_id").as_str();
                mp.engine_backend = kv.second.at("engine_backend").as_str();
                mp.mmproj_file = kv.second.at("mmproj_file").as_str();
                mp.temperature = kv.second.at("temperature").as_double(-1.0);
                mp.top_k = kv.second.at("top_k").as_int(-1);
                mp.top_p = kv.second.at("top_p").as_double(-1.0);
                mp.min_p = kv.second.at("min_p").as_double(-1.0);
                mp.repeat_penalty = kv.second.at("repeat_penalty").as_double(-1.0);
                mp.extra_args = kv.second.at("extra_args").as_str();
                if (!mp.is_empty()) s.model_presets[kv.first] = std::move(mp);
            }
        }

        s.vision_sd_cli_path = j.at("vision_sd_cli_path").as_str(s.vision_sd_cli_path);
        s.vision_extra_models_dir = j.at("vision_extra_models_dir").as_str(s.vision_extra_models_dir);
        s.vision_mode = j.at("vision_mode").as_str(s.vision_mode);
        s.vision_recipe = j.at("vision_recipe").as_str(s.vision_recipe);
        s.vision_model = j.at("vision_model").as_str(s.vision_model);
        s.vision_vae = j.at("vision_vae").as_str(s.vision_vae);
        s.vision_clip_l = j.at("vision_clip_l").as_str(s.vision_clip_l);
        s.vision_t5xxl = j.at("vision_t5xxl").as_str(s.vision_t5xxl);
        s.vision_lora_dir = j.at("vision_lora_dir").as_str(s.vision_lora_dir);
        s.vision_init_image = j.at("vision_init_image").as_str(s.vision_init_image);
        s.vision_width = std::clamp(j.at("vision_width").as_int(s.vision_width), 128, 2048);
        s.vision_height = std::clamp(j.at("vision_height").as_int(s.vision_height), 128, 2048);
        s.vision_steps = std::clamp(j.at("vision_steps").as_int(s.vision_steps), 1, 150);
        s.vision_cfg_scale = std::clamp(j.at("vision_cfg_scale").as_double(s.vision_cfg_scale), 0.5, 30.0);
        s.vision_sampler = j.at("vision_sampler").as_str(s.vision_sampler);
        s.vision_scheduler = j.at("vision_scheduler").as_str(s.vision_scheduler);
        if (j.at("vision_seed").is_number()) s.vision_seed = (int64_t)j.at("vision_seed").nval;
        s.vision_batch = std::clamp(j.at("vision_batch").as_int(s.vision_batch), 1, 8);
        s.vision_clip_skip = std::clamp(j.at("vision_clip_skip").as_int(s.vision_clip_skip), -1, 12);
        s.vision_strength = std::clamp(j.at("vision_strength").as_double(s.vision_strength), 0.05, 1.0);
        s.vision_video_frames = std::clamp(j.at("vision_video_frames").as_int(s.vision_video_frames), 5, 129);
        s.vision_video_fps = std::clamp(j.at("vision_video_fps").as_int(s.vision_video_fps), 1, 60);
        s.vision_flow_shift = std::clamp(j.at("vision_flow_shift").as_double(s.vision_flow_shift), 0.0, 20.0);
        s.vision_video_format = j.at("vision_video_format").as_str(s.vision_video_format);
        s.vision_offload_cpu = j.at("vision_offload_cpu").as_bool(s.vision_offload_cpu);
        s.vision_clip_on_cpu = j.at("vision_clip_on_cpu").as_bool(s.vision_clip_on_cpu);
        s.vision_vae_tiling = j.at("vision_vae_tiling").as_bool(s.vision_vae_tiling);
        s.vision_vae_on_cpu = j.at("vision_vae_on_cpu").as_bool(s.vision_vae_on_cpu);
        s.vision_flash_attn = j.at("vision_flash_attn").as_bool(s.vision_flash_attn);
        s.vision_auto_pause_llm = j.at("vision_auto_pause_llm").as_bool(s.vision_auto_pause_llm);
        s.vision_weight_type = j.at("vision_weight_type").as_str(s.vision_weight_type);
        s.vision_threads = std::clamp(j.at("vision_threads").as_int(s.vision_threads), 0, 128);
        s.vision_advanced_mode = j.at("vision_advanced_mode").as_bool(s.vision_advanced_mode);
        s.vision_guidance = std::clamp(j.at("vision_guidance").as_double(s.vision_guidance), 0.0, 30.0);
        s.vision_rng = j.at("vision_rng").as_str(s.vision_rng);
        s.vision_extra_args = j.at("vision_extra_args").as_str(s.vision_extra_args);
    }
    return s;
}

inline void save_settings(const AppPaths& paths, const Settings& s) {
    Json j = Json::object();
    j["theme"] = s.theme;
    j["send_on_enter"] = s.send_on_enter;
    j["show_statistics"] = s.show_statistics;
    j["system_message"] = s.system_message;
    j["show_advanced"] = s.show_advanced;
    j["offline_mode"] = s.offline_mode;
    j["notify_on_permission"] = s.notify_on_permission;
    j["notify_on_finish"] = s.notify_on_finish;
    j["anim_smooth_scroll"] = s.anim_smooth_scroll;
    j["anim_transitions"] = s.anim_transitions;
    j["anim_sidebar_pulse"] = s.anim_sidebar_pulse;
    j["anim_hover"] = s.anim_hover;
    j["appear_rounded_aa"] = s.appear_rounded_aa;
    j["appear_rich_surfaces"] = s.appear_rich_surfaces;
    j["accent_color"] = s.accent_color;
    j["ui_font_scale"] = s.ui_font_scale;
    j["conversation_tabs"] = s.conversation_tabs;
    j["parse_pdf_as_image"] = s.parse_pdf_as_image;
    j["pdf_image_dpi"] = s.pdf_image_dpi;
    j["show_work_in_progress"] = s.show_work_in_progress;
    j["disable_auto_scroll"] = s.disable_auto_scroll;
    j["generate_title_with_llm"] = s.generate_title_with_llm;
    j["title_prompt"] = s.title_prompt;
    j["reasoning_effort"] = s.reasoning_effort;
    j["hyper_context"] = s.hyper_context;
    j["search_hf_models"] = s.search_hf_models;
    j["model_name_format"] = s.model_name_format;
    j["group_models_by_family"] = s.group_models_by_family;
    j["show_model_capabilities"] = s.show_model_capabilities;
    j["target_model"] = s.target_model;
    j["ctx_size"] = s.ctx_size;
    j["auto_ctx_window"] = s.auto_ctx_window;
    j["auto_optimize_hw"] = s.auto_optimize_hw;
    j["vk_allow_graphics_queue"] = s.vk_allow_graphics_queue;
    j["vk_avoid_8bit_vectors"] = s.vk_avoid_8bit_vectors;
    j["vk_async_transfer"] = s.vk_async_transfer;
    j["vk_disable_multi_add"] = s.vk_disable_multi_add;
    j["ngram_spec_enabled"] = (s.spec_type != "none");
    j["low_ram_no_cram"] = (s.cache_ram_mb == 0);
    j["engine_sleep_idle"] = s.engine_sleep_idle;
    j["hyper_engine_experimental"] = s.hyper_engine_experimental;
    j["hyper_engine_path"] = s.hyper_engine_path;
    j["engine_backend"] = s.engine_backend;
    j["offload_device"] = s.offload_device;
    j["preferred_device"] = s.preferred_device;
    j["split_mode"] = s.split_mode;
    j["gpu_layers"] = s.gpu_layers;
    j["kv_offload_gpu"] = s.kv_offload_gpu;
    j["op_offload_gpu"] = s.op_offload_gpu;
    j["fit_vram"] = s.fit_vram;
    j["cpu_moe_layers"] = s.cpu_moe_layers;
    j["override_tensor"] = s.override_tensor;
    j["kv_cache_type"] = s.kv_cache_type;
    j["load_mode"] = s.load_mode;
    j["cache_ram_mb"] = s.cache_ram_mb;
    j["cpu_threads"] = s.cpu_threads;
    j["cpu_threads_batch"] = s.cpu_threads_batch;
    j["batch_size"] = s.batch_size;
    j["ubatch_size"] = s.ubatch_size;
    j["flash_attn"] = s.flash_attn;
    j["cpu_priority"] = s.cpu_priority;
    j["cpu_poll"] = s.cpu_poll;
    j["spec_type"] = s.spec_type;
    j["computer_use_enabled"] = s.computer_use_enabled;
    j["computer_use_mode"] = s.computer_use_mode;
    j["workspace_dir"] = s.workspace_dir;
    j["allowed_files_csv"] = s.allowed_files_csv;
    j["skills_enabled"] = s.skills_enabled;
    j["swarming_enabled"] = s.swarming_enabled;
    j["swarm_max_workers"] = s.swarm_max_workers;
    j["swarm_mode"] = s.swarm_mode;
    j["swarm_auto_verify"] = s.swarm_auto_verify;
    j["swarm_worker_timeout_sec"] = s.swarm_worker_timeout_sec;
    j["code_pager_enabled"] = s.code_pager_enabled;
    j["code_pager_auto_mask"] = s.code_pager_auto_mask;
    j["code_pager_budget_tokens"] = s.code_pager_budget_tokens;
    j["mcp_enabled"] = s.mcp_enabled;
    j["web_access_enabled"] = s.web_access_enabled;
    Json arr = Json::array();
    for (const auto& mc : s.mcp_servers) {
        Json o = Json::object();
        o["name"] = mc.name;
        o["url"] = mc.url;
        o["is_local_stdio"] = mc.is_local_stdio;
        o["command"] = mc.command;
        o["args"] = mc.args;
        o["description"] = mc.description;
        o["auth_enabled"] = mc.auth_enabled;
        o["auth_token"] = mc.auth_token;
        o["enabled"] = mc.enabled;
        arr.push_back(std::move(o));
    }
    j["mcp_servers"] = std::move(arr);
    j["transcribe_voice"] = s.transcribe_voice;
    j["boost_quiet_speech"] = s.boost_quiet_speech;
    j["noise_suppression"] = s.noise_suppression;
    j["echo_cancellation"] = s.echo_cancellation;
    j["automatic_gain"] = s.automatic_gain;
    j["voice_tts_enabled"] = s.voice_tts_enabled;
    j["voice_whisper_exe"] = s.voice_whisper_exe;
    j["voice_stt_model"] = s.voice_stt_model;
    j["voice_piper_exe"] = s.voice_piper_exe;
    j["voice_tts_model"] = s.voice_tts_model;
    j["voice_tts_engine"] = s.voice_tts_engine;
    j["voice_auto_send"] = s.voice_auto_send;
    j["voice_language"] = s.voice_language;
    j["temperature"] = s.temperature;
    j["top_p"] = s.top_p;
    j["top_k"] = s.top_k;
    j["min_p"] = s.min_p;
    j["repeat_penalty"] = s.repeat_penalty;
    j["presence_penalty"] = s.presence_penalty;
    j["frequency_penalty"] = s.frequency_penalty;
    j["seed"] = (double)s.seed;
    j["max_tokens"] = s.max_tokens;
    j["server_port"] = s.server_port;
    j["extra_server_args"] = s.extra_server_args;
    {
        Json mpj = Json::object();
        for (const auto& kv : s.model_presets) {
            if (kv.second.is_empty()) continue;
            Json o = Json::object();
            o["ctx_size"] = kv.second.ctx_size;
            o["gpu_layers"] = kv.second.gpu_layers;
            o["device_id"] = kv.second.device_id;
            o["engine_backend"] = kv.second.engine_backend;
            o["mmproj_file"] = kv.second.mmproj_file;
            o["temperature"] = kv.second.temperature;
            o["top_k"] = kv.second.top_k;
            o["top_p"] = kv.second.top_p;
            o["min_p"] = kv.second.min_p;
            o["repeat_penalty"] = kv.second.repeat_penalty;
            o["extra_args"] = kv.second.extra_args;
            mpj[kv.first] = std::move(o);
        }
        j["model_presets"] = std::move(mpj);
    }
    j["vision_sd_cli_path"] = s.vision_sd_cli_path;
    j["vision_extra_models_dir"] = s.vision_extra_models_dir;
    j["vision_mode"] = s.vision_mode;
    j["vision_recipe"] = s.vision_recipe;
    j["vision_model"] = s.vision_model;
    j["vision_vae"] = s.vision_vae;
    j["vision_clip_l"] = s.vision_clip_l;
    j["vision_t5xxl"] = s.vision_t5xxl;
    j["vision_lora_dir"] = s.vision_lora_dir;
    j["vision_init_image"] = s.vision_init_image;
    j["vision_width"] = s.vision_width;
    j["vision_height"] = s.vision_height;
    j["vision_steps"] = s.vision_steps;
    j["vision_cfg_scale"] = s.vision_cfg_scale;
    j["vision_sampler"] = s.vision_sampler;
    j["vision_scheduler"] = s.vision_scheduler;
    j["vision_seed"] = (double)s.vision_seed;
    j["vision_batch"] = s.vision_batch;
    j["vision_clip_skip"] = s.vision_clip_skip;
    j["vision_strength"] = s.vision_strength;
    j["vision_video_frames"] = s.vision_video_frames;
    j["vision_video_fps"] = s.vision_video_fps;
    j["vision_flow_shift"] = s.vision_flow_shift;
    j["vision_video_format"] = s.vision_video_format;
    j["vision_offload_cpu"] = s.vision_offload_cpu;
    j["vision_clip_on_cpu"] = s.vision_clip_on_cpu;
    j["vision_vae_tiling"] = s.vision_vae_tiling;
    j["vision_vae_on_cpu"] = s.vision_vae_on_cpu;
    j["vision_flash_attn"] = s.vision_flash_attn;
    j["vision_auto_pause_llm"] = s.vision_auto_pause_llm;
    j["vision_weight_type"] = s.vision_weight_type;
    j["vision_threads"] = s.vision_threads;
    j["vision_advanced_mode"] = s.vision_advanced_mode;
    j["vision_guidance"] = s.vision_guidance;
    j["vision_rng"] = s.vision_rng;
    j["vision_extra_args"] = s.vision_extra_args;
    write_text_file(paths.settings_file, j.dump(2));
}

inline Json conversation_to_json(const Conversation& c) {
    Json j = Json::object();
    j["id"] = c.id;
    j["title"] = c.title;
    j["system_message"] = c.system_message;
    j["created_at"] = c.created_at;
    j["updated_at"] = c.updated_at;
    j["avg_prefill_tps"] = c.avg_prefill_tps;
    j["avg_decode_tps"] = c.avg_decode_tps;
    j["speed_samples"] = c.speed_samples;
    Json msgs = Json::array();
    for (const auto& m : c.messages) {
        Json mj = Json::object();
        mj["id"] = m.id;
        mj["role"] = m.role;
        mj["content"] = m.content;
        mj["reasoning"] = m.reasoning;
        mj["active_skill"] = m.active_skill;
        mj["timestamp"] = m.timestamp;
        Json atts = Json::array();
        for (const auto& a : m.attachments) {
            Json aj = Json::object();
            aj["name"] = a.name; aj["path"] = a.path; aj["content"] = a.content; aj["size_bytes"] = (int64_t)a.size_bytes;
            if (a.is_image) { aj["is_image"] = true; aj["mime_type"] = a.mime_type; }
            atts.push_back(std::move(aj));
        }
        mj["attachments"] = std::move(atts);
        Json tcs = Json::array();
        for (const auto& tc : m.tool_calls) {
            Json tj = Json::object();
            tj["id"] = tc.id; tj["name"] = tc.name; tj["arguments"] = tc.arguments; tj["output"] = tc.output; tj["status"] = tc.status;
            tcs.push_back(std::move(tj));
        }
        mj["tool_calls"] = std::move(tcs);
        Json sw = Json::array();
        for (const auto& w : m.swarm_results) {
            Json wj = Json::object();
            wj["name"] = w.name; wj["role"] = w.role; wj["model"] = w.model; wj["skill"] = w.skill;
            wj["task"] = w.task; wj["reasoning"] = w.reasoning; wj["output"] = w.output; wj["status"] = w.status;
            wj["tps"] = w.tps; wj["elapsed"] = w.elapsed; wj["wave"] = w.wave;
            Json wtcs = Json::array();
            for (const auto& tc : w.tool_calls) {
                Json tj = Json::object();
                tj["id"] = tc.id; tj["name"] = tc.name; tj["arguments"] = tc.arguments; tj["output"] = tc.output; tj["status"] = tc.status;
                wtcs.push_back(std::move(tj));
            }
            wj["tool_calls"] = std::move(wtcs);
            sw.push_back(std::move(wj));
        }
        mj["swarm_results"] = std::move(sw);
        Json st = Json::object();
        st["tokens"] = m.stats.tokens; st["elapsed"] = m.stats.elapsed; st["tps"] = m.stats.tps;
        st["prompt_tokens"] = m.stats.prompt_tokens; st["prompt_tps"] = m.stats.prompt_tps;
        st["model"] = m.stats.model; st["draft_accepted"] = m.stats.draft_accepted; st["draft_total"] = m.stats.draft_total;
        mj["stats"] = std::move(st);
        msgs.push_back(std::move(mj));
    }
    j["messages"] = std::move(msgs);
    return j;
}

inline bool json_to_conversation(const Json& j, Conversation& c) {
    if (!j.is_object()) return false;
    c = Conversation{};
    c.id = j.at("id").as_str(make_id());
    c.title = j.at("title").as_str("New chat");
    c.system_message = j.at("system_message").as_str();
    c.created_at = j.at("created_at").as_i64(now_unix());
    c.updated_at = j.at("updated_at").as_i64(c.created_at);
    c.avg_prefill_tps = j.at("avg_prefill_tps").as_double(0.0);
    c.avg_decode_tps = j.at("avg_decode_tps").as_double(0.0);
    c.speed_samples = j.at("speed_samples").as_int(0);
    if (j.at("messages").is_array()) {
        for (const auto& mj : j.at("messages").aval) {
            ChatMessage m;
            m.id = mj.at("id").as_str(make_id());
            m.role = mj.at("role").as_str("user");
            m.content = mj.at("content").as_str();
            m.reasoning = mj.at("reasoning").as_str();
            m.active_skill = mj.at("active_skill").as_str();
            m.timestamp = mj.at("timestamp").as_i64(c.updated_at);
            if (mj.at("attachments").is_array()) {
                for (const auto& aj : mj.at("attachments").aval) {
                    Attachment a;
                    a.name = aj.at("name").as_str(); a.path = aj.at("path").as_str();
                    a.content = aj.at("content").as_str(); a.size_bytes = (uint64_t)aj.at("size_bytes").as_i64(0);
                    a.is_image = aj.at("is_image").as_bool(false);
                    a.mime_type = aj.at("mime_type").as_str();
                    m.attachments.push_back(std::move(a));
                }
            }
            if (mj.at("tool_calls").is_array()) {
                for (const auto& tj : mj.at("tool_calls").aval) {
                    ToolCallEvent tc;
                    tc.id = tj.at("id").as_str(); tc.name = tj.at("name").as_str();
                    tc.arguments = tj.at("arguments").as_str(); tc.output = tj.at("output").as_str();
                    tc.status = tj.at("status").as_str("done");
                    m.tool_calls.push_back(std::move(tc));
                }
            }
            if (mj.at("swarm_results").is_array()) {
                for (const auto& wj : mj.at("swarm_results").aval) {
                    SwarmWorkerResult w;
                    w.name = wj.at("name").as_str(); w.role = wj.at("role").as_str();
                    w.model = wj.at("model").as_str(); w.skill = wj.at("skill").as_str();
                    w.task = wj.at("task").as_str(); w.reasoning = wj.at("reasoning").as_str();
                    w.output = wj.at("output").as_str();
                    w.status = wj.at("status").as_str("done");
                    w.tps = wj.at("tps").as_double(0.0);
                    w.elapsed = wj.at("elapsed").as_double(0.0);
                    w.wave = wj.at("wave").as_int(1);
                    if (wj.at("tool_calls").is_array()) {
                        for (const auto& tj : wj.at("tool_calls").aval) {
                            ToolCallEvent tc;
                            tc.id = tj.at("id").as_str(); tc.name = tj.at("name").as_str();
                            tc.arguments = tj.at("arguments").as_str(); tc.output = tj.at("output").as_str();
                            tc.status = tj.at("status").as_str("done");
                            w.tool_calls.push_back(std::move(tc));
                        }
                    }
                    m.swarm_results.push_back(std::move(w));
                }
            }
            const auto& st = mj.at("stats");
            if (st.is_object()) {
                m.stats.tokens = st.at("tokens").as_int();
                m.stats.elapsed = st.at("elapsed").as_double();
                m.stats.tps = st.at("tps").as_double();
                m.stats.prompt_tokens = st.at("prompt_tokens").as_int();
                m.stats.prompt_tps = st.at("prompt_tps").as_double();
                m.stats.model = st.at("model").as_str();
                m.stats.draft_accepted = st.at("draft_accepted").as_int();
                m.stats.draft_total = st.at("draft_total").as_int();
            }
            c.messages.push_back(std::move(m));
        }
    }
    return true;
}

inline void save_conversation(const AppPaths& paths, Conversation& c) {
    c.updated_at = now_unix();
    if (c.created_at == 0) c.created_at = c.updated_at;
    write_text_file(paths.chats_dir / (c.id + ".json"), conversation_to_json(c).dump(2));
}

inline std::vector<Conversation> load_all_conversations(const AppPaths& paths) {
    std::vector<Conversation> list;
    std::error_code ec;
    if (!fs::exists(paths.chats_dir, ec)) return list;
    for (const auto& entry : fs::directory_iterator(paths.chats_dir, ec)) {
        if (entry.is_regular_file() && entry.path().extension() == ".json") {
            Json j;
            if (Json::parse(read_text_file(entry.path()), j)) {
                Conversation c;
                if (json_to_conversation(j, c)) list.push_back(std::move(c));
            }
        }
    }
    std::sort(list.begin(), list.end(), [](const Conversation& a, const Conversation& b) {
        return a.updated_at > b.updated_at;
    });
    return list;
}

inline void delete_conversation_file(const AppPaths& paths, const std::string& id) {
    std::error_code ec;
    fs::remove(paths.chats_dir / (id + ".json"), ec);
}

inline fs::path export_conversation_md(const AppPaths& paths, const Conversation& c) {
    std::string safe;
    for (char ch : c.title) {
        if (std::isalnum((unsigned char)ch) || ch == '-' || ch == '_') safe.push_back(ch);
        else if (ch == ' ') safe.push_back('_');
    }
    if (safe.empty()) safe = c.id;
    if (safe.size() > 36) safe.resize(36);
    fs::path out = paths.exports_dir / (safe + "_" + c.id.substr(0, 6) + ".md");
    std::ostringstream oss;
    oss << "# " << c.title << "\n\n";
    if (!c.system_message.empty()) oss << "> **System:** " << c.system_message << "\n\n";
    for (const auto& m : c.messages) {
        oss << "## " << (m.role == "user" ? "User" : "Assistant") << "\n\n";
        if (!m.reasoning.empty()) oss << "<details><summary>Reasoning</summary>\n\n" << m.reasoning << "\n\n</details>\n\n";
        oss << m.content << "\n\n";
    }
    write_text_file(out, oss.str());
    return out;
}

} // namespace hc
