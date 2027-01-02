#pragma once
#define NOMINMAX
#include <windows.h>
#include <winhttp.h>
#include <netlistmgr.h>

#include "hw_detect.hpp"
#include "json.hpp"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace hc {

inline std::atomic<bool> g_force_offline_mode{false};

inline std::atomic<ULONGLONG>& offline_cache_ts() {
    static std::atomic<ULONGLONG> ts{0};
    return ts;
}

inline std::atomic<bool>& offline_cache_online() {
    static std::atomic<bool> online{true};
    return online;
}

inline void refresh_offline_status_now() {
    offline_cache_ts().store(0);
}

inline bool check_os_internet_connected() {
    ULONGLONG now = GetTickCount64();
    ULONGLONG last = offline_cache_ts().load();
    if (last != 0 && (now - last) < 3000) {
        return offline_cache_online().load();
    }
    bool connected = true;
    bool did_coinit = false;
    INetworkListManager* nlm = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_NetworkListManager, nullptr, CLSCTX_ALL, IID_INetworkListManager, (void**)&nlm);
    if (hr == CO_E_NOTINITIALIZED) {
        if (SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) {
            did_coinit = true;
            hr = CoCreateInstance(CLSID_NetworkListManager, nullptr, CLSCTX_ALL, IID_INetworkListManager, (void**)&nlm);
        }
    }
    if (SUCCEEDED(hr) && nlm) {
        VARIANT_BOOL vb = VARIANT_TRUE;
        if (SUCCEEDED(nlm->get_IsConnectedToInternet(&vb))) {
            connected = (vb == VARIANT_TRUE);
        }
        nlm->Release();
    }
    if (did_coinit) CoUninitialize();
    offline_cache_online().store(connected);
    offline_cache_ts().store(now);
    return connected;
}

inline bool is_offline_effective() {
    return g_force_offline_mode.load() || !check_os_internet_connected();
}

struct HttpResponse {
    int status = 0;
    std::string body;
    std::string error;
};

struct ParsedUrl {
    bool https = false;
    std::wstring host;
    INTERNET_PORT port = 80;
    std::wstring path;
    bool is_local = false;
};

inline bool parse_url(const std::string& url, ParsedUrl& out) {
    std::wstring w = utf8_to_wide(url);
    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t host[256] = {};
    wchar_t path[2048] = {};
    uc.lpszHostName = host;
    uc.dwHostNameLength = 256;
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = 2048;
    if (!WinHttpCrackUrl(w.c_str(), (DWORD)w.size(), 0, &uc)) return false;
    out.https = (uc.nScheme == INTERNET_SCHEME_HTTPS);
    out.host = host;
    out.port = uc.nPort;
    out.path = path[0] ? path : L"/";
    out.is_local = (out.host == L"127.0.0.1" || out.host == L"localhost" || out.host == L"::1" || out.host == L"[::1]");
    return true;
}

