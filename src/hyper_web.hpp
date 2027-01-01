#pragma once
#define NOMINMAX
#include <windows.h>
#include <objbase.h>
#include <shellapi.h>

#include "storage.hpp"
#include "ui_theme.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <sstream>
#include <string>
#include <vector>

namespace hc {

namespace fs = std::filesystem;

// Global counter of currently open Hyper Web windows (0 when idle -> zero RAM/CPU/GPU/processes!)
inline std::atomic<int>& hyper_web_open_count() {
    static std::atomic<int> count{0};
    return count;
}

// === Zero-dependency WebView2 COM vtable declarations (NO WebView2.h or WebView2Loader.dll needed) ===
struct IHCWebView2;
struct IHCWebView2Ctrl;
struct IHCWebView2Env;
struct IHCWebView2SourceChangedHandler;
struct IHCWebView2TitleChangedHandler;

struct EventRegistrationTokenHC { int64_t value = 0; };

static constexpr IID IID_HCUknown{0x00000000, 0x0000, 0x0000, {0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
static constexpr IID IID_HCEnvCompleted{0x4E8A3389, 0xC9D8, 0x4BD2, {0xB6, 0xB5, 0x12, 0x4F, 0xEE, 0x6C, 0xC1, 0x4D}};
static constexpr IID IID_HCCtrlCompleted{0x6C4819F3, 0xC9B7, 0x4260, {0x81, 0x27, 0xC9, 0xF5, 0xBD, 0xE7, 0xF6, 0x8C}};
static constexpr IID IID_HCSourceChanged{0x3C067F9F, 0x5388, 0x4772, {0x8B, 0x48, 0x79, 0xF7, 0xEF, 0x1A, 0xB3, 0x7C}};
static constexpr IID IID_HCTitleChanged{0xF5F2B923, 0x953E, 0x4042, {0x9F, 0x95, 0xF3, 0xA1, 0x18, 0xE1, 0xAF, 0xD4}};

struct IHCWebView2EnvCompletedHandler : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE Invoke(HRESULT result, IHCWebView2Env* env) = 0;
};

struct IHCWebView2CtrlCompletedHandler : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE Invoke(HRESULT result, IHCWebView2Ctrl* controller) = 0;
};

struct IHCWebView2SourceChangedHandler : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE Invoke(IHCWebView2* sender, IUnknown* args) = 0;
};

struct IHCWebView2TitleChangedHandler : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE Invoke(IHCWebView2* sender, IUnknown* args) = 0;
};

struct IHCWebView2Env : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE CreateCoreWebView2Controller(HWND parentWindow, IHCWebView2CtrlCompletedHandler* handler) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateWebResourceResponse(IUnknown* content, int statusCode, LPCWSTR reasonPhrase, LPCWSTR headers, IUnknown** response) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_BrowserVersionString(LPWSTR* versionInfo) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_NewBrowserVersionAvailable(IUnknown* handler, EventRegistrationTokenHC* token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_NewBrowserVersionAvailable(EventRegistrationTokenHC token) = 0;
};

