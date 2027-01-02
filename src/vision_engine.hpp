#pragma once
#define NOMINMAX
#include <windows.h>

#include "http_client.hpp"
#include "hw_detect.hpp"
#include "json.hpp"
#include "storage.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <functional>
#include <mutex>
#include <regex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace hc {

namespace fs = std::filesystem;

struct VisionModelFile {
    std::string filename;
    std::string full_path;
    std::string category; // checkpoint | diffusion | vae | text_encoder | lora
    double size_mb = 0.0;
    int fit_level = 0;    // 0=Fast, 1=Tight, 2=Large
};

struct VisionRepoPreset {
    std::string repo_id;
    std::string name;
    std::string kind;    // Image | Video | TextEnc | VAE
    std::string summary;
};

struct VisionHfFile {
    std::string filename;
    std::string rel_path;
    std::string download_url;
    std::string target_subdir; // checkpoints | diffusion | vae | text_encoders | loras
    double size_mb = 0.0;
    int fit_level = 0;
};

struct VisionOutputItem {
    std::string filename;
    std::string full_path;
    bool is_video = false;
    std::string prompt;
    std::string model;
    int width = 0;
    int height = 0;
    int steps = 0;
    double elapsed_sec = 0.0;
    int64_t timestamp = 0;
    uint64_t size_bytes = 0;
};

inline std::string vision_classify_file(const fs::path& p) {
    std::string s = wide_to_utf8(p.wstring());
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return (char)std::tolower(c); });
    if (s.find("lora") != std::string::npos) return "lora";
    if (s.find("\\vae\\") != std::string::npos || s.find("/vae/") != std::string::npos ||
        s.find("vae") != std::string::npos || s.find("\\ae.") != std::string::npos || s.find("/ae.") != std::string::npos)
        return "vae";
    if (s.find("umt5") != std::string::npos || s.find("t5-v1") != std::string::npos ||
        s.find("t5xxl") != std::string::npos || s.find("clip_l") != std::string::npos ||
        s.find("clip_g") != std::string::npos || s.find("text_encoder") != std::string::npos)
        return "text_encoder";
    if (s.find("flux") != std::string::npos || s.find("wan2") != std::string::npos ||
        s.find("wan_2") != std::string::npos || s.find("diffusion") != std::string::npos ||
        s.find("unet") != std::string::npos || s.find("dit") != std::string::npos)
        return "diffusion";
    return "checkpoint";
}

inline std::string vision_subdir_for_category(const std::string& cat) {
    if (cat == "vae") return "vae";
    if (cat == "text_encoder") return "text_encoders";
    if (cat == "lora") return "loras";
    if (cat == "diffusion") return "diffusion";
    return "checkpoints";
}

inline void scan_vision_dir_recursive(const fs::path& root, const HardwareProfile& hw, int depth, std::vector<VisionModelFile>& out) {
    if (depth > 3) return;
    std::error_code ec;
    if (!fs::exists(root, ec) || !fs::is_directory(root, ec)) return;
    for (const auto& ent : fs::directory_iterator(root, ec)) {
        if (ec) break;
        if (ent.is_directory(ec)) {
            scan_vision_dir_recursive(ent.path(), hw, depth + 1, out);
        } else if (ent.is_regular_file(ec)) {
            std::string ext = wide_to_utf8(ent.path().extension().wstring());
            std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return (char)std::tolower(c); });
            if (ext != ".safetensors" && ext != ".gguf" && ext != ".ckpt") continue;
            VisionModelFile f;
            f.filename = wide_to_utf8(ent.path().filename().wstring());
            f.full_path = wide_to_utf8(ent.path().wstring());
            f.category = vision_classify_file(ent.path());
            f.size_mb = (double)fs::file_size(ent.path(), ec) / (1024.0 * 1024.0);
            f.fit_level = hw.classify_model_fit(f.size_mb);
            out.push_back(std::move(f));
        }
    }
}