inline HttpResponse http_request(
    const std::string& method,
    const std::string& url,
    const std::string& body = "",
    int timeout_ms = 8000,
    const std::string& extra_headers = "") {

    HttpResponse res;
    ParsedUrl pu;
    if (!parse_url(url, pu)) { res.error = "Invalid URL"; return res; }
    if (!pu.is_local && is_offline_effective()) {
        res.error = "Offline (no internet connection)";
        return res;
    }

    DWORD access = pu.is_local ? WINHTTP_ACCESS_TYPE_NO_PROXY : WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY;
    HINTERNET hSession = WinHttpOpen(L"HyperChat/1.0 (https://localhost/hyperchat; desktop-client)", access, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSession) { res.error = "WinHttpOpen failed"; return res; }

    DWORD redir = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
    WinHttpSetOption(hSession, WINHTTP_OPTION_REDIRECT_POLICY, &redir, sizeof(redir));
    WinHttpSetTimeouts(hSession, timeout_ms, timeout_ms, timeout_ms, timeout_ms);
    HINTERNET hConnect = WinHttpConnect(hSession, pu.host.c_str(), pu.port, 0);
    if (!hConnect) { WinHttpCloseHandle(hSession); res.error = "Connect failed"; return res; }

    std::wstring wmethod = utf8_to_wide(method);
    DWORD flags = pu.https ? WINHTTP_FLAG_SECURE : 0;
    HINTERNET hReq = WinHttpOpenRequest(hConnect, wmethod.c_str(), pu.path.c_str(), nullptr,
        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
    if (!hReq) { WinHttpCloseHandle(hConnect); WinHttpCloseHandle(hSession); res.error = "OpenRequest failed"; return res; }

    std::wstring hdr_str = body.empty()
        ? L"Accept: */*\r\nAccept-Language: en-US,en;q=0.9\r\n"
        : L"Content-Type: application/json\r\nAccept: application/json, text/event-stream\r\n";
    if (!extra_headers.empty()) {
        hdr_str += utf8_to_wide(extra_headers);
        if (hdr_str.size() < 2 || hdr_str.substr(hdr_str.size() - 2) != L"\r\n") hdr_str += L"\r\n";
    }
    BOOL sent = WinHttpSendRequest(hReq, hdr_str.c_str(), (DWORD)-1L,
        body.empty() ? WINHTTP_NO_REQUEST_DATA : (LPVOID)body.data(),
        (DWORD)body.size(), (DWORD)body.size(), 0);

    if (sent && WinHttpReceiveResponse(hReq, nullptr)) {
        DWORD status = 0, sz = sizeof(status);
        WinHttpQueryHeaders(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX, &status, &sz, WINHTTP_NO_HEADER_INDEX);
        res.status = (int)status;

        char buf[16384];
        DWORD avail = 0;
        while (WinHttpQueryDataAvailable(hReq, &avail) && avail > 0) {
            DWORD to_read = (avail < sizeof(buf)) ? avail : (DWORD)sizeof(buf);
            DWORD read = 0;
            if (!WinHttpReadData(hReq, buf, to_read, &read) || read == 0) break;
            res.body.append(buf, read);
        }
    } else {
        res.error = "HTTP request failed (" + std::to_string(GetLastError()) + ")";
    }

    WinHttpCloseHandle(hReq);
    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);
    return res;
}

struct StreamChunk {
    std::string reasoning_delta;
    std::string content_delta;
    std::string finish_reason;
    Json tool_calls_delta;
    Json timings;
    Json usage;
    bool done = false;
    std::string error;
};

struct ActiveStreamEntry {
    const std::atomic<bool>* cancel_key = nullptr;
    std::shared_ptr<std::atomic<HINTERNET>> handle;
};
inline std::mutex& active_streams_mutex() {
    static std::mutex m;
    return m;
}
inline std::vector<ActiveStreamEntry>& active_stream_handles() {
    static std::vector<ActiveStreamEntry> v;
    return v;
}
inline void abort_streams_for(const std::atomic<bool>& cancel_flag) {
    std::vector<std::shared_ptr<std::atomic<HINTERNET>>> snap;
    {
        std::lock_guard<std::mutex> lk(active_streams_mutex());
        for (const auto& e : active_stream_handles()) {
            if (e.cancel_key == &cancel_flag) snap.push_back(e.handle);
        }
    }
    for (auto& slot : snap) {
        HINTERNET h = slot->exchange(nullptr);
        if (h) WinHttpCloseHandle(h);
    }
}
inline void abort_all_active_streams() {
    std::vector<std::shared_ptr<std::atomic<HINTERNET>>> snap;
    {
        std::lock_guard<std::mutex> lk(active_streams_mutex());
        for (const auto& e : active_stream_handles()) snap.push_back(e.handle);
    }
    for (auto& slot : snap) {
        HINTERNET h = slot->exchange(nullptr);
        if (h) WinHttpCloseHandle(h);
    }
}

