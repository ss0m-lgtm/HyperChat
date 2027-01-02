#pragma once
#define NOMINMAX
#include <windows.h>
#include <mmsystem.h>
#include <sapi.h>

#include "http_client.hpp"
#include "storage.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace hc {

namespace fs = std::filesystem;

struct VoiceModelCatalogItem {
    std::string id;
    std::string name;
    std::string filename;
    std::string size_label;
    std::string desc;
    std::string url;
    std::string extra_url;
    std::string extra_filename;
    bool is_tts = false;
};

inline std::vector<VoiceModelCatalogItem> curated_whisper_models() {
    return {
        {"tiny-en", "Whisper Tiny (EN)", "ggml-tiny.en.bin", "75 MB", "Fastest English dictation",
         "https://huggingface.co/ggerganov/whisper.cpp/resolve/main/ggml-tiny.en.bin", "", "", false},
        {"tiny", "Whisper Tiny", "ggml-tiny.bin", "75 MB", "Fastest multilingual",
         "https://huggingface.co/ggerganov/whisper.cpp/resolve/main/ggml-tiny.bin", "", "", false},
        {"base-en", "Whisper Base (EN)", "ggml-base.en.bin", "142 MB", "Balanced English (recommended)",
         "https://huggingface.co/ggerganov/whisper.cpp/resolve/main/ggml-base.en.bin", "", "", false},
        {"base", "Whisper Base", "ggml-base.bin", "142 MB", "Balanced multilingual",
         "https://huggingface.co/ggerganov/whisper.cpp/resolve/main/ggml-base.bin", "", "", false},
        {"small", "Whisper Small", "ggml-small.bin", "466 MB", "High accuracy multilingual",
         "https://huggingface.co/ggerganov/whisper.cpp/resolve/main/ggml-small.bin", "", "", false},
        {"turbo-q5", "Whisper Large v3 Turbo", "ggml-large-v3-turbo-q5_0.bin", "547 MB", "Best quality, Q5_0",
         "https://huggingface.co/ggerganov/whisper.cpp/resolve/main/ggml-large-v3-turbo-q5_0.bin", "", "", false},
    };
}

inline std::vector<VoiceModelCatalogItem> curated_piper_voices() {
    return {
        {"en-lessac", "Lessac (US English)", "en_US-lessac-medium.onnx", "63 MB", "Clear neutral US voice",
         "https://huggingface.co/rhasspy/piper-voices/resolve/main/en/en_US/lessac/medium/en_US-lessac-medium.onnx",
         "https://huggingface.co/rhasspy/piper-voices/resolve/main/en/en_US/lessac/medium/en_US-lessac-medium.onnx.json",
         "en_US-lessac-medium.onnx.json", true},
        {"en-amy", "Amy (US Female)", "en_US-amy-medium.onnx", "63 MB", "Natural US female voice",
         "https://huggingface.co/rhasspy/piper-voices/resolve/main/en/en_US/amy/medium/en_US-amy-medium.onnx",
         "https://huggingface.co/rhasspy/piper-voices/resolve/main/en/en_US/amy/medium/en_US-amy-medium.onnx.json",
         "en_US-amy-medium.onnx.json", true},
        {"en-alba", "Alba (UK English)", "en_GB-alba-medium.onnx", "63 MB", "Warm British voice",
         "https://huggingface.co/rhasspy/piper-voices/resolve/main/en/en_GB/alba/medium/en_GB-alba-medium.onnx",
         "https://huggingface.co/rhasspy/piper-voices/resolve/main/en/en_GB/alba/medium/en_GB-alba-medium.onnx.json",
         "en_GB-alba-medium.onnx.json", true},
        {"ru-dmitri", "Dmitri (Russian)", "ru_RU-dmitri-medium.onnx", "63 MB", "Clear Russian male voice",
         "https://huggingface.co/rhasspy/piper-voices/resolve/main/ru/ru_RU/dmitri/medium/ru_RU-dmitri-medium.onnx",
         "https://huggingface.co/rhasspy/piper-voices/resolve/main/ru/ru_RU/dmitri/medium/ru_RU-dmitri-medium.onnx.json",
         "ru_RU-dmitri-medium.onnx.json", true},
    };
}

inline std::string find_exe_recursive(const fs::path& root, const std::vector<std::string>& names) {
    std::error_code ec;
    if (!fs::exists(root, ec) || !fs::is_directory(root, ec)) return {};
    size_t best_rank = names.size();
    std::string best_path;
    for (const auto& entry : fs::recursive_directory_iterator(root, fs::directory_options::skip_permission_denied, ec)) {
        if (!entry.is_regular_file(ec)) continue;
        std::string fn = wide_to_utf8(entry.path().filename().wstring());
        std::string low = fn;
        std::transform(low.begin(), low.end(), low.begin(), [](unsigned char c) { return (char)std::tolower(c); });
        for (size_t i = 0; i < best_rank; ++i) {
            if (low == names[i]) {
                best_rank = i;
                best_path = wide_to_utf8(entry.path().wstring());
                if (best_rank == 0) return best_path;
                break;
            }
        }
    }
    return best_path;
}