struct IHCWebView2Ctrl : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE get_IsVisible(BOOL* isVisible) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_IsVisible(BOOL isVisible) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Bounds(RECT* bounds) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_Bounds(RECT bounds) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_ZoomFactor(double* zoomFactor) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_ZoomFactor(double zoomFactor) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_ZoomFactorChanged(IUnknown* handler, EventRegistrationTokenHC* token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_ZoomFactorChanged(EventRegistrationTokenHC token) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetBoundsAndZoomFactor(RECT bounds, double zoomFactor) = 0;
    virtual HRESULT STDMETHODCALLTYPE MoveFocus(int reason) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_MoveFocusRequested(IUnknown* handler, EventRegistrationTokenHC* token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_MoveFocusRequested(EventRegistrationTokenHC token) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_GotFocus(IUnknown* handler, EventRegistrationTokenHC* token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_GotFocus(EventRegistrationTokenHC token) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_LostFocus(IUnknown* handler, EventRegistrationTokenHC* token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_LostFocus(EventRegistrationTokenHC token) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_AcceleratorKeyPressed(IUnknown* handler, EventRegistrationTokenHC* token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_AcceleratorKeyPressed(EventRegistrationTokenHC token) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_ParentWindow(HWND* parentWindow) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_ParentWindow(HWND parentWindow) = 0;
    virtual HRESULT STDMETHODCALLTYPE NotifyParentWindowPositionChanged() = 0;
    virtual HRESULT STDMETHODCALLTYPE Close() = 0;
    virtual HRESULT STDMETHODCALLTYPE get_CoreWebView2(IHCWebView2** coreWebView2) = 0;
};

struct IHCWebView2 : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE get_Settings(IUnknown** settings) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Source(LPWSTR* uri) = 0;
    virtual HRESULT STDMETHODCALLTYPE Navigate(LPCWSTR uri) = 0;
    virtual HRESULT STDMETHODCALLTYPE NavigateToString(LPCWSTR htmlContent) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_NavigationStarting(IUnknown* handler, EventRegistrationTokenHC* token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_NavigationStarting(EventRegistrationTokenHC token) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_ContentLoading(IUnknown* handler, EventRegistrationTokenHC* token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_ContentLoading(EventRegistrationTokenHC token) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_SourceChanged(IHCWebView2SourceChangedHandler* handler, EventRegistrationTokenHC* token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_SourceChanged(EventRegistrationTokenHC token) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_HistoryChanged(IUnknown* handler, EventRegistrationTokenHC* token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_HistoryChanged(EventRegistrationTokenHC token) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_NavigationCompleted(IUnknown* handler, EventRegistrationTokenHC* token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_NavigationCompleted(EventRegistrationTokenHC token) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_FrameNavigationStarting(IUnknown* handler, EventRegistrationTokenHC* token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_FrameNavigationStarting(EventRegistrationTokenHC token) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_FrameNavigationCompleted(IUnknown* handler, EventRegistrationTokenHC* token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_FrameNavigationCompleted(EventRegistrationTokenHC token) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_ScriptDialogOpening(IUnknown* handler, EventRegistrationTokenHC* token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_ScriptDialogOpening(EventRegistrationTokenHC token) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_PermissionRequested(IUnknown* handler, EventRegistrationTokenHC* token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_PermissionRequested(EventRegistrationTokenHC token) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_ProcessFailed(IUnknown* handler, EventRegistrationTokenHC* token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_ProcessFailed(EventRegistrationTokenHC token) = 0;
    virtual HRESULT STDMETHODCALLTYPE AddScriptToExecuteOnDocumentCreated(LPCWSTR javaScript, IUnknown* handler) = 0;
    virtual HRESULT STDMETHODCALLTYPE RemoveScriptToExecuteOnDocumentCreated(LPCWSTR id) = 0;
    virtual HRESULT STDMETHODCALLTYPE ExecuteScript(LPCWSTR javaScript, IUnknown* handler) = 0;
    virtual HRESULT STDMETHODCALLTYPE CapturePreview(int imageFormat, IUnknown* imageStream, IUnknown* handler) = 0;
    virtual HRESULT STDMETHODCALLTYPE Reload() = 0;
    virtual HRESULT STDMETHODCALLTYPE PostWebMessageAsJson(LPCWSTR webMessageAsJson) = 0;
    virtual HRESULT STDMETHODCALLTYPE PostWebMessageAsString(LPCWSTR webMessageAsString) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_WebMessageReceived(IUnknown* handler, EventRegistrationTokenHC* token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_WebMessageReceived(EventRegistrationTokenHC token) = 0;
    virtual HRESULT STDMETHODCALLTYPE CallDevToolsProtocolMethod(LPCWSTR methodName, LPCWSTR parametersAsJson, IUnknown* handler) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_BrowserProcessId(UINT32* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_CanGoBack(BOOL* canGoBack) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_CanGoForward(BOOL* canGoForward) = 0;
    virtual HRESULT STDMETHODCALLTYPE GoBack() = 0;
    virtual HRESULT STDMETHODCALLTYPE GoForward() = 0;
    virtual HRESULT STDMETHODCALLTYPE GetDevToolsProtocolEventReceiver(LPCWSTR eventName, IUnknown** receiver) = 0;
    virtual HRESULT STDMETHODCALLTYPE Stop() = 0;
    virtual HRESULT STDMETHODCALLTYPE add_NewWindowRequested(IUnknown* handler, EventRegistrationTokenHC* token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_NewWindowRequested(EventRegistrationTokenHC token) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_DocumentTitleChanged(IHCWebView2TitleChangedHandler* handler, EventRegistrationTokenHC* token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_DocumentTitleChanged(EventRegistrationTokenHC token) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_DocumentTitle(LPWSTR* title) = 0;
    virtual HRESULT STDMETHODCALLTYPE AddHostObjectToScript(LPCWSTR name, VARIANT* object) = 0;
    virtual HRESULT STDMETHODCALLTYPE RemoveHostObjectFromScript(LPCWSTR name) = 0;
    virtual HRESULT STDMETHODCALLTYPE OpenDevToolsWindow() = 0;
};

// Minimal refcounted COM handler template
template <typename Interface, const IID* HandlerIID, typename Fn>
struct HCComHandler : public Interface {
    std::atomic<ULONG> refs{1};
    Fn fn;
    explicit HCComHandler(Fn f) : fn(std::move(f)) {}
    virtual ~HCComHandler() = default;

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (IsEqualIID(riid, IID_HCUknown) || IsEqualIID(riid, *HandlerIID)) {
            *ppv = static_cast<Interface*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG r = --refs;
        if (r == 0) delete this;
        return r;
    }
};

struct HCEnvHandler final : public HCComHandler<IHCWebView2EnvCompletedHandler, &IID_HCEnvCompleted, std::function<void(HRESULT, IHCWebView2Env*)>> {
    using HCComHandler::HCComHandler;
    HRESULT STDMETHODCALLTYPE Invoke(HRESULT res, IHCWebView2Env* env) override {
        fn(res, env);
        return S_OK;
    }
};

struct HCCtrlHandler final : public HCComHandler<IHCWebView2CtrlCompletedHandler, &IID_HCCtrlCompleted, std::function<void(HRESULT, IHCWebView2Ctrl*)>> {
    using HCComHandler::HCComHandler;
    HRESULT STDMETHODCALLTYPE Invoke(HRESULT res, IHCWebView2Ctrl* ctrl) override {
        fn(res, ctrl);
        return S_OK;
    }
};

struct HCSourceHandler final : public HCComHandler<IHCWebView2SourceChangedHandler, &IID_HCSourceChanged, std::function<void(IHCWebView2*)>> {
    using HCComHandler::HCComHandler;
    HRESULT STDMETHODCALLTYPE Invoke(IHCWebView2* sender, IUnknown*) override {
        fn(sender);
        return S_OK;
    }
};

struct HCTitleHandler final : public HCComHandler<IHCWebView2TitleChangedHandler, &IID_HCTitleChanged, std::function<void(IHCWebView2*)>> {
    using HCComHandler::HCComHandler;
    HRESULT STDMETHODCALLTYPE Invoke(IHCWebView2* sender, IUnknown*) override {
        fn(sender);
        return S_OK;
    }
};

// === On-demand WebView2 DLL discovery & lazy lifecycle (NEVER loads at app startup!) ===
inline std::vector<int> parse_wv_version(const std::wstring& s) {
    std::vector<int> v;
    int cur = 0;
    bool has = false;
    for (wchar_t c : s) {
        if (c >= L'0' && c <= L'9') {
            cur = cur * 10 + (c - L'0');
            has = true;
        } else if (c == L'.') {
            v.push_back(has ? cur : 0);
            cur = 0;
            has = false;
        }
    }
    if (has) v.push_back(cur);
    return v;
}

inline std::wstring find_embedded_webview_dll() {
    static const wchar_t* kSubKey = L"SOFTWARE\\Microsoft\\EdgeUpdate\\ClientState\\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}";
    for (HKEY root : {HKEY_LOCAL_MACHINE, HKEY_CURRENT_USER}) {
        HKEY hk = nullptr;
        if (RegOpenKeyExW(root, kSubKey, 0, KEY_READ | KEY_WOW64_32KEY, &hk) == ERROR_SUCCESS) {
            wchar_t buf[1024] = {};
            DWORD sz = sizeof(buf);
            DWORD type = 0;
            if (RegQueryValueExW(hk, L"EBWebView", nullptr, &type, reinterpret_cast<LPBYTE>(buf), &sz) == ERROR_SUCCESS &&
                (type == REG_SZ || type == REG_EXPAND_SZ) && buf[0] != L'\0') {
                RegCloseKey(hk);
                std::wstring candidate = std::wstring(buf);
                if (candidate.back() != L'\\' && candidate.back() != L'/') candidate += L'\\';
                candidate += L"EBWebView\\x64\\EmbeddedBrowserWebView.dll";
                if (fs::exists(candidate)) return candidate;
            } else {
                RegCloseKey(hk);
            }
        }
    }

    // Fallback scan of EdgeWebView Application folder (pick highest version)
    std::error_code ec;
    fs::path base(L"C:\\Program Files (x86)\\Microsoft\\EdgeWebView\\Application");
    if (fs::exists(base, ec)) {
        std::vector<int> best_ver;
        std::wstring best_path;
        for (const auto& ent : fs::directory_iterator(base, ec)) {
            if (!ent.is_directory()) continue;
            fs::path dll = ent.path() / L"EBWebView" / L"x64" / L"EmbeddedBrowserWebView.dll";
            if (!fs::exists(dll, ec)) continue;
            auto ver = parse_wv_version(ent.path().filename().wstring());
            if (best_path.empty() || ver > best_ver) {
                best_ver = std::move(ver);
                best_path = dll.wstring();
            }
        }
        if (!best_path.empty()) return best_path;
    }
    return {};
}

using CreateWebViewEnvInternalFn = HRESULT(STDMETHODCALLTYPE*)(
    bool, int, PCWSTR, IUnknown*, IHCWebView2EnvCompletedHandler*);
using DllCanUnloadNowFn = HRESULT(STDMETHODCALLTYPE*)();

struct HyperWebRuntime {
    HMODULE dll = nullptr;
    CreateWebViewEnvInternalFn create_env = nullptr;
    DllCanUnloadNowFn can_unload = nullptr;

    static HyperWebRuntime& instance() {
        static HyperWebRuntime r;
        return r;
    }

    bool ensure_loaded() {
        if (dll && create_env) return true;
        std::wstring path = find_embedded_webview_dll();
        if (path.empty()) return false;
        dll = LoadLibraryW(path.c_str());
        if (!dll) return false;
        create_env = reinterpret_cast<CreateWebViewEnvInternalFn>(
            GetProcAddress(dll, "CreateWebViewEnvironmentWithOptionsInternal"));
        can_unload = reinterpret_cast<DllCanUnloadNowFn>(
            GetProcAddress(dll, "DllCanUnloadNow"));
        if (!create_env) {
            FreeLibrary(dll);
            dll = nullptr;
            can_unload = nullptr;
            return false;
        }
        return true;
    }

    void try_unload_if_idle() {
        if (hyper_web_open_count().load() > 0) return;
        if (dll && can_unload && can_unload() == S_OK) {
            FreeLibrary(dll);
            dll = nullptr;
            create_env = nullptr;
            can_unload = nullptr;
        }
    }
};

// === URI & Offline HTML Preview Helpers ===
inline std::string path_to_file_uri(const fs::path& p) {
    std::error_code ec;
    fs::path abs_p = fs::absolute(p, ec);
    std::string utf8 = wide_to_utf8((ec ? p : abs_p).wstring());
    for (char& c : utf8) if (c == '\\') c = '/';
    std::string out = "file:///";
    static const char* hex = "0123456789ABCDEF";
    for (size_t i = 0; i < utf8.size(); ++i) {
        unsigned char uc = (unsigned char)utf8[i];
        bool safe = (uc >= 'A' && uc <= 'Z') || (uc >= 'a' && uc <= 'z') ||
                    (uc >= '0' && uc <= '9') || uc == '-' || uc == '_' ||
                    uc == '.' || uc == '~' || uc == '/' || (i == 1 && uc == ':');
        if (safe) {
            out.push_back((char)uc);
        } else {
            out.push_back('%');
            out.push_back(hex[(uc >> 4) & 0xF]);
            out.push_back(hex[uc & 0xF]);
        }
    }
    return out;
}

inline std::string html_escape(const std::string& in) {
    std::string out;
    out.reserve(in.size() + 32);
    for (char c : in) {
        switch (c) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '"': out += "&quot;"; break;
            case '\'': out += "&#39;"; break;
            default: out.push_back(c); break;
        }
    }
    return out;
}

inline std::string build_code_preview_html(const std::string& lang, const std::string& code, bool is_dark) {
    const char* bg = is_dark ? "#121214" : "#f7f7f9";
    const char* panel = is_dark ? "#1c1c20" : "#ffffff";
    const char* fg = is_dark ? "#e8e8ec" : "#1c1c20";
    const char* muted = is_dark ? "#7d7d88" : "#6e6e78";
    const char* border = is_dark ? "#2c2c34" : "#dcdce2";
    const char* accent = "#3b82f6";

    std::ostringstream oss;
    oss << "<!DOCTYPE html><html><head><meta charset='utf-8'><title>Hyper Web - "
        << html_escape(lang.empty() ? "Code" : lang) << "</title><style>"
        << "*{box-sizing:border-box}body{margin:0;background:" << bg << ";color:" << fg
        << ";font-family:'Segoe UI',system-ui,sans-serif;height:100vh;display:flex;flex-direction:column}"
        << ".bar{display:flex;align-items:center;gap:8px;padding:8px 14px;background:" << panel
        << ";border-bottom:1px solid " << border << ";font-size:13px}"
        << ".tag{font-weight:700;color:" << accent << ";margin-right:auto}"
        << "button{background:" << (is_dark ? "#2a2a32" : "#ededf2") << ";color:" << fg
        << ";border:1px solid " << border << ";border-radius:6px;padding:4px 10px;cursor:pointer;font-size:12px}"
        << "button:hover{background:" << accent << ";color:#fff;border-color:" << accent << "}"
        << ".wrap{flex:1;overflow:auto;padding:12px 0;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.55}"
        << "table{border-collapse:collapse;width:100%}.ln{user-select:none;text-align:right;padding:0 12px 0 14px;color:" << muted
        << ";width:1%;white-space:nowrap;vertical-align:top}.cd{padding:0 16px 0 8px;white-space:pre;tab-size:4}"
        << "body.ww .cd{white-space:pre-wrap;word-break:break-word}"
        << "</style></head><body><div class='bar'><span class='tag'>"
        << html_escape(lang.empty() ? "text" : lang)
        << "</span><button onclick=\"document.body.classList.toggle('ww')\">Toggle Wrap</button>"
        << "<button id='cp' onclick='copyCode()'>Copy All</button></div>"
        << "<div class='wrap'><table>";

    std::string norm = crlf_to_lf(code);
    size_t start = 0;
    int line_no = 1;
    while (true) {
        size_t nl = norm.find('\n', start);
        std::string line = (nl == std::string::npos) ? norm.substr(start) : norm.substr(start, nl - start);
        oss << "<tr><td class='ln'>" << line_no++ << "</td><td class='cd'>" << html_escape(line) << "</td></tr>";
        if (nl == std::string::npos) break;
        start = nl + 1;
    }
    oss << "</table></div><textarea id='raw' style='position:fixed;left:-9999px'>" << html_escape(code)
        << "</textarea><script>function copyCode(){const t=document.getElementById('raw');"
        << "navigator.clipboard.writeText(t.value).catch(()=>{t.select();document.execCommand('copy');});"
        << "const b=document.getElementById('cp');b.textContent='Copied!';setTimeout(()=>b.textContent='Copy All',1200);}</script>"
        << "</body></html>";
    return oss.str();
}

inline std::string build_media_preview_html(const std::string& file_uri, const std::string& filename, bool is_video, bool is_dark) {
    const char* bg = is_dark ? "#0d0d10" : "#f4f4f6";
    const char* fg = is_dark ? "#eaeaf0" : "#1c1c20";
    std::ostringstream oss;
    oss << "<!DOCTYPE html><html><head><meta charset='utf-8'><title>" << html_escape(filename) << "</title><style>"
        << "html,body{margin:0;padding:0;height:100%;background:" << bg << ";color:" << fg
        << ";font-family:'Segoe UI',sans-serif;display:flex;flex-direction:column;align-items:center;justify-content:center;overflow:hidden}"
        << ".cap{position:fixed;bottom:10px;left:50%;transform:translateX(-50%);background:rgba(0,0,0,0.65);color:#fff;"
        << "padding:4px 12px;border-radius:999px;font-size:12px;max-width:90vw;overflow:hidden;text-overflow:ellipsis;white-space:nowrap}"
        << "img,video{max-width:98vw;max-height:94vh;border-radius:8px;box-shadow:0 8px 32px rgba(0,0,0,0.35)}"
        << "</style></head><body>";
    if (is_video) {
        oss << "<video src='" << file_uri << "' controls autoplay loop playsinline></video>";
    } else {
        oss << "<img src='" << file_uri << "' alt='" << html_escape(filename) << "'>";
    }
    oss << "<div class='cap'>" << html_escape(filename) << "</div></body></html>";
    return oss.str();
}

inline std::string build_hyper_web_home_html(bool is_dark) {
    const char* bg = is_dark ? "#111114" : "#f5f5f7";
    const char* card = is_dark ? "#1b1b20" : "#ffffff";
    const char* fg = is_dark ? "#f0f0f5" : "#1a1a1f";
    const char* muted = is_dark ? "#9696a4" : "#646470";
    const char* border = is_dark ? "#2c2c34" : "#dcdce4";
    std::ostringstream oss;
    oss << "<!DOCTYPE html><html><head><meta charset='utf-8'><title>Hyper Web</title><style>"
        << "body{margin:0;min-height:100vh;display:flex;align-items:center;justify-content:center;background:" << bg
        << ";color:" << fg << ";font-family:'Segoe UI',system-ui,sans-serif}"
        << ".card{max-width:540px;padding:34px 36px;border-radius:16px;background:" << card
        << ";border:1px solid " << border << ";box-shadow:0 12px 36px rgba(0,0,0,0.22)}"
        << "h1{margin:0 0 8px;font-size:26px;letter-spacing:-0.02em}.accent{color:#3b82f6}"
        << "p{margin:8px 0;color:" << muted << ";font-size:14px;line-height:1.55}"
        << ".pill{display:inline-block;margin-top:14px;padding:4px 10px;border-radius:999px;font-size:12px;"
        << "background:rgba(34,197,94,0.14);color:#22c55e;border:1px solid rgba(34,197,94,0.35)}"
        << "ul{margin:16px 0 0;padding-left:18px;color:" << muted << ";font-size:13.5px;line-height:1.7}"
        << "</style></head><body><div class='card'><h1><span class='accent'>&#9889;</span> Hyper Web</h1>"
        << "<p>Fast, on-demand preview browser built into Hyper Chat.</p>"
        << "<ul><li>Enter any <b>URL</b> or <b>local file path</b> in the address bar above</li>"
        << "<li><b>Drag &amp; drop</b> HTML, SVG, code, image, or video files right onto this window</li>"
        << "<li>Use <b>DevTools</b> to inspect live HTML/JS previews generated by your local AI</li></ul>"
        << "<div class='pill'>Zero Idle Overhead &middot; Unloads completely when closed</div></div></body></html>";
    return oss.str();
}

// === Hyper Web Window State & Proc ===
struct HyperWebState {
    HWND hwnd = nullptr;
    HWND edit_url = nullptr;
    WNDPROC orig_url_proc = nullptr;
    HBRUSH edit_brush = nullptr;

    AppPaths paths;
    Theme theme;
    std::string initial_uri;
    std::string initial_html;
    std::string current_uri;
    std::string title = "Hyper Web";
    std::string save_code_content;
    std::string save_suggested_name;
    double zoom = 1.0;

    IHCWebView2Env* env = nullptr;
    IHCWebView2Ctrl* controller = nullptr;
    IHCWebView2* webview = nullptr;
    bool closing = false;
    bool ready = false;
    std::string status = "Starting Hyper Web engine...";

    RectF rBack, rFwd, rReload, rOpen, rZoomOut, rZoomIn, rDev, rSave, rExt;
};

static constexpr int HW_TOOLBAR_H = 44;

inline void hw_sync_bounds(HyperWebState* st) {
    if (!st || !st->hwnd) return;
    RECT rc{};
    GetClientRect(st->hwnd, &rc);
    if (st->controller) {
        RECT wb{0, HW_TOOLBAR_H, rc.right, std::max<LONG>(HW_TOOLBAR_H, rc.bottom)};
        st->controller->put_Bounds(wb);
        st->controller->NotifyParentWindowPositionChanged();
    }
    if (st->edit_url) {
        int left = 114;
        int right_reserved = st->save_code_content.empty() ? 276 : 332;
        int w = std::max(100, (int)rc.right - left - right_reserved);
        MoveWindow(st->edit_url, left, 11, w, 22, TRUE);
    }
}

inline void hw_navigate_input(HyperWebState* st, const std::string& raw) {
    if (!st) return;
    std::string s = raw;
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.erase(s.begin());
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n')) s.pop_back();
    if (s.empty()) return;

    std::string target = s;
    std::string low = s;
    std::transform(low.begin(), low.end(), low.begin(), [](unsigned char c) { return (char)std::tolower(c); });
    if (low.rfind("http://", 0) != 0 && low.rfind("https://", 0) != 0 &&
        low.rfind("file:///", 0) != 0 && low.rfind("about:", 0) != 0) {
        fs::path fp(utf8_to_wide(s));
        std::error_code ec;
        if (fs::exists(fp, ec)) {
            target = path_to_file_uri(fp);
        } else if (s.find(' ') == std::string::npos && s.find('.') != std::string::npos) {
            target = "https://" + s;
        }
    }
    st->current_uri = target;
    st->initial_html.clear();
    if (st->edit_url) SetWindowTextW(st->edit_url, utf8_to_wide(target).c_str());
    if (st->webview) {
        st->webview->Navigate(utf8_to_wide(target).c_str());
    } else {
        st->initial_uri = target;
    }
}

inline void hw_open_local_file(HyperWebState* st, const fs::path& fp) {
    if (!st) return;
    std::string ext = wide_to_utf8(fp.extension().wstring());
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return (char)std::tolower(c); });
    std::string uri = path_to_file_uri(fp);
    std::string fname = wide_to_utf8(fp.filename().wstring());
    if (ext == ".mp4" || ext == ".webm" || ext == ".avi" || ext == ".mov") {
        std::string html = build_media_preview_html(uri, fname, true, st->theme.is_dark);
        st->current_uri = uri;
        if (st->edit_url) SetWindowTextW(st->edit_url, utf8_to_wide(uri).c_str());
        if (st->webview) st->webview->NavigateToString(utf8_to_wide(html).c_str());
        else st->initial_html = html;
        SetWindowTextW(st->hwnd, utf8_to_wide("Hyper Web - " + fname).c_str());
        return;
    }
    if (ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".gif" || ext == ".webp" || ext == ".bmp") {
        std::string html = build_media_preview_html(uri, fname, false, st->theme.is_dark);
        st->current_uri = uri;
        if (st->edit_url) SetWindowTextW(st->edit_url, utf8_to_wide(uri).c_str());
        if (st->webview) st->webview->NavigateToString(utf8_to_wide(html).c_str());
        else st->initial_html = html;
        SetWindowTextW(st->hwnd, utf8_to_wide("Hyper Web - " + fname).c_str());
        return;
    }
    hw_navigate_input(st, uri);
}

inline LRESULT CALLBACK HyperWebUrlSubclass(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* st = reinterpret_cast<HyperWebState*>(GetWindowLongPtrW(GetParent(hwnd), GWLP_USERDATA));
    if (st && msg == WM_KEYDOWN && wp == VK_RETURN) {
        int len = GetWindowTextLengthW(hwnd);
        std::wstring buf(len + 1, L'\0');
        if (len > 0) GetWindowTextW(hwnd, buf.data(), len + 1);
        buf.resize(len);
        hw_navigate_input(st, wide_to_utf8(buf));
        return 0;
    }
    return CallWindowProcW(st && st->orig_url_proc ? st->orig_url_proc : DefWindowProcW, hwnd, msg, wp, lp);
}

inline LRESULT CALLBACK HyperWebWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* st = reinterpret_cast<HyperWebState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
    case WM_CREATE: {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        st = reinterpret_cast<HyperWebState*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)st);
        st->hwnd = hwnd;
        apply_dark_titlebar(hwnd, st->theme.is_dark);
        DragAcceptFiles(hwnd, TRUE);
        st->edit_brush = CreateSolidBrush(st->theme.win_bg_edit);

        st->edit_url = CreateWindowExW(0, L"EDIT", utf8_to_wide(st->current_uri).c_str(),
            WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
            114, 11, 500, 22, hwnd, (HMENU)601, GetModuleHandleW(nullptr), nullptr);
        HFONT hf = CreateFontW(-13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
            OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
        SendMessageW(st->edit_url, WM_SETFONT, (WPARAM)hf, TRUE);
        st->orig_url_proc = (WNDPROC)SetWindowLongPtrW(st->edit_url, GWLP_WNDPROC, (LONG_PTR)HyperWebUrlSubclass);

        hw_sync_bounds(st);

        // Kick off on-demand WebView2 environment creation
        fs::path udf = st->paths.data_dir / "hyper_web_profile";
        std::error_code ec;
        fs::create_directories(udf, ec);
        std::wstring wudf = udf.wstring();

        auto* envHandler = new HCEnvHandler([st](HRESULT hr, IHCWebView2Env* env) {
            if (!st || st->closing || FAILED(hr) || !env) {
                if (st && !st->closing) {
                    st->status = "WebView2 environment failed (hr=" + std::to_string((long)hr) + ").";
                    InvalidateRect(st->hwnd, nullptr, FALSE);
                }
                return;
            }
            st->env = env;
            env->AddRef();
            auto* ctrlHandler = new HCCtrlHandler([st](HRESULT chr, IHCWebView2Ctrl* ctrl) {
                if (!st || st->closing || FAILED(chr) || !ctrl) {
                    if (st && !st->closing) {
                        st->status = "WebView2 controller failed (hr=" + std::to_string((long)chr) + ").";
                        InvalidateRect(st->hwnd, nullptr, FALSE);
                    }
                    return;
                }
                st->controller = ctrl;
                ctrl->AddRef();
                ctrl->put_IsVisible(TRUE);
                IHCWebView2* wv = nullptr;
                if (SUCCEEDED(ctrl->get_CoreWebView2(&wv)) && wv) {
                    st->webview = wv;
                    EventRegistrationTokenHC tok{};
                    auto* srcH = new HCSourceHandler([st](IHCWebView2* sender) {
                        if (!st || st->closing || !sender) return;
                        LPWSTR uri = nullptr;
                        if (SUCCEEDED(sender->get_Source(&uri)) && uri) {
                            st->current_uri = wide_to_utf8(uri);
                            if (st->edit_url) SetWindowTextW(st->edit_url, uri);
                            CoTaskMemFree(uri);
                        }
                    });
                    wv->add_SourceChanged(srcH, &tok);
                    srcH->Release();

                    auto* titH = new HCTitleHandler([st](IHCWebView2* sender) {
                        if (!st || st->closing || !sender) return;
                        LPWSTR ttl = nullptr;
                        if (SUCCEEDED(sender->get_DocumentTitle(&ttl)) && ttl) {
                            std::string t8 = wide_to_utf8(ttl);
                            if (!t8.empty()) {
                                SetWindowTextW(st->hwnd, utf8_to_wide("Hyper Web - " + t8).c_str());
                            }
                            CoTaskMemFree(ttl);
                        }
                    });
                    wv->add_DocumentTitleChanged(titH, &tok);
                    titH->Release();

                    if (!st->initial_html.empty()) {
                        wv->NavigateToString(utf8_to_wide(st->initial_html).c_str());
                    } else if (!st->initial_uri.empty()) {
                        wv->Navigate(utf8_to_wide(st->initial_uri).c_str());
                    } else {
                        wv->NavigateToString(utf8_to_wide(build_hyper_web_home_html(st->theme.is_dark)).c_str());
                    }
                }
                st->ready = true;
                hw_sync_bounds(st);
                InvalidateRect(st->hwnd, nullptr, FALSE);
            });
            env->CreateCoreWebView2Controller(st->hwnd, ctrlHandler);
            ctrlHandler->Release();
        });

        HRESULT hr = HyperWebRuntime::instance().create_env(true, 0, wudf.c_str(), nullptr, envHandler);
        envHandler->Release();
        if (FAILED(hr)) {
            st->status = "Failed to start Hyper Web (hr=" + std::to_string((long)hr) + ").";
        }
        return 0;
    }
    case WM_GETMINMAXINFO: {
        auto* mmi = reinterpret_cast<MINMAXINFO*>(lp);
        mmi->ptMinTrackSize.x = 520;
        mmi->ptMinTrackSize.y = 360;
        return 0;
    }
    case WM_SIZE:
        if (st) {
            hw_sync_bounds(st);
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_MOVE:
        if (st && st->controller) st->controller->NotifyParentWindowPositionChanged();
        return 0;
    case WM_CTLCOLOREDIT:
        if (st) {
            SetTextColor((HDC)wp, st->theme.win_fg_edit);
            SetBkColor((HDC)wp, st->theme.win_bg_edit);
            return (LRESULT)st->edit_brush;
        }
        break;
    case WM_DROPFILES:
        if (st) {
            HDROP hDrop = (HDROP)wp;
            wchar_t fp[MAX_PATH] = {};
            if (DragQueryFileW(hDrop, 0, fp, MAX_PATH)) {
                hw_open_local_file(st, fs::path(fp));
            }
            DragFinish(hDrop);
        }
        return 0;
    case WM_LBUTTONDOWN:
        if (st) {
            int mx = (short)LOWORD(lp), my = (short)HIWORD(lp);
            if (pt_in_rect(mx, my, st->rBack) && st->webview) { st->webview->GoBack(); return 0; }
            if (pt_in_rect(mx, my, st->rFwd) && st->webview) { st->webview->GoForward(); return 0; }
            if (pt_in_rect(mx, my, st->rReload) && st->webview) { st->webview->Reload(); return 0; }
            if (pt_in_rect(mx, my, st->rOpen)) {
                std::string fp = pick_open_file_dialog(hwnd);
                if (!fp.empty()) hw_open_local_file(st, fs::path(utf8_to_wide(fp)));
                return 0;
            }
            if (pt_in_rect(mx, my, st->rZoomOut) && st->controller) {
                st->zoom = std::max(0.5, st->zoom - 0.1);
                st->controller->put_ZoomFactor(st->zoom);
                return 0;
            }
            if (pt_in_rect(mx, my, st->rZoomIn) && st->controller) {
                st->zoom = std::min(3.0, st->zoom + 0.1);
                st->controller->put_ZoomFactor(st->zoom);
                return 0;
            }
            if (pt_in_rect(mx, my, st->rDev) && st->webview) {
                st->webview->OpenDevToolsWindow();
                return 0;
            }
            if (!st->save_code_content.empty() && pt_in_rect(mx, my, st->rSave)) {
                std::string dest = pick_save_file_dialog(hwnd, st->save_suggested_name);
                if (!dest.empty()) write_text_file(fs::path(utf8_to_wide(dest)), st->save_code_content);
                return 0;
            }
            if (pt_in_rect(mx, my, st->rExt)) {
                std::string target = st->current_uri.empty() ? st->initial_uri : st->current_uri;
                if (!target.empty()) ShellExecuteW(hwnd, L"open", utf8_to_wide(target).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                return 0;
            }
        }
        return 0;
    case WM_PAINT:
        if (st) {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            RECT rc{}; GetClientRect(hwnd, &rc);
            int W = rc.right, H = rc.bottom;
            Graphics g(hdc);
            g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
            g.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);
            SolidBrush bg(st->theme.bg_popover);
            g.FillRectangle(&bg, 0, 0, W, HW_TOOLBAR_H);
            if (!st->ready) {
                SolidBrush bgMain(st->theme.bg_main);
                g.FillRectangle(&bgMain, 0, HW_TOOLBAR_H, W, std::max(0, H - HW_TOOLBAR_H));
                Gdiplus::Font fS(L"Segoe UI", 10.0f, Gdiplus::FontStyleRegular, Gdiplus::UnitPoint);
                draw_text_utf8(g, st->status, fS, RectF(0, (float)HW_TOOLBAR_H, (float)W, (float)std::max(40, H - HW_TOOLBAR_H)),
                    st->theme.text_muted, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
            }
            Pen div(st->theme.border, 1.0f);
            g.DrawLine(&div, 0.0f, (float)HW_TOOLBAR_H - 1.0f, (float)W, (float)HW_TOOLBAR_H - 1.0f);

            Gdiplus::Font fB(L"Segoe UI", 8.6f, Gdiplus::FontStyleBold, Gdiplus::UnitPoint);
            auto btn = [&](RectF r, const char* lbl, bool accent = false) {
                fill_round_rect(g, r.X, r.Y, r.Width, r.Height, 6, accent ? st->theme.accent_blue : st->theme.bg_surface_active);
                draw_text_utf8(g, lbl, fB, r, accent ? Color(255, 255, 255, 255) : st->theme.text_primary,
                    Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
            };
            st->rBack   = RectF(8,  8, 28, 28);
            st->rFwd    = RectF(40, 8, 28, 28);
            st->rReload = RectF(72, 8, 28, 28);
            btn(st->rBack,   "←");
            btn(st->rFwd,    "→");
            btn(st->rReload, "↻");

            float rx = (float)W - 8.0f;
            st->rExt = RectF(rx - 68, 8, 68, 28); rx -= 74;
            if (!st->save_code_content.empty()) {
                st->rSave = RectF(rx - 50, 8, 50, 28); rx -= 56;
            } else {
                st->rSave = RectF(0, 0, 0, 0);
            }
            st->rDev     = RectF(rx - 70, 8, 70, 28); rx -= 76;
            st->rZoomIn  = RectF(rx - 28, 8, 28, 28); rx -= 32;
            st->rZoomOut = RectF(rx - 28, 8, 28, 28); rx -= 34;
            st->rOpen    = RectF(rx - 52, 8, 52, 28); rx -= 58;

            btn(st->rOpen, "Open");
            btn(st->rZoomOut, "−");
            btn(st->rZoomIn, "+");
            btn(st->rDev, "DevTools");
            if (!st->save_code_content.empty()) btn(st->rSave, "Save", true);
            btn(st->rExt, "External");

            float urlW = std::max(100.0f, rx - 110.0f);
            fill_round_rect(g, 108, 8, urlW, 28, 6, st->theme.bg_surface);
            stroke_round_rect(g, 108, 8, urlW, 28, 6, st->theme.border);
            EndPaint(hwnd, &ps);
            return 0;
        }
        break;
    case WM_DESTROY:
        if (st) {
            st->closing = true;
            if (st->webview) { st->webview->Release(); st->webview = nullptr; }
            if (st->controller) { st->controller->Close(); st->controller->Release(); st->controller = nullptr; }
            if (st->env) { st->env->Release(); st->env = nullptr; }
            if (st->edit_brush) { DeleteObject(st->edit_brush); st->edit_brush = nullptr; }
            delete st;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            hyper_web_open_count().fetch_sub(1);
            trim_app_memory();
            HyperWebRuntime::instance().try_unload_if_idle();
        }
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

inline bool ensure_hyper_web_class_and_runtime() {
    if (!HyperWebRuntime::instance().ensure_loaded()) return false;
    static bool reg = false;
    if (!reg) {
        WNDCLASSW wc{};
        wc.lpfnWndProc = HyperWebWndProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"HyperChatHyperWeb";
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.style = CS_HREDRAW | CS_VREDRAW;
        RegisterClassW(&wc);
        reg = true;
    }
    return true;
}

inline bool launch_hyper_web_window(HWND owner, HyperWebState* st) {
    if (!ensure_hyper_web_class_and_runtime()) {
        delete st;
        return false;
    }
    hyper_web_open_count().fetch_add(1);
    RECT orc{}; GetWindowRect(owner, &orc);
    int w = 1080, h = 720;
    int x = orc.left + ((orc.right - orc.left) - w) / 2;
    int y = orc.top + ((orc.bottom - orc.top) - h) / 2;
    HWND hw = CreateWindowExW(0, L"HyperChatHyperWeb", utf8_to_wide(st->title).c_str(),
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN | WS_VISIBLE,
        std::max(20, x), std::max(20, y), w, h, owner, nullptr, GetModuleHandleW(nullptr), st);
    if (!hw) {
        hyper_web_open_count().fetch_sub(1);
        delete st;
        return false;
    }
    ShowWindow(hw, SW_SHOW);
    return true;
}

inline bool open_hyper_web_url(HWND owner, const AppPaths& paths, const Theme& theme,
                               const std::string& url, const std::string& title = "Hyper Web") {
    auto* st = new HyperWebState();
    st->paths = paths;
    st->theme = theme;
    st->title = title;
    st->initial_uri = url;
    st->current_uri = url;
    if (url.empty()) st->initial_html = build_hyper_web_home_html(theme.is_dark);
    if (!launch_hyper_web_window(owner, st)) {
        if (!url.empty()) ShellExecuteW(owner, L"open", utf8_to_wide(url).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        return false;
    }
    return true;
}

inline bool open_hyper_web_file(HWND owner, const AppPaths& paths, const Theme& theme, const fs::path& file_path) {
    std::string ext = wide_to_utf8(file_path.extension().wstring());
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return (char)std::tolower(c); });
    std::string uri = path_to_file_uri(file_path);
    std::string fname = wide_to_utf8(file_path.filename().wstring());
    auto* st = new HyperWebState();
    st->paths = paths;
    st->theme = theme;
    st->title = "Hyper Web - " + fname;
    st->current_uri = uri;
    st->initial_uri = uri;
    if (ext == ".mp4" || ext == ".webm" || ext == ".avi" || ext == ".mov") {
        st->initial_html = build_media_preview_html(uri, fname, true, theme.is_dark);
    } else if (ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".gif" || ext == ".webp" || ext == ".bmp") {
        st->initial_html = build_media_preview_html(uri, fname, false, theme.is_dark);
    }
    if (!launch_hyper_web_window(owner, st)) {
        ShellExecuteW(owner, L"open", file_path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        return false;
    }
    return true;
}

inline bool open_hyper_web_code(HWND owner, const AppPaths& paths, const Theme& theme,
                                const std::string& lang, const std::string& code, const std::string& ext) {
    auto* st = new HyperWebState();
    st->paths = paths;
    st->theme = theme;
    st->save_code_content = code;
    st->save_suggested_name = "preview" + ext;
    if (ext == ".html" || ext == ".svg") {
        fs::path p = paths.data_dir / "previews" / ("preview_" + make_id().substr(0, 6) + ext);
        write_text_file(p, code);
        std::string uri = path_to_file_uri(p);
        st->title = "Hyper Web - " + wide_to_utf8(p.filename().wstring());
        st->current_uri = uri;
        st->initial_uri = uri;
    } else {
        st->title = "Hyper Web - Code (" + (lang.empty() ? "text" : lang) + ")";
        st->initial_html = build_code_preview_html(lang, code, theme.is_dark);
        st->current_uri = "";
    }
    return launch_hyper_web_window(owner, st);
}

} // namespace hc