inline std::vector<VisionModelFile> scan_vision_models(const AppPaths& paths, const Settings& s, const HardwareProfile& hw) {
    std::vector<VisionModelFile> out;
    scan_vision_dir_recursive(paths.vision_models_dir, hw, 0, out);
    if (!s.vision_extra_models_dir.empty()) {
        fs::path extra(utf8_to_wide(s.vision_extra_models_dir));
        std::error_code ec;
        if (fs::exists(extra, ec) && extra != paths.vision_models_dir) {
            scan_vision_dir_recursive(extra, hw, 0, out);
        }
    }
    std::sort(out.begin(), out.end(), [](const VisionModelFile& a, const VisionModelFile& b) {
        if (a.category != b.category) return a.category < b.category;
        return a.filename < b.filename;
    });
    return out;
}

inline std::string find_sd_cli_exe(const AppPaths& paths, const Settings& s) {
    std::error_code ec;
    if (!s.vision_sd_cli_path.empty()) {
        fs::path p(utf8_to_wide(s.vision_sd_cli_path));
        if (fs::exists(p, ec)) return wide_to_utf8(p.wstring());
    }
    const fs::path candidates[] = {
        paths.vision_bin_dir / "sd-cli.exe",
        paths.vision_bin_dir / "sd.exe",
        paths.app_dir.parent_path() / "local-llm" / "vision" / "sd-cli.exe",
    };
    for (const auto& c : candidates) {
        if (fs::exists(c, ec)) return wide_to_utf8(c.wstring());
    }
    // Check 1-2 subfolders inside vision/bin
    if (fs::exists(paths.vision_bin_dir, ec)) {
        for (const auto& ent : fs::recursive_directory_iterator(paths.vision_bin_dir, ec)) {
            if (!ent.is_regular_file(ec)) continue;
            std::string fn = wide_to_utf8(ent.path().filename().wstring());
            std::transform(fn.begin(), fn.end(), fn.begin(), [](unsigned char c) { return (char)std::tolower(c); });
            if (fn == "sd-cli.exe" || fn == "sd.exe") return wide_to_utf8(ent.path().wstring());
        }
    }
    return {};
}

inline std::vector<VisionRepoPreset> curated_vision_repos() {
    return {
        {"stable-diffusion-v1-5/stable-diffusion-v1-5", "SD 1.5",         "Image",   "Fast single checkpoint, 512x512, great for 4-8GB VRAM"},
        {"stabilityai/sdxl-turbo",                      "SDXL Turbo",     "Image",   "1-4 step ultra-fast SDXL single checkpoint (fp16)"},
        {"city96/FLUX.1-schnell-gguf",                  "FLUX.1 Schnell", "Image",   "4-step DiT GGUF (requires T5 + CLIP-L + VAE)"},
        {"samuelchristlie/Wan2.1-T2V-1.3B-GGUF",        "Wan2.1 1.3B",    "Video",   "Text-to-video GGUF, fits 8GB VRAM w/ offload"},
        {"city96/umt5-xxl-encoder-gguf",                "UMT5-XXL",       "TextEnc", "Quantized text encoder for Wan2.1 Video"},
        {"city96/t5-v1_1-xxl-encoder-gguf",             "T5-XXL",         "TextEnc", "Quantized text encoder for FLUX models"},
        {"Comfy-Org/Wan_2.1_ComfyUI_repackaged",        "Wan2.1 VAE+",    "VAE",     "Wan2.1 VAE and repackaged split components"},
    };
}

inline std::string vision_url_encode(const std::string& in) {
    static const char* hex = "0123456789ABCDEF";
    std::string out;
    out.reserve(in.size() + 16);
    for (unsigned char c : in) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back((char)c);
        } else {
            out.push_back('%');
            out.push_back(hex[(c >> 4) & 0xF]);
            out.push_back(hex[c & 0xF]);
        }
    }
    return out;
}