inline std::string find_whisper_cli_exe(const AppPaths& paths, const Settings& s) {
    std::error_code ec;
    if (!s.voice_whisper_exe.empty()) {
        fs::path p(utf8_to_wide(s.voice_whisper_exe));
        if (fs::exists(p, ec)) {
            std::string fn = wide_to_utf8(p.filename().wstring());
            std::transform(fn.begin(), fn.end(), fn.begin(), [](unsigned char c) { return (char)std::tolower(c); });
            if (fn == "main.exe") {
                fs::path sibling = p.parent_path() / L"whisper-cli.exe";
                if (fs::exists(sibling, ec)) return wide_to_utf8(sibling.wstring());
            }
            return s.voice_whisper_exe;
        }
    }
    return find_exe_recursive(paths.voice_bin_dir, {"whisper-cli.exe", "main.exe"});
}

inline std::string find_piper_exe(const AppPaths& paths, const Settings& s) {
    std::error_code ec;
    if (!s.voice_piper_exe.empty() && fs::exists(fs::path(utf8_to_wide(s.voice_piper_exe)), ec)) {
        return s.voice_piper_exe;
    }
    return find_exe_recursive(paths.voice_bin_dir, {"piper.exe"});
}

inline std::vector<std::string> scan_installed_voice_files(const fs::path& dir, const std::string& ext_low) {
    std::vector<std::string> out;
    std::error_code ec;
    if (!fs::exists(dir, ec) || !fs::is_directory(dir, ec)) return out;
    for (const auto& entry : fs::directory_iterator(dir, ec)) {
        if (!entry.is_regular_file(ec)) continue;
        std::string ext = wide_to_utf8(entry.path().extension().wstring());
        std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return (char)std::tolower(c); });
        if (ext == ext_low) out.push_back(wide_to_utf8(entry.path().filename().wstring()));
    }
    std::sort(out.begin(), out.end());
    return out;
}

inline std::vector<std::string> scan_installed_whisper_models(const AppPaths& paths) {
    return scan_installed_voice_files(paths.voice_models_dir, ".bin");
}

inline std::vector<std::string> scan_installed_piper_voices(const AppPaths& paths) {
    return scan_installed_voice_files(paths.voice_tts_dir, ".onnx");
}

inline bool extract_zip_powershell(const fs::path& zip_path, const fs::path& dest_dir, std::string& err_out) {
    std::error_code ec;
    fs::create_directories(dest_dir, ec);
    std::string zip_s = wide_to_utf8(zip_path.wstring());
    std::string dst_s = wide_to_utf8(dest_dir.wstring());
    auto esc_ps = [](std::string s) {
        size_t p = 0;
        while ((p = s.find('\'', p)) != std::string::npos) { s.replace(p, 1, "''"); p += 2; }
        return s;
    };
    std::string cmd = "powershell.exe -NoProfile -NonInteractive -ExecutionPolicy Bypass -Command \"Expand-Archive -LiteralPath '"
                    + esc_ps(zip_s) + "' -DestinationPath '" + esc_ps(dst_s) + "' -Force\"";
    std::wstring wcmd = utf8_to_wide(cmd);
    std::vector<wchar_t> buf(wcmd.begin(), wcmd.end());
    buf.push_back(L'\0');

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, buf.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        err_out = "Failed to launch PowerShell Expand-Archive";
        return false;
    }
    WaitForSingleObject(pi.hProcess, 120000);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    if (code != 0) {
        err_out = "Archive extraction failed (exit " + std::to_string(code) + ")";
        return false;
    }
    return true;
}