inline bool http_stream_sse(
    const std::string& url,
    const std::string& json_body,
    std::atomic<bool>& cancel_flag,
    const std::function<void(const StreamChunk&)>& on_chunk,
    int recv_timeout_ms = 300000) {

    if (cancel_flag.load()) return false;
    ParsedUrl pu;
    if (!parse_url(url, pu)) {
        StreamChunk c; c.error = "Invalid URL"; on_chunk(c); return false;
    }
    if (!pu.is_local && is_offline_effective()) {
        StreamChunk c; c.error = "Offline (no internet connection)"; on_chunk(c); return false;
    }

    DWORD access = pu.is_local ? WINHTTP_ACCESS_TYPE_NO_PROXY : WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY;
    HINTERNET hSession = WinHttpOpen(L"HyperChat/1.0", access, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSession) { StreamChunk c; c.error = "WinHttpOpen failed"; on_chunk(c); return false; }

    WinHttpSetTimeouts(hSession, 10000, 10000, 30000, recv_timeout_ms);
    HINTERNET hConnect = WinHttpConnect(hSession, pu.host.c_str(), pu.port, 0);
    if (!hConnect) { WinHttpCloseHandle(hSession); StreamChunk c; c.error = "Cannot connect to llama-server"; on_chunk(c); return false; }

    DWORD flags = pu.https ? WINHTTP_FLAG_SECURE : 0;
    HINTERNET hReq = WinHttpOpenRequest(hConnect, L"POST", pu.path.c_str(), nullptr,
        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
    if (!hReq) { WinHttpCloseHandle(hConnect); WinHttpCloseHandle(hSession); StreamChunk c; c.error = "OpenRequest failed"; on_chunk(c); return false; }

    bool ok = false;
    auto req_slot = std::make_shared<std::atomic<HINTERNET>>(hReq);
    {
        std::lock_guard<std::mutex> lk(active_streams_mutex());
        active_stream_handles().push_back({&cancel_flag, req_slot});
    }
    if (!cancel_flag.load()) {
        const wchar_t* hdrs = L"Content-Type: application/json\r\nAccept: text/event-stream\r\n";
        BOOL sent = WinHttpSendRequest(hReq, hdrs, (DWORD)-1L,
            (LPVOID)json_body.data(), (DWORD)json_body.size(), (DWORD)json_body.size(), 0);

        if (!cancel_flag.load() && sent && WinHttpReceiveResponse(hReq, nullptr)) {
            DWORD status = 0, sz = sizeof(status);
            WinHttpQueryHeaders(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                WINHTTP_HEADER_NAME_BY_INDEX, &status, &sz, WINHTTP_NO_HEADER_INDEX);

            if (status != 200) {
                std::string err_body;
                char b[4096];
                DWORD r = 0;
                while (!cancel_flag.load() && WinHttpReadData(hReq, b, sizeof(b), &r) && r > 0) err_body.append(b, r);
                if (!cancel_flag.load()) {
                    StreamChunk c;
                    c.error = "HTTP " + std::to_string(status) + ": " + err_body.substr(0, 300);
                    on_chunk(c);
                }
            } else {
                ok = true;
                std::string line_buf;
                char buf[8192];
                DWORD read = 0;
                while (!cancel_flag.load() && WinHttpReadData(hReq, buf, sizeof(buf), &read) && read > 0) {
                    line_buf.append(buf, read);
                    size_t nl;
                    while ((nl = line_buf.find('\n')) != std::string::npos) {
                        std::string line = line_buf.substr(0, nl);
                        line_buf.erase(0, nl + 1);
                        if (!line.empty() && line.back() == '\r') line.pop_back();
                        if (line.rfind("data:", 0) != 0) continue;
                        std::string data = line.substr(5);
                        while (!data.empty() && data.front() == ' ') data.erase(data.begin());
                        if (data == "[DONE]") {
                            StreamChunk dc; dc.done = true; on_chunk(dc);
                            goto cleanup;
                        }
                        Json j;
                        if (!Json::parse(data, j) || !j.is_object()) continue;
                        StreamChunk sc;
                        if (j.contains("timings")) sc.timings = j.at("timings");
                        if (j.contains("usage")) sc.usage = j.at("usage");
                        const auto& choices = j.at("choices");
                        if (choices.is_array() && !choices.aval.empty()) {
                            sc.finish_reason = choices.aval[0].at("finish_reason").as_str();
                            const auto& delta = choices.aval[0].at("delta");
                            if (delta.is_object()) {
                                sc.reasoning_delta = delta.at("reasoning_content").as_str();
                                sc.content_delta = delta.at("content").as_str();
                                if (delta.contains("tool_calls")) sc.tool_calls_delta = delta.at("tool_calls");
                            }
                        }
                        on_chunk(sc);
                    }
                }
                StreamChunk dc; dc.done = true; on_chunk(dc);
            }
        } else if (!cancel_flag.load()) {
            StreamChunk c;
            c.error = "Stream request failed (is llama-server running?)";
            on_chunk(c);
        }
    }

cleanup:
    {
        std::lock_guard<std::mutex> lk(active_streams_mutex());
        auto& v = active_stream_handles();
        v.erase(std::remove_if(v.begin(), v.end(), [&](const ActiveStreamEntry& e) {
            return e.handle == req_slot;
        }), v.end());
    }
    if (HINTERNET h = req_slot->exchange(nullptr)) WinHttpCloseHandle(h);
    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);
    return ok && !cancel_flag.load();
}