inline std::vector<VisionRepoPreset> search_hf_vision_repos(const std::string& query) {
    std::vector<VisionRepoPreset> out;
    std::string url = "https://huggingface.co/api/models?search=" + vision_url_encode(query) + "&sort=downloads&direction=-1&limit=18";
    auto resp = http_request("GET", url, "", 15000);
    Json j;
    if (resp.status == 200 && Json::parse(resp.body, j) && j.is_array()) {
        for (const auto& item : j.aval) {
            std::string id = item.at("id").as_str();
            if (id.empty()) continue;
            std::string low = id;
            std::transform(low.begin(), low.end(), low.begin(), [](unsigned char c) { return (char)std::tolower(c); });
            VisionRepoPreset p;
            p.repo_id = id;
            p.name = id;
            if (low.find("wan") != std::string::npos || low.find("ltx") != std::string::npos || low.find("video") != std::string::npos || low.find("t2v") != std::string::npos)
                p.kind = "Video";
            else if (low.find("t5") != std::string::npos || low.find("clip") != std::string::npos)
                p.kind = "TextEnc";
            else if (low.find("vae") != std::string::npos)
                p.kind = "VAE";
            else
                p.kind = "Image";
            int64_t dl = (int64_t)item.at("downloads").as_double(0);
            p.summary = std::to_string(dl) + " downloads";
            out.push_back(std::move(p));
        }
    }
    return out;
}

inline std::vector<VisionHfFile> list_hf_vision_files(const std::string& repo_id, const HardwareProfile& hw) {
    std::vector<VisionHfFile> out;
    std::string url = "https://huggingface.co/api/models/" + repo_id + "?blobs=true";
    auto resp = http_request("GET", url, "", 20000);
    Json j;
    if (resp.status != 200 || !Json::parse(resp.body, j) || !j.is_object()) return out;
    const auto& sibs = j.at("siblings");
    if (!sibs.is_array()) return out;
    for (const auto& s : sibs.aval) {
        std::string rfn = s.at("rfilename").as_str();
        if (rfn.empty()) continue;
        std::string low = rfn;
        std::transform(low.begin(), low.end(), low.begin(), [](unsigned char c) { return (char)std::tolower(c); });
        bool ok = (low.size() > 5 && low.rfind(".gguf") == low.size() - 5) ||
                  (low.size() > 12 && low.rfind(".safetensors") == low.size() - 12) ||
                  (low.size() > 5 && low.rfind(".ckpt") == low.size() - 5);
        if (!ok) continue;
        VisionHfFile vf;
        vf.rel_path = rfn;
        size_t sl = rfn.rfind('/');
        vf.filename = (sl == std::string::npos) ? rfn : rfn.substr(sl + 1);
        vf.download_url = "https://huggingface.co/" + repo_id + "/resolve/main/" + rfn;
        double bytes = s.at("size").as_double(0.0);
        if (bytes <= 0.0 && s.at("lfs").is_object()) bytes = s.at("lfs").at("size").as_double(0.0);
        vf.size_mb = bytes / (1024.0 * 1024.0);
        vf.fit_level = (vf.size_mb > 0.0) ? hw.classify_model_fit(vf.size_mb) : 0;
        vf.target_subdir = vision_subdir_for_category(vision_classify_file(fs::path(utf8_to_wide(rfn))));
        out.push_back(std::move(vf));
    }
    std::sort(out.begin(), out.end(), [](const VisionHfFile& a, const VisionHfFile& b) {
        if (a.target_subdir != b.target_subdir) return a.target_subdir < b.target_subdir;
        return a.filename < b.filename;
    });
    return out;
}