inline bool download_whisper_engine(
    const AppPaths& paths,
    std::atomic<bool>& cancel,
    const std::function<void(uint64_t done, uint64_t total, const std::string& phase)>& on_progress,
    std::string& out_exe,
    std::string& err_out) {

    if (is_offline_effective()) { err_out = "Offline — connect to Wi-Fi to download whisper.cpp."; return false; }
    if (on_progress) on_progress(0, 0, "Checking latest whisper.cpp release...");

    auto resp = http_request("GET", "https://api.github.com/repos/ggml-org/whisper.cpp/releases?per_page=8", "", 15000);
    if (resp.status != 200) { err_out = "GitHub API failed (" + std::to_string(resp.status) + " " + resp.error + ")"; return false; }

    Json rels;
    if (!Json::parse(resp.body, rels) || !rels.is_array()) { err_out = "Invalid GitHub release response."; return false; }

    std::string dl_url, asset_name;
    for (const auto& r : rels.aval) {
        const auto& assets = r.at("assets");
        if (!assets.is_array() || assets.aval.empty()) continue;
        for (const auto& a : assets.aval) {
            std::string nm = a.at("name").as_str();
            if (nm == "whisper-bin-x64.zip") {
                dl_url = a.at("browser_download_url").as_str();
                asset_name = nm;
                break;
            }
        }
        if (!dl_url.empty()) break;
        for (const auto& a : assets.aval) {
            std::string nm = a.at("name").as_str();
            if (nm.find("bin-x64.zip") != std::string::npos && nm.find("cuda") == std::string::npos) {
                dl_url = a.at("browser_download_url").as_str();
                asset_name = nm;
                break;
            }
        }
        if (!dl_url.empty()) break;
    }
    if (dl_url.empty()) { err_out = "Could not find whisper-bin-x64.zip in recent releases."; return false; }

    fs::path zip_dest = paths.voice_bin_dir / utf8_to_wide(asset_name);
    if (on_progress) on_progress(0, 0, "Downloading " + asset_name + "...");
    bool ok = http_download_file(dl_url, zip_dest, cancel, [&](uint64_t d, uint64_t t, double mbps) {
        if (on_progress) {
            char msg[96];
            std::snprintf(msg, sizeof(msg), "Downloading whisper.cpp... %.1f MB/s", mbps);
            on_progress(d, t, msg);
        }
    }, err_out);
    if (!ok) return false;

    if (on_progress) on_progress(1, 1, "Extracting whisper-cli.exe...");
    fs::path target_dir = paths.voice_bin_dir / L"whisper";
    if (!extract_zip_powershell(zip_dest, target_dir, err_out)) return false;
    std::error_code ec;
    fs::remove(zip_dest, ec);

    out_exe = find_exe_recursive(target_dir, {"whisper-cli.exe", "main.exe"});
    if (out_exe.empty()) { err_out = "whisper-cli.exe not found inside archive."; return false; }
    return true;
}

inline bool download_piper_engine(
    const AppPaths& paths,
    std::atomic<bool>& cancel,
    const std::function<void(uint64_t done, uint64_t total, const std::string& phase)>& on_progress,
    std::string& out_exe,
    std::string& err_out) {

    if (is_offline_effective()) { err_out = "Offline — connect to Wi-Fi to download Piper TTS."; return false; }
    if (on_progress) on_progress(0, 0, "Checking latest Piper release...");

    auto resp = http_request("GET", "https://api.github.com/repos/rhasspy/piper/releases/latest", "", 15000);
    if (resp.status != 200) { err_out = "GitHub API failed (" + std::to_string(resp.status) + " " + resp.error + ")"; return false; }

    Json rel;
    if (!Json::parse(resp.body, rel) || !rel.is_object()) { err_out = "Invalid Piper release JSON."; return false; }
    std::string dl_url;
    const auto& assets = rel.at("assets");
    if (assets.is_array()) {
        for (const auto& a : assets.aval) {
            std::string nm = a.at("name").as_str();
            if (nm == "piper_windows_amd64.zip") {
                dl_url = a.at("browser_download_url").as_str();
                break;
            }
        }
    }
    if (dl_url.empty()) { err_out = "piper_windows_amd64.zip not found."; return false; }

    fs::path zip_dest = paths.voice_bin_dir / L"piper_windows_amd64.zip";
    bool ok = http_download_file(dl_url, zip_dest, cancel, [&](uint64_t d, uint64_t t, double mbps) {
        if (on_progress) {
            char msg[96];
            std::snprintf(msg, sizeof(msg), "Downloading Piper TTS... %.1f MB/s", mbps);
            on_progress(d, t, msg);
        }
    }, err_out);
    if (!ok) return false;

    if (on_progress) on_progress(1, 1, "Extracting piper.exe...");
    fs::path target_dir = paths.voice_bin_dir / L"piper";
    if (!extract_zip_powershell(zip_dest, target_dir, err_out)) return false;
    std::error_code ec;
    fs::remove(zip_dest, ec);

    out_exe = find_exe_recursive(target_dir, {"piper.exe"});
    if (out_exe.empty()) { err_out = "piper.exe not found inside archive."; return false; }
    return true;
}