inline bool http_download_file(
    const std::string& url,
    const std::filesystem::path& dest,
    std::atomic<bool>& cancel_flag,
    const std::function<void(uint64_t downloaded, uint64_t total, double mbps)>& on_progress,
    std::string& error_out) {

    ParsedUrl pu;
    if (!parse_url(url, pu)) { error_out = "Invalid download URL"; return false; }
    if (!pu.is_local && is_offline_effective()) { error_out = "Offline (no internet connection)"; return false; }

    HINTERNET hSession = WinHttpOpen(L"HyperChat/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSession) { error_out = "WinHttpOpen failed"; return false; }

    // Enable redirects automatically (Hugging Face redirects to CDN)
    DWORD redir = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
    WinHttpSetOption(hSession, WINHTTP_OPTION_REDIRECT_POLICY, &redir, sizeof(redir));
    WinHttpSetTimeouts(hSession, 15000, 15000, 30000, 60000);

    HINTERNET hConnect = WinHttpConnect(hSession, pu.host.c_str(), pu.port, 0);
    if (!hConnect) { WinHttpCloseHandle(hSession); error_out = "Connect failed"; return false; }

    DWORD flags = pu.https ? WINHTTP_FLAG_SECURE : 0;
    HINTERNET hReq = WinHttpOpenRequest(hConnect, L"GET", pu.path.c_str(), nullptr,
        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
    if (!hReq) { WinHttpCloseHandle(hConnect); WinHttpCloseHandle(hSession); error_out = "OpenRequest failed"; return false; }

    bool success = false;
    std::filesystem::path tmp = dest;
    tmp += L".part";

    if (WinHttpSendRequest(hReq, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
        WinHttpReceiveResponse(hReq, nullptr)) {

        DWORD status = 0, sz = sizeof(status);
        WinHttpQueryHeaders(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX, &status, &sz, WINHTTP_NO_HEADER_INDEX);

        if (status != 200) {
            error_out = "Download HTTP status " + std::to_string(status);
        } else {
            wchar_t cl_buf[64] = {};
            DWORD cl_sz = sizeof(cl_buf);
            uint64_t total_bytes = 0;
            if (WinHttpQueryHeaders(hReq, WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX, cl_buf, &cl_sz, WINHTTP_NO_HEADER_INDEX)) {
                total_bytes = _wcstoui64(cl_buf, nullptr, 10);
            }

            std::error_code ec;
            std::filesystem::create_directories(dest.parent_path(), ec);
            std::ofstream ofs(tmp, std::ios::binary | std::ios::trunc);
            if (!ofs) {
                error_out = "Cannot open destination file for writing";
            } else {
                std::vector<char> buf(131072); // 128 KB chunks
                uint64_t downloaded = 0;
                ULONGLONG t0 = GetTickCount64();
                ULONGLONG last_cb = 0;
                DWORD read = 0;
                while (!cancel_flag.load() && WinHttpReadData(hReq, buf.data(), (DWORD)buf.size(), &read) && read > 0) {
                    ofs.write(buf.data(), (std::streamsize)read);
                    downloaded += read;
                    ULONGLONG now = GetTickCount64();
                    if (now - last_cb >= 120) {
                        last_cb = now;
                        double secs = std::max(0.05, (now - t0) / 1000.0);
                        double mbps = ((double)downloaded / (1024.0 * 1024.0)) / secs;
                        if (on_progress) on_progress(downloaded, total_bytes, mbps);
                    }
                }
                ofs.close();
                if (cancel_flag.load()) {
                    std::filesystem::remove(tmp, ec);
                    error_out = "Cancelled";
                } else if (total_bytes > 0 && downloaded < total_bytes) {
                    std::filesystem::remove(tmp, ec);
                    error_out = "Incomplete download";
                } else {
                    std::filesystem::remove(dest, ec);
                    std::filesystem::rename(tmp, dest, ec);
                    if (ec) error_out = "Failed to finalize model file";
                    else {
                        double secs = std::max(0.05, (GetTickCount64() - t0) / 1000.0);
                        if (on_progress) on_progress(downloaded, total_bytes, ((double)downloaded / (1024.0 * 1024.0)) / secs);
                        success = true;
                    }
                }
            }
        }
    } else {
        error_out = "Network error (" + std::to_string(GetLastError()) + ")";
    }

    WinHttpCloseHandle(hReq);
    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);
    return success;
}

} // namespace hc