inline bool download_sd_cpp_engine(
    const AppPaths& paths,
    bool use_vulkan,
    std::atomic<bool>& cancel,
    std::function<void(uint64_t done, uint64_t total, double mbps, const std::string& phase)> progress_cb,
    std::string& out_exe,
    std::string& out_err) {

    if (is_offline_effective()) {
        out_err = "Offline — connect to Wi-Fi to download stable-diffusion.cpp.";
        return false;
    }
    if (progress_cb) progress_cb(0, 0, 0.0, "Fetching latest stable-diffusion.cpp release...");
    auto resp = http_request("GET", "https://api.github.com/repos/leejet/stable-diffusion.cpp/releases/latest", "", 20000);
    Json j;
    if (resp.status != 200 || !Json::parse(resp.body, j) || !j.is_object()) {
        out_err = "Failed to query GitHub release (HTTP " + std::to_string(resp.status) + ").";
        return false;
    }
    const char* needle = use_vulkan ? "win-vulkan-x64.zip" : "win-cpu-x64.zip";
    std::string dl_url;
    std::string asset_name;
    if (j.at("assets").is_array()) {
        for (const auto& a : j.at("assets").aval) {
            std::string nm = a.at("name").as_str();
            if (nm.find(needle) != std::string::npos) {
                dl_url = a.at("browser_download_url").as_str();
                asset_name = nm;
                break;
            }
        }
    }
    if (dl_url.empty()) {
        out_err = std::string("Asset matching ") + needle + " not found in latest release.";
        return false;
    }

    std::error_code ec;
    fs::create_directories(paths.vision_bin_dir, ec);
    fs::path zip_path = paths.vision_bin_dir / "sd-cpp.zip";
    if (!http_download_file(dl_url, zip_path, cancel,
        [&](uint64_t done, uint64_t total, double mbps) {
            if (progress_cb) progress_cb(done, total, mbps, "Downloading " + asset_name + "...");
        }, out_err)) {
        return false;
    }

    if (progress_cb) progress_cb(1, 1, 0.0, "Extracting engine...");
    std::wstring cmd = L"powershell.exe -NoProfile -NonInteractive -Command \"Expand-Archive -LiteralPath '" +
        zip_path.wstring() + L"' -DestinationPath '" + paths.vision_bin_dir.wstring() + L"' -Force\"";
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    std::vector<wchar_t> cmd_buf(cmd.begin(), cmd.end());
    cmd_buf.push_back(L'\0');
    if (!CreateProcessW(nullptr, cmd_buf.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        out_err = "Failed to launch PowerShell for archive extraction.";
        return false;
    }
    WaitForSingleObject(pi.hProcess, 120000);
    DWORD exit_code = 1;
    GetExitCodeProcess(pi.hProcess, &exit_code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    fs::remove(zip_path, ec);
    if (exit_code != 0) {
        out_err = "Archive extraction failed (exit " + std::to_string(exit_code) + ").";
        return false;
    }

    Settings tmp;
    out_exe = find_sd_cli_exe(paths, tmp);
    if (out_exe.empty()) {
        out_err = "Extracted archive but sd-cli.exe was not found.";
        return false;
    }
    return true;
}

inline std::vector<std::wstring> build_sd_cli_args(
    const Settings& s,
    const std::string& prompt,
    const std::string& neg_prompt,
    const std::string& output_path) {

    std::vector<std::wstring> args;
    bool is_video = (s.vision_mode == "video");
    args.push_back(L"-M");
    args.push_back(is_video ? L"vid_gen" : L"img_gen");

    std::string mlow = s.vision_model;
    std::transform(mlow.begin(), mlow.end(), mlow.begin(), [](unsigned char c) { return (char)std::tolower(c); });
    bool use_diffusion_flag = is_video ||
        !s.vision_vae.empty() || !s.vision_t5xxl.empty() || !s.vision_clip_l.empty() ||
        mlow.find("flux") != std::string::npos || mlow.find("wan2") != std::string::npos ||
        mlow.find("wan_2") != std::string::npos || mlow.find("diffusion") != std::string::npos;

    if (!s.vision_model.empty()) {
        args.push_back(use_diffusion_flag ? L"--diffusion-model" : L"-m");
        args.push_back(utf8_to_wide(s.vision_model));
    }
    if (!s.vision_vae.empty()) { args.push_back(L"--vae"); args.push_back(utf8_to_wide(s.vision_vae)); }
    if (!s.vision_clip_l.empty()) { args.push_back(L"--clip_l"); args.push_back(utf8_to_wide(s.vision_clip_l)); }
    if (!s.vision_t5xxl.empty()) { args.push_back(L"--t5xxl"); args.push_back(utf8_to_wide(s.vision_t5xxl)); }
    if (!s.vision_lora_dir.empty()) { args.push_back(L"--lora-model-dir"); args.push_back(utf8_to_wide(s.vision_lora_dir)); }

    args.push_back(L"-p");
    args.push_back(utf8_to_wide(prompt));
    if (!neg_prompt.empty()) {
        args.push_back(L"-n");
        args.push_back(utf8_to_wide(neg_prompt));
    }

    args.push_back(L"-W"); args.push_back(std::to_wstring(std::max(128, s.vision_width)));
    args.push_back(L"-H"); args.push_back(std::to_wstring(std::max(128, s.vision_height)));
    args.push_back(L"--steps"); args.push_back(std::to_wstring(std::max(1, s.vision_steps)));
    {
        wchar_t cb[32];
        std::swprintf(cb, 32, L"%.2f", s.vision_cfg_scale);
        args.push_back(L"--cfg-scale"); args.push_back(cb);
    }
    if (!s.vision_sampler.empty()) { args.push_back(L"--sampling-method"); args.push_back(utf8_to_wide(s.vision_sampler)); }
    if (!s.vision_scheduler.empty()) { args.push_back(L"--scheduler"); args.push_back(utf8_to_wide(s.vision_scheduler)); }
    args.push_back(L"-s"); args.push_back(std::to_wstring(s.vision_seed));
    if (!is_video && s.vision_batch > 1) {
        args.push_back(L"-b"); args.push_back(std::to_wstring(s.vision_batch));
    }
    if (s.vision_clip_skip > 0) {
        args.push_back(L"--clip-skip"); args.push_back(std::to_wstring(s.vision_clip_skip));
    }
    if (!s.vision_init_image.empty()) {
        args.push_back(L"-i"); args.push_back(utf8_to_wide(s.vision_init_image));
        wchar_t sb[32];
        std::swprintf(sb, 32, L"%.2f", s.vision_strength);
        args.push_back(L"--strength"); args.push_back(sb);
    }
    if (is_video) {
        args.push_back(L"--video-frames"); args.push_back(std::to_wstring(std::max(5, s.vision_video_frames)));
        args.push_back(L"--fps"); args.push_back(std::to_wstring(std::max(1, s.vision_video_fps)));
        wchar_t fb[32];
        std::swprintf(fb, 32, L"%.2f", s.vision_flow_shift);
        args.push_back(L"--flow-shift"); args.push_back(fb);
    }
    if (s.vision_offload_cpu) args.push_back(L"--offload-to-cpu");
    if (s.vision_clip_on_cpu) args.push_back(L"--clip-on-cpu");
    if (s.vision_vae_tiling) args.push_back(L"--vae-tiling");
    if (s.vision_vae_on_cpu) args.push_back(L"--vae-on-cpu");
    if (s.vision_flash_attn) args.push_back(L"--diffusion-fa");
    if (!s.vision_weight_type.empty() && s.vision_weight_type != "auto") {
        args.push_back(L"--type"); args.push_back(utf8_to_wide(s.vision_weight_type));
    }
    if (s.vision_threads > 0) {
        args.push_back(L"-t"); args.push_back(std::to_wstring(s.vision_threads));
    }
    if (s.vision_advanced_mode) {
        if (use_diffusion_flag && s.vision_guidance > 0.0) {
            wchar_t gb[32];
            std::swprintf(gb, 32, L"%.2f", s.vision_guidance);
            args.push_back(L"--guidance"); args.push_back(gb);
        }
        if (!s.vision_rng.empty() && s.vision_rng != "cuda") {
            args.push_back(L"--rng"); args.push_back(utf8_to_wide(s.vision_rng));
        }
        if (!s.vision_extra_args.empty()) {
            std::string cur;
            bool in_q = false;
            for (char c : s.vision_extra_args) {
                if (c == '"') { in_q = !in_q; continue; }
                if (!in_q && (c == ' ' || c == '\t')) {
                    if (!cur.empty()) { args.push_back(utf8_to_wide(cur)); cur.clear(); }
                } else {
                    cur.push_back(c);
                }
            }
            if (!cur.empty()) args.push_back(utf8_to_wide(cur));
        }
    }
    args.push_back(L"-o"); args.push_back(utf8_to_wide(output_path));
    return args;
}

inline std::string quote_win_arg(const std::wstring& a) {
    std::string s = wide_to_utf8(a);
    if (s.find(' ') == std::string::npos && s.find('\t') == std::string::npos && s.find('"') == std::string::npos)
        return s;
    std::string out = "\"";
    for (char c : s) {
        if (c == '"') out += "\\\"";
        else out.push_back(c);
    }
    out.push_back('"');
    return out;
}

inline std::wstring quote_win_arg_w(const std::wstring& a) {
    if (a.find(L' ') == std::wstring::npos && a.find(L'\t') == std::wstring::npos && a.find(L'"') == std::wstring::npos)
        return a;
    std::wstring out = L"\"";
    for (wchar_t c : a) {
        if (c == L'"') out += L"\\\"";
        else out.push_back(c);
    }
    out.push_back(L'"');
    return out;
}

inline std::string build_sd_cli_preview(const std::string& exe_path, const Settings& s,
                                        const std::string& prompt, const std::string& neg_prompt,
                                        const std::string& output_path) {
    std::string out = exe_path.empty() ? "sd-cli.exe" : fs::path(utf8_to_wide(exe_path)).filename().string();
    auto args = build_sd_cli_args(s, prompt.empty() ? "<prompt>" : prompt, neg_prompt, output_path.empty() ? "out.png" : output_path);
    for (const auto& a : args) out += " " + quote_win_arg(a);
    return out;
}

inline std::vector<VisionOutputItem> scan_vision_outputs(const AppPaths& paths) {
    std::vector<VisionOutputItem> out;
    std::error_code ec;
    if (!fs::exists(paths.vision_outputs_dir, ec)) return out;
    for (const auto& ent : fs::directory_iterator(paths.vision_outputs_dir, ec)) {
        if (!ent.is_regular_file(ec)) continue;
        std::string ext = wide_to_utf8(ent.path().extension().wstring());
        std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return (char)std::tolower(c); });
        bool is_img = (ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".webp");
        bool is_vid = (ext == ".avi" || ext == ".webm" || ext == ".mp4");
        if (!is_img && !is_vid) continue;
        VisionOutputItem it;
        it.filename = wide_to_utf8(ent.path().filename().wstring());
        it.full_path = wide_to_utf8(ent.path().wstring());
        it.is_video = is_vid;
        it.size_bytes = fs::file_size(ent.path(), ec);
        auto ftime = fs::last_write_time(ent.path(), ec);
        it.timestamp = std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
        (void)ftime;
        fs::path meta = fs::path(ent.path().wstring() + L".json");
        if (fs::exists(meta, ec)) {
            Json j;
            if (Json::parse(read_text_file(meta), j) && j.is_object()) {
                it.prompt = j.at("prompt").as_str();
                it.model = j.at("model").as_str();
                it.width = j.at("width").as_int();
                it.height = j.at("height").as_int();
                it.steps = j.at("steps").as_int();
                it.elapsed_sec = j.at("elapsed_sec").as_double();
                it.timestamp = (int64_t)j.at("timestamp").as_double((double)it.timestamp);
            }
        }
        out.push_back(std::move(it));
    }
    std::sort(out.begin(), out.end(), [](const VisionOutputItem& a, const VisionOutputItem& b) {
        return a.timestamp > b.timestamp;
    });
    return out;
}