inline bool download_voice_model(
    const AppPaths& paths,
    const VoiceModelCatalogItem& item,
    std::atomic<bool>& cancel,
    const std::function<void(uint64_t done, uint64_t total, const std::string& phase)>& on_progress,
    std::string& out_path,
    std::string& err_out) {

    if (is_offline_effective()) { err_out = "Offline — connect to Wi-Fi to download voice models."; return false; }
    fs::path dir = item.is_tts ? paths.voice_tts_dir : paths.voice_models_dir;
    fs::path dest = dir / utf8_to_wide(item.filename);

    bool ok = http_download_file(item.url, dest, cancel, [&](uint64_t d, uint64_t t, double mbps) {
        if (on_progress) {
            char msg[128];
            std::snprintf(msg, sizeof(msg), "Downloading %s... %.1f MB/s", item.name.c_str(), mbps);
            on_progress(d, t, msg);
        }
    }, err_out);
    if (!ok) return false;

    if (!item.extra_url.empty() && !item.extra_filename.empty()) {
        fs::path edest = dir / utf8_to_wide(item.extra_filename);
        std::string eerr;
        if (!http_download_file(item.extra_url, edest, cancel, nullptr, eerr)) {
            err_out = "Model downloaded, but config JSON failed: " + eerr;
            return false;
        }
    }
    out_path = wide_to_utf8(dest.wstring());
    return true;
}

// Writes a valid 16-bit mono PCM RIFF/WAVE file with optional DSP processing
inline bool write_pcm16_wav(
    const fs::path& dest_wav,
    std::vector<int16_t> samples,
    uint32_t sample_rate,
    bool boost_quiet = false,
    bool noise_gate = false,
    bool auto_gain = false,
    std::string* err_out = nullptr) {

    if (samples.empty()) {
        if (err_out) *err_out = "No audio captured.";
        return false;
    }

    if (noise_gate) {
        const int thresh = 220;
        for (auto& s : samples) {
            if (std::abs((int)s) < thresh) s = 0;
        }
    }
    if (boost_quiet || auto_gain) {
        int peak = 1;
        for (int16_t s : samples) peak = std::max(peak, std::abs((int)s));
        double target = auto_gain ? 26000.0 : 22000.0;
        double gain = target / (double)peak;
        if (boost_quiet) gain = std::min(8.0, std::max(1.0, gain));
        else gain = std::min(4.0, std::max(0.5, gain));
        for (auto& s : samples) {
            double v = (double)s * gain;
            if (v > 32767.0) v = 32767.0;
            if (v < -32768.0) v = -32768.0;
            s = (int16_t)v;
        }
    }

    std::error_code ec;
    fs::create_directories(dest_wav.parent_path(), ec);
    std::ofstream ofs(dest_wav, std::ios::binary | std::ios::trunc);
    if (!ofs) {
        if (err_out) *err_out = "Failed to open WAV output file.";
        return false;
    }

    uint32_t data_bytes = (uint32_t)(samples.size() * sizeof(int16_t));
    uint32_t riff_size = 36 + data_bytes;
    uint32_t fmt_size = 16;
    uint16_t audio_fmt = 1;
    uint16_t num_ch = 1;
    uint32_t byte_rate = sample_rate * num_ch * 2;
    uint16_t block_align = num_ch * 2;
    uint16_t bits_per_sample = 16;

    ofs.write("RIFF", 4);
    ofs.write((const char*)&riff_size, 4);
    ofs.write("WAVE", 4);
    ofs.write("fmt ", 4);
    ofs.write((const char*)&fmt_size, 4);
    ofs.write((const char*)&audio_fmt, 2);
    ofs.write((const char*)&num_ch, 2);
    ofs.write((const char*)&sample_rate, 4);
    ofs.write((const char*)&byte_rate, 4);
    ofs.write((const char*)&block_align, 2);
    ofs.write((const char*)&bits_per_sample, 2);
    ofs.write("data", 4);
    ofs.write((const char*)&data_bytes, 4);
    ofs.write((const char*)samples.data(), data_bytes);
    return ofs.good();
}

// Zero-idle-overhead native Win32 microphone recorder (16 kHz, 16-bit mono PCM)
class VoiceRecorder {
public:
    static constexpr uint32_t SAMPLE_RATE = 16000;
    static constexpr size_t NUM_BUFS = 4;
    static constexpr size_t BUF_SAMPLES = 4000; // 250 ms per buffer

    ~VoiceRecorder() { abort(); }

    bool is_recording() const { return recording_.load(); }

    double elapsed_sec() const {
        if (!recording_.load()) return 0.0;
        return (GetTickCount64() - start_ms_.load()) / 1000.0;
    }

