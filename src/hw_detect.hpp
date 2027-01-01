#pragma once
#define NOMINMAX
#include <windows.h>
#include <dxgi.h>
#include <psapi.h>
#include <intrin.h>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <string>

namespace hc {

inline std::string wide_to_utf8(const std::wstring& w) {
    if (w.empty()) return {};
    int sz = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(sz, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), sz, nullptr, nullptr);
    return s;
}

inline std::wstring utf8_to_wide(const std::string& s) {
    if (s.empty()) return {};
    int sz = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(sz, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), sz);
    return w;
}

struct HardwareProfile {
    std::string gpu_name = "CPU Only";
    std::string gpu_vendor = "Unknown"; // AMD | NVIDIA | Intel | CPU
    uint64_t vram_mb = 0;
    uint64_t ram_total_mb = 0;
    uint64_t ram_avail_mb = 0;
    int cpu_cores = 4;
    bool has_avx2 = false;
    bool is_amd_polaris = false; // RX 460/470/480/550/560/570/580/590
    bool is_low_ram = false;     // <= 10 GB system RAM
    int recommended_threads = 2;
    int recommended_cram_mb = 256;
    std::string recommended_backend = "Vulkan";

    std::string summary() const {
        char buf[256];
        std::snprintf(buf, sizeof(buf), "%s (%llu MB VRAM) | %llu MB RAM | %d CPU threads%s",
            gpu_name.c_str(), (unsigned long long)vram_mb,
            (unsigned long long)ram_total_mb, cpu_cores,
            is_amd_polaris ? " [Polaris Turbo Profile]" : "");
        return buf;
    }

    // Returns: 0 = Fast Fit, 1 = Tight Fit, 2 = Slow/Too Big
    int classify_model_fit(double file_size_mb) const {
        if (vram_mb < 1500) {
            return (file_size_mb <= ram_avail_mb * 0.65) ? 1 : 2;
        }
        double usable_vram = (double)vram_mb * 0.88; // OS reserves ~10-12%
        if (file_size_mb + 1200.0 <= usable_vram) return 0; // Fast Fit (plenty of ctx headroom)
        if (file_size_mb + 450.0 <= usable_vram) return 1;  // Tight Fit (use 4K ctx)
        return 2;                                           // Too big for full VRAM offload
    }

    int recommended_ctx_for_model(double file_size_mb) const {
        if (vram_mb < 1500) return 4096;
        double headroom = (double)vram_mb * 0.88 - file_size_mb;
        if (headroom >= 3000.0) return 8192;
        if (headroom >= 1400.0) return 4096;
        return 2048;
    }
};

inline HardwareProfile detect_hardware() {
    HardwareProfile hw;

    SYSTEM_INFO si{};
    GetSystemInfo(&si);
    hw.cpu_cores = std::max(1, (int)si.dwNumberOfProcessors);

    int regs[4] = {};
    __cpuid(regs, 0);
    if (regs[0] >= 7) {
        int r7[4] = {};
        __cpuidex(r7, 7, 0);
        hw.has_avx2 = (r7[1] & (1 << 5)) != 0;
    }

    MEMORYSTATUSEX ms{};
    ms.dwLength = sizeof(ms);
    if (GlobalMemoryStatusEx(&ms)) {
        hw.ram_total_mb = ms.ullTotalPhys / (1024ULL * 1024ULL);
        hw.ram_avail_mb = ms.ullAvailPhys / (1024ULL * 1024ULL);
        hw.is_low_ram = (hw.ram_total_mb <= 10240ULL);
    }

    // Enumerate DXGI adapters to pick the highest-VRAM discrete GPU (0% GPU usage, query only)
    IDXGIFactory1* factory = nullptr;
    if (SUCCEEDED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void**)&factory)) && factory) {
        UINT idx = 0;
        IDXGIAdapter1* adapter = nullptr;
        uint64_t best_vram = 0;
        while (factory->EnumAdapters1(idx++, &adapter) != DXGI_ERROR_NOT_FOUND) {
            DXGI_ADAPTER_DESC1 desc{};
            if (SUCCEEDED(adapter->GetDesc1(&desc))) {
                if (!(desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) {
                    uint64_t mb = desc.DedicatedVideoMemory / (1024ULL * 1024ULL);
                    if (mb > best_vram || best_vram == 0) {
                        best_vram = mb;
                        hw.vram_mb = mb;
                        hw.gpu_name = wide_to_utf8(desc.Description);
                        if (desc.VendorId == 0x1002) hw.gpu_vendor = "AMD";
                        else if (desc.VendorId == 0x10DE) hw.gpu_vendor = "NVIDIA";
                        else if (desc.VendorId == 0x8086) hw.gpu_vendor = "Intel";
                        else hw.gpu_vendor = "Other";
                    }
                }
            }
            adapter->Release();
        }
        factory->Release();
    }

    // Detect AMD Polaris (GCN 4.0: RX 460/470/480/550/560/570/580/590) for verified Vulkan turbo flags
    std::string upper = hw.gpu_name;
    std::transform(upper.begin(), upper.end(), upper.begin(), [](unsigned char c) { return (char)std::toupper(c); });
    if (hw.gpu_vendor == "AMD") {
        if (upper.find("RX 460") != std::string::npos || upper.find("RX 470") != std::string::npos ||
            upper.find("RX 480") != std::string::npos || upper.find("RX 550") != std::string::npos ||
            upper.find("RX 560") != std::string::npos || upper.find("RX 570") != std::string::npos ||
            upper.find("RX 580") != std::string::npos || upper.find("RX 590") != std::string::npos ||
            upper.find("POLARIS") != std::string::npos) {
            hw.is_amd_polaris = true;
        }
    }

    if (hw.vram_mb >= 2000) {
        hw.recommended_backend = "Vulkan";
        hw.recommended_threads = std::min(2, hw.cpu_cores); // Avoid starving GPU driver thread
    } else {
        hw.recommended_backend = "CPU";
        hw.recommended_threads = std::max(1, hw.cpu_cores - 1);
    }

    hw.recommended_cram_mb = hw.is_low_ram ? 256 : 1024;
    return hw;
}

inline double get_app_ram_mb() {
    PROCESS_MEMORY_COUNTERS pmc{};
    pmc.cb = sizeof(pmc);
    if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, pmc.cb)) {
        return (double)pmc.WorkingSetSize / (1024.0 * 1024.0);
    }
    return 0.0;
}

inline std::filesystem::path get_exe_dir() {
    wchar_t buf[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, buf, MAX_PATH);
    return std::filesystem::path(buf).parent_path();
}

} // namespace hc