class VisionEngineRunner {
public:
    std::atomic<bool> running{false};
    std::atomic<bool> cancelled{false};
    std::atomic<double> progress{0.0};

    std::mutex mu;
    std::string status_line = "Idle";
    std::deque<std::string> logs;

    ~VisionEngineRunner() { cancel(); }

    void push_log(const std::string& line) {
        std::lock_guard<std::mutex> lk(mu);
        logs.push_back(line);
        while (logs.size() > 250) logs.pop_front();
    }

    std::vector<std::string> get_logs_snapshot() {
        std::lock_guard<std::mutex> lk(mu);
        return {logs.begin(), logs.end()};
    }

    std::string get_status() {
        std::lock_guard<std::mutex> lk(mu);
        return status_line;
    }

    void set_status(const std::string& s) {
        std::lock_guard<std::mutex> lk(mu);
        status_line = s;
    }

    void cancel() {
        cancelled.store(true);
        std::lock_guard<std::mutex> lk(job_mu_);
        if (job_) {
            TerminateJobObject(job_, 1);
            CloseHandle(job_);
            job_ = nullptr;
        }
    }

    void run_async(
        const std::string& exe_path,
        const Settings& s,
        const HardwareProfile& hw,
        const AppPaths& paths,
        const std::string& prompt,
        const std::string& neg_prompt,
        std::function<void()> on_update,
        std::function<void(bool ok, const std::string& out_path, const std::string& msg)> on_done) {

        if (running.exchange(true)) return;
        cancelled.store(false);
        progress.store(0.0);
        {
            std::lock_guard<std::mutex> lk(mu);
            logs.clear();
            status_line = "Launching sd-cli...";
        }

        std::thread([this, exe_path, s, hw, paths, prompt, neg_prompt, on_update, on_done]() {
            auto t0 = std::chrono::steady_clock::now();
            bool is_video = (s.vision_mode == "video");
            std::string ext = is_video ? ("." + (s.vision_video_format.empty() ? "avi" : s.vision_video_format)) : ".png";
            fs::path out_file = paths.vision_outputs_dir / ((is_video ? "vid_" : "img_") + make_id().substr(0, 8) + ext);
            std::string out_path = wide_to_utf8(out_file.wstring());

            auto args = build_sd_cli_args(s, prompt, neg_prompt, out_path);
            std::wstring cmdline = quote_win_arg_w(utf8_to_wide(exe_path));
            for (const auto& a : args) cmdline += L" " + quote_win_arg_w(a);
            push_log("> " + wide_to_utf8(cmdline));

            if (hw.is_amd_polaris) {
                SetEnvironmentVariableW(L"GGML_VK_ALLOW_GRAPHICS_QUEUE", L"1");
                SetEnvironmentVariableW(L"GGML_VK_AVOID_8BIT_VECTORS", L"1");
                SetEnvironmentVariableW(L"GGML_VK_ASYNC_USE_TRANSFER_QUEUE", L"1");
                SetEnvironmentVariableW(L"GGML_VK_DISABLE_MULTI_ADD", L"1");
            }

            SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
            HANDLE hRead = nullptr, hWrite = nullptr;
            if (!CreatePipe(&hRead, &hWrite, &sa, 0)) {
                running.store(false);
                set_status("Failed to create pipe.");
                if (on_done) on_done(false, "", "Failed to create pipe.");
                return;
            }
            SetHandleInformation(hRead, HANDLE_FLAG_INHERIT, 0);

            STARTUPINFOW si{};
            si.cb = sizeof(si);
            si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
            si.wShowWindow = SW_HIDE;
            si.hStdOutput = hWrite;
            si.hStdError = hWrite;
            si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);

            PROCESS_INFORMATION pi{};
            std::vector<wchar_t> buf(cmdline.begin(), cmdline.end());
            buf.push_back(L'\0');
            std::wstring work_dir = fs::path(utf8_to_wide(exe_path)).parent_path().wstring();

            BOOL ok_proc = CreateProcessW(nullptr, buf.data(), nullptr, nullptr, TRUE,
                CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr, work_dir.c_str(), &si, &pi);
            CloseHandle(hWrite);
            if (!ok_proc) {
                CloseHandle(hRead);
                running.store(false);
                std::string msg = "Failed to launch sd-cli.exe (err " + std::to_string(GetLastError()) + ").";
                set_status(msg);
                push_log(msg);
                if (on_done) on_done(false, "", msg);
                return;
            }

            HANDLE job = CreateJobObjectW(nullptr, nullptr);
            if (job) {
                JOBOBJECT_EXTENDED_LIMIT_INFORMATION jeli{};
                jeli.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
                SetInformationJobObject(job, JobObjectExtendedLimitInformation, &jeli, sizeof(jeli));
                AssignProcessToJobObject(job, pi.hProcess);
                std::lock_guard<std::mutex> lk(job_mu_);
                job_ = job;
            }
            ResumeThread(pi.hThread);

            std::string partial;
            char chunk[1024];
            DWORD got = 0;
            std::regex re_step(R"((\d+)\s*/\s*(\d+))");
            std::regex re_pct(R"((\d{1,3})\s*%)");
            auto last_notify = std::chrono::steady_clock::now();

            while (ReadFile(hRead, chunk, sizeof(chunk) - 1, &got, nullptr) && got > 0) {
                chunk[got] = '\0';
                partial.append(chunk, got);
                size_t pos = 0;
                while ((pos = partial.find_first_of("\r\n")) != std::string::npos) {
                    std::string line = partial.substr(0, pos);
                    partial.erase(0, pos + 1);
                    while (!line.empty() && line.back() == ' ') line.pop_back();
                    if (line.empty()) continue;
                    push_log(line);
                    std::smatch m;
                    if (std::regex_search(line, m, re_step)) {
                        int a = std::stoi(m[1].str());
                        int b = std::stoi(m[2].str());
                        if (b > 0 && a <= b) progress.store((double)a / (double)b);
                    } else if (std::regex_search(line, m, re_pct)) {
                        int p = std::stoi(m[1].str());
                        if (p >= 0 && p <= 100) progress.store((double)p / 100.0);
                    }
                    set_status(line.substr(0, 96));
                }
                auto now = std::chrono::steady_clock::now();
                if (std::chrono::duration_cast<std::chrono::milliseconds>(now - last_notify).count() >= 150) {
                    last_notify = now;
                    if (on_update) on_update();
                }
            }
            if (!partial.empty()) push_log(partial);

            WaitForSingleObject(pi.hProcess, INFINITE);
            DWORD exit_code = 1;
            GetExitCodeProcess(pi.hProcess, &exit_code);
            CloseHandle(pi.hProcess);
            CloseHandle(pi.hThread);
            CloseHandle(hRead);
            {
                std::lock_guard<std::mutex> lk(job_mu_);
                if (job_) { CloseHandle(job_); job_ = nullptr; }
            }

            double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            std::error_code ec;
            bool success = (!cancelled.load() && exit_code == 0 && fs::exists(out_file, ec) && fs::file_size(out_file, ec) > 0);
            if (success) {
                progress.store(1.0);
                Json meta = Json::object();
                meta["prompt"] = prompt;
                meta["negative_prompt"] = neg_prompt;
                meta["model"] = s.vision_model.empty() ? "" : wide_to_utf8(fs::path(utf8_to_wide(s.vision_model)).filename().wstring());
                meta["width"] = s.vision_width;
                meta["height"] = s.vision_height;
                meta["steps"] = s.vision_steps;
                meta["cfg_scale"] = s.vision_cfg_scale;
                meta["seed"] = (double)s.vision_seed;
                meta["elapsed_sec"] = elapsed;
                meta["timestamp"] = (double)now_unix();
                write_text_file(fs::path(out_file.wstring() + L".json"), meta.dump(2));
                char msg[128];
                std::snprintf(msg, sizeof(msg), "Generated %s in %.1fs", wide_to_utf8(out_file.filename().wstring()).c_str(), elapsed);
                set_status(msg);
                running.store(false);
                if (on_done) on_done(true, out_path, msg);
            } else {
                std::string msg = cancelled.load() ? "Generation cancelled."
                    : ("sd-cli exited with code " + std::to_string(exit_code) + " (check Logs).");
                set_status(msg);
                running.store(false);
                if (on_done) on_done(false, "", msg);
            }
        }).detach();
    }

private:
    std::mutex job_mu_;
    HANDLE job_ = nullptr;
};

} // namespace hc