    bool start(std::string& err_out) {
        if (recording_.load()) return true;
        std::lock_guard<std::mutex> lk(mu_);
        pcm_.clear();
        stop_requested_.store(false);

        WAVEFORMATEX wf{};
        wf.wFormatTag = WAVE_FORMAT_PCM;
        wf.nChannels = 1;
        wf.nSamplesPerSec = SAMPLE_RATE;
        wf.wBitsPerSample = 16;
        wf.nBlockAlign = 2;
        wf.nAvgBytesPerSec = SAMPLE_RATE * 2;

        MMRESULT mr = waveInOpen(&hwi_, WAVE_MAPPER, &wf, (DWORD_PTR)&VoiceRecorder::wave_cb, (DWORD_PTR)this, CALLBACK_FUNCTION);
        if (mr != MMSYSERR_NOERROR) {
            err_out = "No microphone available (waveInOpen error " + std::to_string(mr) + ").";
            hwi_ = nullptr;
            return false;
        }

        for (size_t i = 0; i < NUM_BUFS; ++i) {
            bufs_[i].assign(BUF_SAMPLES, 0);
            hdrs_[i] = WAVEHDR{};
            hdrs_[i].lpData = (LPSTR)bufs_[i].data();
            hdrs_[i].dwBufferLength = (DWORD)(BUF_SAMPLES * sizeof(int16_t));
            waveInPrepareHeader(hwi_, &hdrs_[i], sizeof(WAVEHDR));
            waveInAddBuffer(hwi_, &hdrs_[i], sizeof(WAVEHDR));
        }

        recording_.store(true);
        start_ms_.store(GetTickCount64());
        mr = waveInStart(hwi_);
        if (mr != MMSYSERR_NOERROR) {
            recording_.store(false);
            close_locked();
            err_out = "Failed to start microphone capture.";
            return false;
        }
        return true;
    }

    bool stop_and_save_wav(const fs::path& dest_wav, const Settings& s, std::string& err_out) {
        if (!recording_.load()) { err_out = "Not recording."; return false; }
        stop_requested_.store(true);
        recording_.store(false);
        std::vector<int16_t> captured;
        {
            std::lock_guard<std::mutex> lk(mu_);
            close_locked();
            captured = std::move(pcm_);
            pcm_.clear();
        }
        return write_pcm16_wav(dest_wav, std::move(captured), SAMPLE_RATE,
            s.boost_quiet_speech, s.noise_suppression, s.automatic_gain, &err_out);
    }

    void abort() {
        stop_requested_.store(true);
        recording_.store(false);
        std::lock_guard<std::mutex> lk(mu_);
        close_locked();
        pcm_.clear();
    }

private:
    HWAVEIN hwi_ = nullptr;
    WAVEHDR hdrs_[NUM_BUFS]{};
    std::vector<int16_t> bufs_[NUM_BUFS];
    std::vector<int16_t> pcm_;
    std::mutex mu_;
    std::atomic<bool> recording_{false};
    std::atomic<bool> stop_requested_{false};
    std::atomic<ULONGLONG> start_ms_{0};

    void close_locked() {
        if (!hwi_) return;
        HWAVEIN h = hwi_;
        hwi_ = nullptr;
        waveInReset(h);
        for (size_t i = 0; i < NUM_BUFS; ++i) {
            if (hdrs_[i].dwFlags & WHDR_PREPARED) {
                waveInUnprepareHeader(h, &hdrs_[i], sizeof(WAVEHDR));
            }
        }
        waveInClose(h);
    }

    static void CALLBACK wave_cb(HWAVEIN hwi, UINT msg, DWORD_PTR inst, DWORD_PTR param1, DWORD_PTR) {
        if (msg != WIM_DATA || !inst) return;
        auto* self = reinterpret_cast<VoiceRecorder*>(inst);
        auto* hdr = reinterpret_cast<WAVEHDR*>(param1);
        if (!hdr || hdr->dwBytesRecorded == 0) return;

        size_t n_samples = hdr->dwBytesRecorded / sizeof(int16_t);
        auto* data = reinterpret_cast<const int16_t*>(hdr->lpData);
        if (self->recording_.load() && !self->stop_requested_.load()) {
            std::lock_guard<std::mutex> lk(self->mu_);
            if (self->pcm_.size() + n_samples <= SAMPLE_RATE * 180) { // max 3 min safety cap
                self->pcm_.insert(self->pcm_.end(), data, data + n_samples);
            }
            if (self->hwi_ == hwi && !self->stop_requested_.load()) {
                waveInAddBuffer(hwi, hdr, sizeof(WAVEHDR));
            }
        }
    }
};

inline std::string strip_whisper_timestamps(const std::string& raw) {
    std::string out;
    size_t i = 0;
    while (i < raw.size()) {
        if (raw[i] == '[') {
            size_t end = raw.find(']', i);
            if (end != std::string::npos && raw.find("-->", i) < end) {
                i = end + 1;
                continue;
            }
        }
        out.push_back(raw[i]);
        ++i;
    }
    while (!out.empty() && std::isspace((unsigned char)out.front())) out.erase(out.begin());
    while (!out.empty() && std::isspace((unsigned char)out.back())) out.pop_back();
    std::string clean;
    bool sp = false;
    for (char c : out) {
        if (c == '\r' || c == '\n' || c == '\t' || c == ' ') {
            if (!sp && !clean.empty()) clean.push_back(' ');
            sp = true;
        } else {
            clean.push_back(c);
            sp = false;
        }
    }
    return clean;
}

// Convert a Unicode path to an ASCII-safe path for ANSI-only Windows CLIs (whisper-cli.exe, piper.exe)
// so non-ASCII usernames (e.g. Cyrillic/CJK) never trigger fopen/abort (0xC0000409).
inline std::wstring to_ansi_safe_path_w(const fs::path& target, const fs::path& base_dir) {
    auto is_pure_ascii = [](const std::wstring& s) {
        for (wchar_t c : s) if (c > 0x7F) return false;
        return !s.empty();
    };
    std::error_code ec;
    if (!base_dir.empty()) {
        fs::path rel = fs::relative(target, base_dir, ec);
        if (!ec && !rel.empty() && is_pure_ascii(rel.wstring())) {
            return rel.wstring();
        }
    }
    if (is_pure_ascii(target.wstring())) return target.wstring();
    wchar_t short_buf[MAX_PATH] = {};
    DWORD n = GetShortPathNameW(target.c_str(), short_buf, MAX_PATH);
    if (n > 0 && n < MAX_PATH && is_pure_ascii(short_buf)) return std::wstring(short_buf, n);
    // File may not exist yet (e.g. output WAV): shorten parent dir + append filename
    fs::path par = target.parent_path();
    if (!par.empty()) {
        n = GetShortPathNameW(par.c_str(), short_buf, MAX_PATH);
        if (n > 0 && n < MAX_PATH) {
            fs::path joined = fs::path(std::wstring(short_buf, n)) / target.filename();
            if (is_pure_ascii(joined.wstring())) return joined.wstring();
        }
    }
    return target.wstring();
}

inline std::string transcribe_wav_whisper(
    const AppPaths& paths,
    const Settings& s,
    const fs::path& wav_path,
    std::string& err_out) {

    std::string exe = find_whisper_cli_exe(paths, s);
    if (exe.empty()) { err_out = "whisper-cli.exe not installed. Open Settings -> Voice."; return {}; }

    std::string model_name = s.voice_stt_model;
    if (model_name.empty()) {
        auto inst = scan_installed_whisper_models(paths);
        if (!inst.empty()) model_name = inst[0];
    }
    if (model_name.empty()) { err_out = "No Whisper model installed. Open Settings -> Voice to download one."; return {}; }

    fs::path model_path = paths.voice_models_dir / utf8_to_wide(model_name);
    if (!fs::exists(model_path)) {
        fs::path alt(utf8_to_wide(model_name));
        if (fs::exists(alt)) model_path = alt;
        else { err_out = "Whisper model file missing: " + model_name; return {}; }
    }

    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;
    HANDLE hRead = nullptr, hWrite = nullptr;
    if (!CreatePipe(&hRead, &hWrite, &sa, 0)) { err_out = "CreatePipe failed"; return {}; }
    SetHandleInformation(hRead, HANDLE_FLAG_INHERIT, 0);

    HANDLE hNul = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.hStdOutput = hWrite;
    si.hStdError = (hNul != INVALID_HANDLE_VALUE) ? hNul : hWrite;
    si.wShowWindow = SW_HIDE;

    fs::path work_dir_p = paths.app_dir;
    std::wstring safe_model = to_ansi_safe_path_w(model_path, work_dir_p);
    std::wstring safe_wav   = to_ansi_safe_path_w(wav_path, work_dir_p);

    std::wstring wcmd = L"\"" + utf8_to_wide(exe) + L"\" -m \"" + safe_model
                      + L"\" -f \"" + safe_wav + L"\" -nt --no-prints";
    if (!s.voice_language.empty() && s.voice_language != "auto") {
        wcmd += L" -l " + utf8_to_wide(s.voice_language);
    }
    std::vector<wchar_t> buf(wcmd.begin(), wcmd.end());
    buf.push_back(L'\0');
    std::wstring work_dir = work_dir_p.wstring();

    PROCESS_INFORMATION pi{};
    BOOL ok = CreateProcessW(nullptr, buf.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr,
        work_dir.empty() ? nullptr : work_dir.c_str(), &si, &pi);
    CloseHandle(hWrite);
    if (hNul != INVALID_HANDLE_VALUE) CloseHandle(hNul);
    if (!ok) {
        CloseHandle(hRead);
        err_out = "Failed to launch whisper-cli.exe";
        return {};
    }

    std::string out;
    char rbuf[4096];
    ULONGLONG t0 = GetTickCount64();
    while (true) {
        DWORD avail = 0;
        if (PeekNamedPipe(hRead, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
            DWORD rd = 0;
            if (ReadFile(hRead, rbuf, std::min<DWORD>(avail, sizeof(rbuf)), &rd, nullptr) && rd > 0) {
                out.append(rbuf, rd);
                continue;
            }
        }
        if (WaitForSingleObject(pi.hProcess, 40) == WAIT_OBJECT_0) {
            DWORD rd = 0;
            while (PeekNamedPipe(hRead, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
                if (!ReadFile(hRead, rbuf, std::min<DWORD>(avail, sizeof(rbuf)), &rd, nullptr) || rd == 0) break;
                out.append(rbuf, rd);
            }
            break;
        }
        if (GetTickCount64() - t0 > 90000) {
            TerminateProcess(pi.hProcess, 1);
            err_out = "Transcription timed out.";
            break;
        }
    }
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(hRead);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);

    std::string clean = strip_whisper_timestamps(out);
    if (code != 0 && clean.empty()) {
        err_out = "whisper-cli failed (exit " + std::to_string(code) + ")";
        return {};
    }
    return clean;
}

inline std::string strip_markdown_for_speech(const std::string& md) {
    std::string s;
    s.reserve(md.size());
    size_t i = 0;
    while (i < md.size()) {
        if (md.compare(i, 3, "```") == 0) {
            size_t end = md.find("```", i + 3);
            s += " code block ";
            i = (end == std::string::npos) ? md.size() : (end + 3);
            continue;
        }
        if (md[i] == '[') {
            size_t cb = md.find("](", i + 1);
            if (cb != std::string::npos) {
                size_t cp = md.find(')', cb + 2);
                if (cp != std::string::npos) {
                    s += md.substr(i + 1, cb - (i + 1));
                    i = cp + 1;
                    continue;
                }
            }
        }
        char c = md[i++];
        if (c == '*' || c == '`' || c == '#' || c == '~' || c == '_') continue;
        s.push_back((c == '\n' || c == '\r' || c == '\t') ? ' ' : c);
    }
    std::string out;
    bool sp = false;
    for (char c : s) {
        if (c == ' ') {
            if (!sp && !out.empty()) out.push_back(' ');
            sp = true;
        } else {
            out.push_back(c);
            sp = false;
        }
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    if (out.size() > 2500) out = out.substr(0, 2500);
    return out;
}

// Offline Text-to-Speech player supporting built-in Windows SAPI5 (0 MB) and Piper Neural TTS
// All COM calls live strictly on the worker thread; stop() is lock-free and never blocks the UI thread.
class VoiceTtsPlayer {
    struct Shared {
        std::mutex id_mu;
        std::mutex worker_mu; // Locked ONLY on background TTS threads (never on UI thread!)
        std::string active_msg_id;
        std::atomic<bool> speaking{false};
        std::atomic<bool> piper_playing{false};
        std::atomic<bool> stop_flag{false};
        std::atomic<uint64_t> gen{0};
    };

public:
    VoiceTtsPlayer() : st_(std::make_shared<Shared>()) {}
    ~VoiceTtsPlayer() { stop(); }

    bool is_speaking() const { return st_->speaking.load(); }

    bool is_speaking_msg(const std::string& msg_id) {
        if (!st_->speaking.load()) return false;
        std::lock_guard<std::mutex> lk(st_->id_mu);
        return st_->active_msg_id == msg_id;
    }

    void stop() {
        st_->gen.fetch_add(1);
        st_->stop_flag.store(true);
        st_->speaking.store(false);
        {
            std::lock_guard<std::mutex> lk(st_->id_mu);
            st_->active_msg_id.clear();
        }
        if (st_->piper_playing.exchange(false)) {
            PlaySoundW(nullptr, nullptr, 0);
        }
    }

    void speak_async(
        const std::string& msg_id,
        const std::string& text,
        const AppPaths& paths,
        const Settings& s,
        std::function<void()> on_state_change) {

        stop();
        std::string clean = strip_markdown_for_speech(text);
        if (clean.empty()) return;

        auto st = st_;
        uint64_t my_gen = st->gen.fetch_add(1) + 1;
        st->stop_flag.store(false);
        st->speaking.store(true);
        {
            std::lock_guard<std::mutex> lk(st->id_mu);
            st->active_msg_id = msg_id;
        }
        if (on_state_change) on_state_change();

        std::string engine = s.voice_tts_engine;
        std::string piper_exe = (engine == "piper") ? find_piper_exe(paths, s) : "";
        std::string piper_model = s.voice_tts_model;
        if (engine == "piper" && piper_model.empty()) {
            auto pv = scan_installed_piper_voices(paths);
            if (!pv.empty()) piper_model = pv[0];
        }
        fs::path app_dir = paths.app_dir;
        fs::path tmp_wav = paths.voice_tmp_dir / L"tts_out.wav";
        fs::path model_path = paths.voice_tts_dir / utf8_to_wide(piper_model);

        std::thread([st, my_gen, clean, engine, piper_exe, app_dir, model_path, tmp_wav, on_state_change]() {
            auto cancelled = [&]() { return st->stop_flag.load() || st->gen.load() != my_gen; };
            std::lock_guard<std::mutex> wlk(st->worker_mu);
            if (cancelled()) return;

            bool used_piper = false;
            std::error_code ec;
            if (engine == "piper" && !piper_exe.empty() && fs::exists(model_path, ec)) {
                used_piper = run_piper_to_wav(piper_exe, app_dir, model_path, clean, tmp_wav, st, my_gen);
                if (used_piper && !cancelled()) {
                    st->piper_playing.store(true);
                    PlaySoundW(tmp_wav.c_str(), nullptr, SND_FILENAME | SND_SYNC);
                    st->piper_playing.store(false);
                }
            }
            if (!used_piper && !cancelled()) {
                HRESULT hr_co = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
                bool did_co = SUCCEEDED(hr_co);
                ISpVoice* voice = nullptr;
                if (SUCCEEDED(CoCreateInstance(CLSID_SpVoice, nullptr, CLSCTX_ALL, IID_ISpVoice, (void**)&voice)) && voice) {
                    if (!cancelled()) {
                        std::wstring wt = utf8_to_wide(clean);
                        if (SUCCEEDED(voice->Speak(wt.c_str(), SPF_ASYNC | SPF_PURGEBEFORESPEAK, nullptr))) {
                            while (!cancelled()) {
                                HRESULT wr = voice->WaitUntilDone(30);
                                if (wr == S_OK) break;
                            }
                            if (cancelled()) {
                                voice->Speak(nullptr, SPF_ASYNC | SPF_PURGEBEFORESPEAK, nullptr);
                                voice->WaitUntilDone(150);
                            }
                        }
                    }
                    voice->Release();
                }
                if (did_co) CoUninitialize();
            }
            if (st->gen.load() == my_gen) {
                st->speaking.store(false);
                {
                    std::lock_guard<std::mutex> lk(st->id_mu);
                    st->active_msg_id.clear();
                }
                if (on_state_change) on_state_change();
            }
        }).detach();
    }

private:
    std::shared_ptr<Shared> st_;

    static bool run_piper_to_wav(const std::string& exe, const fs::path& app_dir, const fs::path& model_path,
                                 const std::string& text, const fs::path& out_wav,
                                 const std::shared_ptr<Shared>& st, uint64_t my_gen) {
        std::error_code ec;
        fs::create_directories(out_wav.parent_path(), ec);
        SECURITY_ATTRIBUTES sa{};
        sa.nLength = sizeof(sa);
        sa.bInheritHandle = TRUE;
        HANDLE hInR = nullptr, hInW = nullptr;
        if (!CreatePipe(&hInR, &hInW, &sa, 0)) return false;
        SetHandleInformation(hInW, HANDLE_FLAG_INHERIT, 0);

        HANDLE hNul = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
        si.hStdInput = hInR;
        si.hStdOutput = (hNul != INVALID_HANDLE_VALUE) ? hNul : GetStdHandle(STD_OUTPUT_HANDLE);
        si.hStdError = (hNul != INVALID_HANDLE_VALUE) ? hNul : GetStdHandle(STD_ERROR_HANDLE);
        si.wShowWindow = SW_HIDE;

        std::wstring safe_model = to_ansi_safe_path_w(model_path, app_dir);
        std::wstring safe_wav   = to_ansi_safe_path_w(out_wav, app_dir);
        std::wstring wcmd = L"\"" + utf8_to_wide(exe) + L"\" --model \"" + safe_model
                          + L"\" --output_file \"" + safe_wav + L"\"";
        std::vector<wchar_t> buf(wcmd.begin(), wcmd.end());
        buf.push_back(L'\0');

        PROCESS_INFORMATION pi{};
        std::wstring work_dir = app_dir.wstring();
        BOOL ok = CreateProcessW(nullptr, buf.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr,
            work_dir.empty() ? nullptr : work_dir.c_str(), &si, &pi);
        CloseHandle(hInR);
        if (hNul != INVALID_HANDLE_VALUE) CloseHandle(hNul);
        if (!ok) {
            CloseHandle(hInW);
            return false;
        }
        DWORD written = 0;
        WriteFile(hInW, text.data(), (DWORD)text.size(), &written, nullptr);
        CloseHandle(hInW);

        ULONGLONG t0 = GetTickCount64();
        while (WaitForSingleObject(pi.hProcess, 40) == WAIT_TIMEOUT) {
            if (st->stop_flag.load() || st->gen.load() != my_gen || GetTickCount64() - t0 > 45000) {
                TerminateProcess(pi.hProcess, 1);
                break;
            }
        }
        DWORD code = 1;
        GetExitCodeProcess(pi.hProcess, &code);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        return (code == 0 && !st->stop_flag.load() && st->gen.load() == my_gen && fs::exists(out_wav, ec));
    }
};

} // namespace hc
