#pragma once
#define NOMINMAX
#include <windows.h>

#include "code_pager.hpp"
#include "engine_manager.hpp"
#include "git_worktree.hpp"
#include "http_client.hpp"
#include "json.hpp"
#include "mcp_client.hpp"
#include "storage.hpp"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <filesystem>
#include <functional>
#include <mutex>
#include <sstream>
#include <string>
#include <vector>

namespace hc {

namespace fs = std::filesystem;

struct ParsedToolCall {
    std::string id;
    std::string name;
    Json args;
    std::string raw_args;
};

struct ReviewGate {
    std::mutex queue_mu; // Serializes concurrent Swarm sub-agent approval requests cleanly
    std::mutex mu;
    std::condition_variable cv;
    std::atomic<int> queued_count{0};
    bool pending = false;
    bool decided = false;
    bool approved = false;
    std::string requester;       // e.g. "Lead Agent" or "Coder-agent"
    std::string requester_model; // e.g. "Qwen3.5-2B-Q4_K_M.gguf"
    std::string headline;        // e.g. "Coder-agent wants to access C:\games"
    std::string tool_name;
    std::string summary;

    bool request_approval(const std::string& who, const std::string& who_model,
                          const std::string& tname, const std::string& hl, const std::string& desc,
                          const std::function<void()>& notify_ui,
                          std::atomic<bool>& cancel_flag) {
        queued_count.fetch_add(1);
        std::lock_guard<std::mutex> qlk(queue_mu);
        if (cancel_flag.load()) { queued_count.fetch_sub(1); return false; }
        {
            std::lock_guard<std::mutex> lk(mu);
            pending = true;
            decided = false;
            approved = false;
            requester = who.empty() ? "Lead Agent" : who;
            requester_model = who_model;
            headline = hl.empty() ? (requester + " wants to run " + tname) : hl;
            tool_name = tname;
            summary = desc;
        }
        if (notify_ui) notify_ui();
        std::unique_lock<std::mutex> lk(mu);
        cv.wait(lk, [&]() { return decided || cancel_flag.load(); });
        pending = false;
        bool ok = decided && approved && !cancel_flag.load();
        queued_count.fetch_sub(1);
        return ok;
    }

    void resolve(bool allow) {
        {
            std::lock_guard<std::mutex> lk(mu);
            approved = allow;
            decided = true;
            pending = false;
        }
        cv.notify_all();
    }
};

// Strictly on-demand /skill extractor: works at start OR anywhere in the prompt (e.g. "use /coder to...")!
// Zero skills are EVER loaded unless the user explicitly types /skillname!
inline bool extract_slash_skill(
    const fs::path& skills_dir,
    bool skills_enabled,
    const std::string& user_input,
    std::string& skill_name_out,
    std::string& skill_content_out,
    std::string& cleaned_prompt_out) {

    skill_name_out.clear();
    skill_content_out.clear();
    cleaned_prompt_out = user_input;
    if (!skills_enabled) return false;

    for (size_t i = 0; i < user_input.size(); ++i) {
        if (user_input[i] != '/') continue;
        if (i > 0 && !std::isspace((unsigned char)user_input[i - 1])) continue;
        size_t start = i + 1;
        size_t end = start;
        while (end < user_input.size() && (std::isalnum((unsigned char)user_input[end]) || user_input[end] == '-' || user_input[end] == '_')) {
            ++end;
        }
        if (end == start) continue;
        std::string name = user_input.substr(start, end - start);
        std::string content = load_skill_on_demand(skills_dir, name);
        if (content.empty()) continue;

        skill_name_out = name;
        skill_content_out = content;
        std::string before = user_input.substr(0, i);
        size_t after_i = end;
        while (after_i < user_input.size() && user_input[after_i] == ' ') ++after_i;
        std::string after = user_input.substr(after_i);
        while (!before.empty() && before.back() == ' ' && after.empty()) before.pop_back();
        cleaned_prompt_out = before + after;
        while (!cleaned_prompt_out.empty() && std::isspace((unsigned char)cleaned_prompt_out.front())) cleaned_prompt_out.erase(cleaned_prompt_out.begin());
        if (cleaned_prompt_out.empty()) cleaned_prompt_out = "Follow the loaded skill instructions.";
        return true;
    }
    return false;
}

// Find end of a balanced JSON object starting at `open_brace` (handles unclosed </tool_call> tags!)
inline size_t find_balanced_json_end(const std::string& text, size_t open_brace) {
    if (open_brace >= text.size() || text[open_brace] != '{') return std::string::npos;
    int depth = 0;
    bool in_str = false;
    bool esc = false;
    for (size_t i = open_brace; i < text.size(); ++i) {
        char c = text[i];
        if (in_str) {
            if (esc) { esc = false; continue; }
            if (c == '\\') { esc = true; continue; }
            if (c == '"') in_str = false;
            continue;
        }
        if (c == '"') { in_str = true; continue; }
        if (c == '{') ++depth;
        else if (c == '}') {
            --depth;
            if (depth == 0) return i;
        }
    }
    return std::string::npos;
}

// Lenient JSON fixer for small LLMs (unescaped Windows paths like C:\Users\..., raw newlines in strings, missing final '}')
inline std::string sanitize_tool_json(const std::string& raw) {
    std::string out;
    out.reserve(raw.size() + 32);
    bool in_str = false;
    int open_braces = 0;
    auto is_hex = [](char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
    };
    for (size_t i = 0; i < raw.size(); ++i) {
        char c = raw[i];
        if (in_str) {
            if (c == '\\') {
                if (i + 1 < raw.size()) {
                    char nx = raw[i + 1];
                    bool valid_esc = (nx == '"' || nx == '\\' || nx == '/' || nx == 'b' || nx == 'f' || nx == 'n' || nx == 'r' || nx == 't');
                    if (nx == 'u' && i + 5 < raw.size() && is_hex(raw[i + 2]) && is_hex(raw[i + 3]) && is_hex(raw[i + 4]) && is_hex(raw[i + 5])) {
                        valid_esc = true;
                    }
                    if (valid_esc) {
                        out.push_back('\\');
                        out.push_back(nx);
                        ++i;
                    } else {
                        // Raw Windows path backslash like C:\Users\... or C:\users\... -> escape as \\!
                        out += "\\\\";
                    }
                } else {
                    out += "\\\\";
                }
                continue;
            }
            if (c == '\n') { out += "\\n"; continue; }
            if (c == '\r') { out += "\\r"; continue; }
            if (c == '\t') { out += "\\t"; continue; }
            if (c == '"') { in_str = false; out.push_back(c); continue; }
            out.push_back(c);
        } else {
            if (c == '"') in_str = true;
            else if (c == '{') ++open_braces;
            else if (c == '}') --open_braces;
            out.push_back(c);
        }
    }
    if (in_str) out.push_back('"');
    while (open_braces > 0) { out.push_back('}'); --open_braces; }
    return out;
}

// Parse Qwen3.5 native XML tool format: <function=NAME><parameter=KEY>VAL</parameter>...</function>
inline bool parse_qwen_xml_function(const std::string& inner, ParsedToolCall& out) {
    size_t fpos = inner.find("<function=");
    if (fpos == std::string::npos) return false;
    size_t fgt = inner.find('>', fpos + 10);
    if (fgt == std::string::npos) return false;
    std::string fname = inner.substr(fpos + 10, fgt - (fpos + 10));
    while (!fname.empty() && (fname.front() == ' ' || fname.front() == '"' || fname.front() == '\'')) fname.erase(fname.begin());
    while (!fname.empty() && (fname.back() == ' ' || fname.back() == '"' || fname.back() == '\'')) fname.pop_back();
    if (fname.empty()) return false;

    size_t fend = inner.find("</function>", fgt + 1);
    std::string body = (fend == std::string::npos) ? inner.substr(fgt + 1) : inner.substr(fgt + 1, fend - (fgt + 1));

    Json args = Json::object();
    size_t p = 0;
    while ((p = body.find("<parameter=", p)) != std::string::npos) {
        size_t pgt = body.find('>', p + 11);
        if (pgt == std::string::npos) break;
        std::string pname = body.substr(p + 11, pgt - (p + 11));
        while (!pname.empty() && (pname.front() == ' ' || pname.front() == '"' || pname.front() == '\'')) pname.erase(pname.begin());
        while (!pname.empty() && (pname.back() == ' ' || pname.back() == '"' || pname.back() == '\'')) pname.pop_back();
        size_t pend = body.find("</parameter>", pgt + 1);
        size_t next_p = body.find("<parameter=", pgt + 1);
        size_t val_end = (pend != std::string::npos && (next_p == std::string::npos || pend < next_p))
            ? pend : ((next_p != std::string::npos) ? next_p : body.size());
        std::string val = body.substr(pgt + 1, val_end - (pgt + 1));
        // Trim single leading/trailing newline that Qwen3.5 puts around parameter values
        if (!val.empty() && val.front() == '\r') val.erase(val.begin());
        if (!val.empty() && val.front() == '\n') val.erase(val.begin());
        if (!val.empty() && val.back() == '\n') val.pop_back();
        if (!val.empty() && val.back() == '\r') val.pop_back();
        if (!pname.empty()) {
            Json parsed_val;
            if ((val.size() >= 2 && (val.front() == '[' || val.front() == '{')) && Json::parse(val, parsed_val)) {
                args[pname] = std::move(parsed_val);
            } else {
                args[pname] = val;
            }
        }
        p = (pend != std::string::npos && pend == val_end) ? (pend + 12) : val_end;
    }

    out.id = "call_" + make_id().substr(0, 6);
    out.name = fname;
    out.args = std::move(args);
    out.raw_args = out.args.dump();
    return true;
}

// Parse <tool_call>{...}</tool_call>, unclosed <tool_call>{..., AND Qwen3.5 native <function=...> XML!
inline std::vector<ParsedToolCall> extract_xml_tool_calls(const std::string& text) {
    std::vector<ParsedToolCall> calls;
    auto push_from_json = [&](const std::string& candidate) -> bool {
        Json j;
        if (!Json::parse(candidate, j) || !j.is_object()) {
            std::string fixed = sanitize_tool_json(candidate);
            if (!Json::parse(fixed, j) || !j.is_object()) return false;
        }
        ParsedToolCall tc;
        tc.id = "call_" + make_id().substr(0, 6);
        tc.name = j.at("name").as_str();
        if (tc.name.empty()) tc.name = j.at("function").as_str();
        if (tc.name.empty()) return false;
        if (j.at("arguments").is_object()) {
            tc.args = j.at("arguments");
            tc.raw_args = tc.args.dump();
        } else if (j.at("arguments").is_string()) {
            tc.raw_args = j.at("arguments").as_str();
            if (!Json::parse(tc.raw_args, tc.args)) {
                Json::parse(sanitize_tool_json(tc.raw_args), tc.args);
            }
        } else if (j.at("parameters").is_object()) {
            tc.args = j.at("parameters");
            tc.raw_args = tc.args.dump();
        } else {
            // Flat fallback: {"name":"write_file","path":"...","content":"..."}
            Json flat = Json::object();
            for (const auto& kv : j.oval) {
                if (kv.first != "name" && kv.first != "function") flat[kv.first] = kv.second;
            }
            tc.args = std::move(flat);
            tc.raw_args = tc.args.dump();
        }
        calls.push_back(std::move(tc));
        return true;
    };

    size_t pos = 0;
    const std::string open_tag = "<tool_call>";
    const std::string close_tag = "</tool_call>";
    while ((pos = text.find(open_tag, pos)) != std::string::npos) {
        size_t body_start = pos + open_tag.size();
        size_t end = text.find(close_tag, body_start);
        size_t next_pos = std::string::npos;
        std::string inner;
        if (end != std::string::npos) {
            inner = text.substr(body_start, end - body_start);
            next_pos = end + close_tag.size();
        } else {
            size_t next_open = text.find(open_tag, body_start);
            size_t fpos = text.find("<function=", body_start);
            size_t brace = text.find('{', body_start);
            if (fpos != std::string::npos && (brace == std::string::npos || fpos < brace)) {
                size_t fend = text.find("</function>", fpos);
                size_t stop = (fend != std::string::npos) ? (fend + 11) : ((next_open != std::string::npos) ? next_open : text.size());
                inner = text.substr(body_start, stop - body_start);
                next_pos = stop;
            } else if (brace != std::string::npos) {
                size_t bend = find_balanced_json_end(text, brace);
                if (bend != std::string::npos) {
                    inner = text.substr(brace, bend - brace + 1);
                    next_pos = bend + 1;
                } else {
                    size_t stop = (next_open != std::string::npos) ? next_open : text.size();
                    inner = text.substr(brace, stop - brace);
                    next_pos = stop;
                }
            } else {
                break;
            }
        }
        if (inner.find("<function=") != std::string::npos) {
            ParsedToolCall tc;
            if (parse_qwen_xml_function(inner, tc)) calls.push_back(std::move(tc));
        } else {
            size_t b = inner.find('{');
            if (b != std::string::npos) push_from_json(inner.substr(b));
        }
        pos = next_pos;
    }

    // Fallback: bare <function=NAME>...</function> without <tool_call> wrapper
    if (calls.empty() && text.find("<function=") != std::string::npos) {
        size_t fpos = 0;
        while ((fpos = text.find("<function=", fpos)) != std::string::npos) {
            size_t fend = text.find("</function>", fpos);
            size_t stop = (fend != std::string::npos) ? (fend + 11) : text.size();
            ParsedToolCall tc;
            if (parse_qwen_xml_function(text.substr(fpos, stop - fpos), tc)) calls.push_back(std::move(tc));
            fpos = stop;
        }
    }
    return calls;
}

// Separate inline <think>...</think> if model ever emits them directly inside delta.content
inline void extract_inline_think(const std::string& raw, std::string& think_out, std::string& visible_out) {
    think_out.clear();
    visible_out = raw;
    size_t pos = 0;
    while ((pos = visible_out.find("<think>", pos)) != std::string::npos) {
        size_t end = visible_out.find("</think>", pos + 7);
        if (end != std::string::npos) {
            if (!think_out.empty()) think_out += "\n";
            think_out += visible_out.substr(pos + 7, end - (pos + 7));
            visible_out.erase(pos, (end + 8) - pos);
        } else {
            if (!think_out.empty()) think_out += "\n";
            think_out += visible_out.substr(pos + 7);
            visible_out.erase(pos);
            break;
        }
    }
}

// Strip <tool_call>...</tool_call>, unclosed <tool_call>..., bare <function=...>...</function>, and trim
inline std::string strip_xml_tool_calls(const std::string& text) {
    std::string out = text;
    const std::string open_tag = "<tool_call>";
    const std::string close_tag = "</tool_call>";
    size_t pos = 0;
    while ((pos = out.find(open_tag, pos)) != std::string::npos) {
        size_t body_start = pos + open_tag.size();
        size_t end = out.find(close_tag, body_start);
        if (end != std::string::npos) {
            out.erase(pos, (end + close_tag.size()) - pos);
        } else {
            size_t fpos = out.find("<function=", body_start);
            size_t brace = out.find('{', body_start);
            if (fpos != std::string::npos && (brace == std::string::npos || fpos < brace)) {
                size_t fend = out.find("</function>", fpos);
                if (fend != std::string::npos) out.erase(pos, (fend + 11) - pos);
                else out.erase(pos);
            } else {
                size_t bend = (brace != std::string::npos) ? find_balanced_json_end(out, brace) : std::string::npos;
                if (bend != std::string::npos) out.erase(pos, (bend + 1) - pos);
                else out.erase(pos);
            }
        }
    }
    pos = 0;
    while ((pos = out.find("<function=", pos)) != std::string::npos) {
        size_t fend = out.find("</function>", pos);
        if (fend != std::string::npos) out.erase(pos, (fend + 11) - pos);
        else out.erase(pos);
    }
    size_t a = 0;
    while (a < out.size() && (out[a] == ' ' || out[a] == '\t' || out[a] == '\r' || out[a] == '\n')) ++a;
    size_t b = out.size();
    while (b > a && (out[b - 1] == ' ' || out[b - 1] == '\t' || out[b - 1] == '\r' || out[b - 1] == '\n')) --b;
    return out.substr(a, b - a);
}

// Strict workspace path validator for Closed Turbo / Closed Request modes
inline bool is_path_allowed_in_closed_mode(
    const Settings& s,
    const std::string& target_path_str,
    fs::path& resolved_out,
    std::string& reason_out) {

    std::error_code ec;
    fs::path ws = fs::weakly_canonical(fs::path(utf8_to_wide(s.workspace_dir)), ec);
    if (ws.empty()) { reason_out = "Workspace directory is not configured."; return false; }

    fs::path p(utf8_to_wide(target_path_str));
    if (p.is_relative()) p = ws / p;
    fs::path canon = fs::weakly_canonical(p, ec);
    resolved_out = canon;

    std::wstring ws_str = ws.wstring();
    std::wstring c_str = canon.wstring();
    std::transform(ws_str.begin(), ws_str.end(), ws_str.begin(), ::towlower);
    std::transform(c_str.begin(), c_str.end(), c_str.begin(), ::towlower);

    // Check explicit allowed files list if populated
    if (!s.allowed_files_csv.empty()) {
        std::stringstream ss(s.allowed_files_csv);
        std::string item;
        bool matched = false;
        while (std::getline(ss, item, ',')) {
            while (!item.empty() && std::isspace((unsigned char)item.front())) item.erase(item.begin());
            while (!item.empty() && std::isspace((unsigned char)item.back())) item.pop_back();
            if (item.empty()) continue;
            fs::path ap(utf8_to_wide(item));
            if (ap.is_relative()) ap = ws / ap;
            std::wstring ap_s = fs::weakly_canonical(ap, ec).wstring();
            std::transform(ap_s.begin(), ap_s.end(), ap_s.begin(), ::towlower);
            if (c_str == ap_s || (c_str.size() > ap_s.size() && c_str.compare(0, ap_s.size(), ap_s) == 0 && (c_str[ap_s.size()] == L'\\' || c_str[ap_s.size()] == L'/'))) {
                matched = true;
                break;
            }
        }
        if (!matched) {
            reason_out = "Blocked by Closed mode: path is not in the allowed files list.";
            return false;
        }
        return true;
    }

    // Otherwise must stay strictly inside workspace_dir
    if (c_str == ws_str) return true;
    if (c_str.size() > ws_str.size() && c_str.compare(0, ws_str.size(), ws_str) == 0 &&
        (c_str[ws_str.size()] == L'\\' || c_str[ws_str.size()] == L'/')) {
        return true;
    }
    reason_out = "Blocked by Closed mode: path escapes workspace (" + s.workspace_dir + ").";
    return false;
}

inline std::string run_shell_capture(const std::string& command, const fs::path& cwd, int timeout_ms = 25000) {
    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;
    HANDLE hRead = nullptr, hWrite = nullptr;
    if (!CreatePipe(&hRead, &hWrite, &sa, 0)) return "Error: CreatePipe failed.";
    SetHandleInformation(hRead, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = hWrite;
    si.hStdError = hWrite;

    std::wstring wcmd = L"powershell.exe -NoProfile -NonInteractive -Command " + utf8_to_wide("\"" + command + "\"");
    PROCESS_INFORMATION pi{};
    BOOL ok = CreateProcessW(nullptr, wcmd.data(), nullptr, nullptr, TRUE,
        CREATE_NO_WINDOW, nullptr, cwd.empty() ? nullptr : cwd.c_str(), &si, &pi);
    CloseHandle(hWrite);
    if (!ok) {
        CloseHandle(hRead);
        return "Error: failed to spawn PowerShell (" + std::to_string(GetLastError()) + ")";
    }

    std::string out;
    char buf[4096];
    DWORD read = 0;
    ULONGLONG start = GetTickCount64();
    while (true) {
        DWORD avail = 0;
        if (PeekNamedPipe(hRead, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
            if (ReadFile(hRead, buf, std::min<DWORD>(avail, sizeof(buf)), &read, nullptr) && read > 0) {
                if (out.size() < 16000) out.append(buf, read);
            }
        } else {
            if (WaitForSingleObject(pi.hProcess, 40) == WAIT_OBJECT_0) {
                while (PeekNamedPipe(hRead, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
                    if (ReadFile(hRead, buf, std::min<DWORD>(avail, sizeof(buf)), &read, nullptr) && read > 0) {
                        if (out.size() < 16000) out.append(buf, read);
                    }
                }
                break;
            }
            if ((int)(GetTickCount64() - start) > timeout_ms) {
                TerminateProcess(pi.hProcess, 1);
                out += "\n[Timed out after " + std::to_string(timeout_ms / 1000) + "s]";
                break;
            }
        }
    }
    DWORD ec = 0;
    GetExitCodeProcess(pi.hProcess, &ec);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    CloseHandle(hRead);
    if (out.empty()) out = "(exit code " + std::to_string(ec) + ", no output)";
    return out;
}

inline std::string url_encode(const std::string& s) {
    std::string out;
    out.reserve(s.size() * 2);
    for (unsigned char c : s) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') out.push_back((char)c);
        else if (c == ' ') out.push_back('+');
        else {
            char b[8];
            std::snprintf(b, sizeof(b), "%%%02X", (unsigned)c);
            out += b;
        }
    }
    return out;
}

inline std::string url_decode(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size()) {
            char h[3] = {s[i + 1], s[i + 2], 0};
            char* endp = nullptr;
            long v = std::strtol(h, &endp, 16);
            if (endp == h + 2) { out.push_back((char)v); i += 2; continue; }
        } else if (s[i] == '+') {
            out.push_back(' '); continue;
        }
        out.push_back(s[i]);
    }
    return out;
}

inline std::string html_to_plain_text(const std::string& html, size_t max_chars = 8000) {
    std::string out;
    out.reserve(std::min(html.size(), max_chars + 256));
    bool in_tag = false;
    bool skip_block = false;
    std::string tag_buf;

    auto to_lower_str = [](std::string x) {
        std::transform(x.begin(), x.end(), x.begin(), [](unsigned char c) { return (char)std::tolower(c); });
        return x;
    };

    for (size_t i = 0; i < html.size() && out.size() < max_chars; ++i) {
        char c = html[i];
        if (c == '<') {
            in_tag = true;
            tag_buf.clear();
            continue;
        }
        if (in_tag) {
            if (c == '>') {
                in_tag = false;
                std::string tl = to_lower_str(tag_buf);
                if (tl.rfind("script", 0) == 0 || tl.rfind("style", 0) == 0 || tl.rfind("noscript", 0) == 0) skip_block = true;
                else if (tl.rfind("/script", 0) == 0 || tl.rfind("/style", 0) == 0 || tl.rfind("/noscript", 0) == 0) skip_block = false;
                else if (!skip_block && (tl.rfind("p", 0) == 0 || tl.rfind("br", 0) == 0 || tl.rfind("div", 0) == 0 || tl.rfind("li", 0) == 0 || tl.rfind("h", 0) == 0 || tl.rfind("/p", 0) == 0)) {
                    if (!out.empty() && out.back() != '\n') out.push_back('\n');
                }
            } else if (tag_buf.size() < 24) {
                tag_buf.push_back(c);
            }
            continue;
        }
        if (skip_block) continue;

        if (c == '&') {
            size_t semi = html.find(';', i);
            if (semi != std::string::npos && semi - i <= 8) {
                std::string ent = html.substr(i + 1, semi - i - 1);
                if (ent == "amp") out.push_back('&');
                else if (ent == "lt") out.push_back('<');
                else if (ent == "gt") out.push_back('>');
                else if (ent == "quot") out.push_back('"');
                else if (ent == "#39" || ent == "apos") out.push_back('\'');
                else if (ent == "nbsp") out.push_back(' ');
                i = semi;
                continue;
            }
        }
        if (c == '\r' || c == '\t') c = ' ';
        if (c == ' ' && !out.empty() && (out.back() == ' ' || out.back() == '\n')) continue;
        if (c == '\n' && out.size() >= 2 && out.back() == '\n' && out[out.size() - 2] == '\n') continue;
        out.push_back(c);
    }
    return out;
}

inline std::string decode_xml_entities(const std::string& in) {
    std::string out;
    out.reserve(in.size());
    for (size_t i = 0; i < in.size(); ++i) {
        if (in[i] == '&') {
            size_t semi = in.find(';', i);
            if (semi != std::string::npos && semi - i <= 8) {
                std::string e = in.substr(i + 1, semi - i - 1);
                if (e == "amp") out.push_back('&');
                else if (e == "lt") out.push_back('<');
                else if (e == "gt") out.push_back('>');
                else if (e == "quot") out.push_back('"');
                else if (e == "apos" || e == "#39") out.push_back('\'');
                else if (e == "nbsp") out.push_back(' ');
                i = semi;
                continue;
            }
        }
        out.push_back(in[i]);
    }
    return out;
}

inline std::string extract_xml_tag(const std::string& block, const std::string& tag) {
    std::string open = "<" + tag;
    std::string close = "</" + tag + ">";
    size_t a = block.find(open);
    if (a == std::string::npos) return {};
    size_t gt = block.find('>', a);
    if (gt == std::string::npos) return {};
    size_t b = block.find(close, gt + 1);
    if (b == std::string::npos) return {};
    std::string inner = block.substr(gt + 1, b - (gt + 1));
    if (inner.rfind("<![CDATA[", 0) == 0) {
        size_t cd = inner.find("]]>");
        if (cd != std::string::npos) inner = inner.substr(9, cd - 9);
    }
    return html_to_plain_text(decode_xml_entities(inner), 320);
}

inline std::string run_web_search(const std::string& query, size_t max_chars = 3200) {
    if (query.empty()) return "Error: empty search query.";

    struct SearchHit { std::string title, url, snippet, source; };
    std::vector<SearchHit> hits;
    auto has_title = [&](const std::string& t) {
        for (const auto& h : hits) if (h.title == t) return true;
        return false;
    };

    std::string q_enc = url_encode(query);

    // 1. DuckDuckGo Instant Answer API (fast instant facts/definitions)
    {
        auto r = http_request("GET", "https://api.duckduckgo.com/?q=" + q_enc + "&format=json&no_html=1&skip_disambig=1", "", 7000);
        Json j;
        if (r.status == 200 && Json::parse(r.body, j) && j.is_object()) {
            std::string abs = j.at("AbstractText").as_str();
            std::string heading = j.at("Heading").as_str();
            std::string url = j.at("AbstractURL").as_str();
            if (!abs.empty()) {
                hits.push_back({heading.empty() ? query : heading, url, abs.substr(0, 360), "Instant"});
            }
            const auto& rel = j.at("RelatedTopics");
            if (rel.is_array()) {
                for (size_t i = 0; i < rel.aval.size() && hits.size() < 3; ++i) {
                    std::string txt = rel.aval[i].at("Text").as_str();
                    std::string fu  = rel.aval[i].at("FirstURL").as_str();
                    if (!txt.empty() && !has_title(txt.substr(0, 80))) {
                        hits.push_back({txt.substr(0, 80), fu, txt.substr(0, 280), "DDG"});
                    }
                }
            }
        }
    }

    // 2. Wikipedia Search API (clean JSON, full snippets, reliable HTTP 200 with compliant UA)
    {
        auto r = http_request("GET", "https://en.wikipedia.org/w/api.php?action=query&list=search&srsearch=" + q_enc + "&format=json&srlimit=4", "", 8000);
        Json j;
        if (r.status == 200 && Json::parse(r.body, j) && j.is_object()) {
            const auto& arr = j.at("query").at("search");
            if (arr.is_array()) {
                for (const auto& item : arr.aval) {
                    std::string title = item.at("title").as_str();
                    std::string snip = html_to_plain_text(item.at("snippet").as_str(), 280);
                    if (!title.empty() && !has_title(title)) {
                        std::string slug = title;
                        std::replace(slug.begin(), slug.end(), ' ', '_');
                        hits.push_back({title, "https://en.wikipedia.org/wiki/" + slug, snip, "Wikipedia"});
                    }
                }
            }
        }
    }

    // 3. Google News RSS (live current web articles & tech news — reliable HTTP 200)
    {
        auto r = http_request("GET", "https://news.google.com/rss/search?q=" + q_enc + "&hl=en-US&gl=US&ceid=US:en", "", 8000);
        if (r.status == 200 && !r.body.empty()) {
            size_t pos = 0;
            int added = 0;
            while (added < 4 && hits.size() < 8) {
                size_t it = r.body.find("<item>", pos);
                if (it == std::string::npos) break;
                size_t end = r.body.find("</item>", it);
                if (end == std::string::npos) break;
                std::string block = r.body.substr(it, end - it);
                std::string title = extract_xml_tag(block, "title");
                std::string link  = extract_xml_tag(block, "link");
                std::string pub   = extract_xml_tag(block, "pubDate");
                if (!title.empty() && !has_title(title)) {
                    hits.push_back({title, link, pub.empty() ? "" : ("Published: " + pub), "News"});
                    ++added;
                }
                pos = end + 7;
            }
        }
    }

    // 4. Bing Web RSS fallback if still sparse
    if (hits.size() < 3) {
        auto r = http_request("GET", "https://www.bing.com/search?q=" + q_enc + "&format=rss", "", 8000);
        if (r.status == 200 && !r.body.empty()) {
            size_t pos = 0;
            int added = 0;
            while (added < 4 && hits.size() < 8) {
                size_t it = r.body.find("<item>", pos);
                if (it == std::string::npos) break;
                size_t end = r.body.find("</item>", it);
                if (end == std::string::npos) break;
                std::string block = r.body.substr(it, end - it);
                std::string title = extract_xml_tag(block, "title");
                std::string link  = extract_xml_tag(block, "link");
                std::string desc  = extract_xml_tag(block, "description");
                if (!title.empty() && !has_title(title)) {
                    hits.push_back({title, link, desc, "Web"});
                    ++added;
                }
                pos = end + 7;
            }
        }
    }

    if (hits.empty()) return "Web search found no results for: " + query;

    std::ostringstream oss;
    oss << "Web search results for \"" << query << "\":\n";
    for (size_t i = 0; i < hits.size(); ++i) {
        oss << (i + 1) << ". [" << hits[i].source << "] " << hits[i].title << "\n";
        if (!hits[i].url.empty()) oss << "   URL: " << hits[i].url << "\n";
        if (!hits[i].snippet.empty()) oss << "   " << hits[i].snippet << "\n";
    }
    std::string out = oss.str();
    if (max_chars > 32 && out.size() > max_chars) {
        out = out.substr(0, max_chars - 16) + "\n...[truncated]";
    }
    return out;
}

inline std::string run_fetch_url(const std::string& url, size_t max_chars = 4800) {
    if (url.rfind("http://", 0) != 0 && url.rfind("https://", 0) != 0) {
        return "Error: URL must start with http:// or https://";
    }
    auto r = http_request("GET", url, "", 12000);
    if (r.status != 200) return "Failed to fetch URL (HTTP " + std::to_string(r.status) + " " + r.error + ").";
    std::string txt = html_to_plain_text(r.body, max_chars);
    if (txt.empty()) return "(Page returned empty readable text)";
    return txt;
}

inline int estimate_prompt_tokens_conservative(const std::string& s) {
    if (s.empty()) return 0;
    return std::max(1, (int)((s.size() * 10 + 32) / 33)); // ~3.3 chars/token for code/URLs/JSON
}

inline int estimate_messages_tokens(const Json& api_msgs) {
    if (!api_msgs.is_array()) return 0;
    int total = 16;
    for (const auto& m : api_msgs.aval) {
        total += estimate_prompt_tokens_conservative(m.at("role").as_str());
        const auto& c = m.at("content");
        if (c.is_array()) {
            for (const auto& part : c.aval) {
                if (part.at("type").as_str() == "image_url") total += 256;
                else total += estimate_prompt_tokens_conservative(part.at("text").as_str());
            }
        } else {
            total += estimate_prompt_tokens_conservative(c.as_str());
        }
        total += 8;
    }
    return total;
}

inline bool fit_messages_to_ctx(Json& api_msgs, int effective_ctx, int reserve_output_tokens = 768) {
    if (!api_msgs.is_array() || api_msgs.aval.empty()) return false;
    int safe_ctx = std::max(512, effective_ctx);
    int reserve = std::min(std::max(128, reserve_output_tokens), safe_ctx / 3);
    int max_in = std::max(256, safe_ctx - reserve);
    if (estimate_messages_tokens(api_msgs) <= max_in) return false;

    bool changed = false;

    // Pass 1: Compress prior <tool_response> messages strictly before the latest message
    for (size_t i = 0; i + 1 < api_msgs.aval.size(); ++i) {
        std::string c = api_msgs.aval[i].at("content").as_str();
        if (c.size() > 260 && c.find("<tool_response") != std::string::npos) {
            api_msgs.aval[i]["content"] = "[Prior tool output compressed to fit context window]";
            changed = true;
        }
    }
    if (estimate_messages_tokens(api_msgs) <= max_in) return changed;

    // Pass 2: Drop oldest non-system messages while keeping system (if any) and at least the final 2 non-system messages
    size_t start_idx = (api_msgs.aval[0].at("role").as_str() == "system") ? 1 : 0;
    int dropped = 0;
    while (estimate_messages_tokens(api_msgs) > max_in && api_msgs.aval.size() > start_idx + 2) {
        api_msgs.aval.erase(api_msgs.aval.begin() + (ptrdiff_t)start_idx);
        ++dropped;
        changed = true;
    }
    if (dropped > 0 && start_idx == 1) {
        std::string sys = api_msgs.aval[0].at("content").as_str();
        const std::string note = "\n[Note: earlier turns trimmed to keep output headroom in active context.]";
        if (sys.find("[Note: earlier turns trimmed") == std::string::npos &&
            estimate_messages_tokens(api_msgs) + estimate_prompt_tokens_conservative(note) <= max_in) {
            api_msgs.aval[0]["content"] = sys + note;
        }
    }
    if (estimate_messages_tokens(api_msgs) <= max_in) return changed;

    // Pass 3: Shrink the longest non-system message down to fit max_in (keeping >=400 chars where possible)
    const std::string suffix = "\n...[truncated to preserve response headroom]";
    for (int iter = 0; iter < 12 && estimate_messages_tokens(api_msgs) > max_in; ++iter) {
        size_t best_idx = api_msgs.aval.size();
        size_t best_len = 0;
        for (size_t i = start_idx; i < api_msgs.aval.size(); ++i) {
            size_t len = api_msgs.aval[i].at("content").as_str().size();
            if (len > best_len) { best_len = len; best_idx = i; }
        }
        if (best_idx == api_msgs.aval.size() || best_len <= 400) break;
        int over_tok = estimate_messages_tokens(api_msgs) - max_in;
        size_t cut_chars = (size_t)std::max(120, over_tok * 4);
        size_t target_len = (best_len > cut_chars + 400) ? (best_len - cut_chars) : 400;
        if (target_len > suffix.size()) target_len -= suffix.size();
        std::string c = api_msgs.aval[best_idx].at("content").as_str();
        api_msgs.aval[best_idx]["content"] = c.substr(0, target_len) + suffix;
        changed = true;
    }

    // Last resort: shrink system prompt tail if still over max_in
    if (start_idx == 1 && estimate_messages_tokens(api_msgs) > max_in) {
        std::string sys = api_msgs.aval[0].at("content").as_str();
        int over_tok = estimate_messages_tokens(api_msgs) - max_in;
        size_t cut_chars = (size_t)std::max(80, over_tok * 4);
        if (sys.size() > 256) {
            size_t target_len = (sys.size() > cut_chars + 256) ? (sys.size() - cut_chars) : 256;
            if (target_len > suffix.size()) target_len -= suffix.size();
            api_msgs.aval[0]["content"] = sys.substr(0, target_len) + suffix;
            changed = true;
        }
    }
    return changed;
}

inline std::string build_hyper_context_instructions(bool hyper_context) {
    if (!hyper_context) return {};
    return "\n\n[HYPER CONTEXT MODE — ULTRA-CONCISE HIGH-SIGNAL MEMORY]\n"
           "Optimize the context window aggressively: answer in as FEW words as possible while still giving complete, accurate, high-quality answers.\n"
           "- Zero greetings, zero filler, zero repeating the user's question, zero fluff.\n"
           "- Give the direct answer, code, or fix immediately.\n"
           "- Use tight bullets or minimal complete code; omit obvious commentary unless asked.\n"
           "- Never sacrifice accuracy or omit critical details.\n";
}

inline std::string build_agent_tool_instructions(
    const Settings& s,
    const std::vector<ModelInfo>& models,
    const AppPaths* paths_opt = nullptr,
    bool is_subagent = false) {

    std::ostringstream oss;
    if (s.web_access_enabled && !is_offline_effective()) {
        oss << "\n\n[HYPER CHAT WEB ACCESS ENABLED]\n"
            << "You can search the live web and read web pages. To call a tool, output EXACTLY:\n"
            << "<tool_call>{\"name\":\"TOOL_NAME\",\"arguments\":{...}}</tool_call>\n"
            << "Available Web Access tools:\n"
            << "- web_search: {\"query\":\"search keywords\"}\n"
            << "- fetch_url: {\"url\":\"https://...\"}\n"
            << "Use web_search when current events, docs, facts, or live web info are needed.\n";
    }
    if (s.mcp_enabled && !s.mcp_servers.empty()) {
        auto mtools = McpToolCache::instance().get_active_tools(s);
        if (!mtools.empty()) {
            oss << "\n\n[MCP TOOLS]\n"
                << "Call via <tool_call>{\"name\":\"TOOL_NAME\",\"arguments\":{...}}</tool_call>:\n";
            for (size_t i = 0; i < mtools.size() && i < 24; ++i) {
                oss << "- " << mtools[i].safe_name << ": " << mtools[i].schema_summary;
                if (!mtools[i].description.empty()) oss << " — " << mtools[i].description;
                oss << "\n";
            }
        }
    }
    if (s.computer_use_enabled) {
        bool closed = (s.computer_use_mode == "closed_turbo" || s.computer_use_mode == "closed_request");
        oss << "\n\n[HYPER CHAT COMPUTER USE ENABLED | Mode: " << s.computer_use_mode << "]\n";
        if (closed) {
            oss << "You may ONLY access files inside workspace: " << s.workspace_dir << "\n";
            if (!s.allowed_files_csv.empty()) oss << "Allowed files: " << s.allowed_files_csv << "\n";
        }
        std::string gbr = detect_git_branch(s.workspace_dir);
        if (!gbr.empty()) {
            oss << "Git branch: " << gbr << "\n";
        }
        oss << "To call a tool, output EXACTLY:\n"
            << "<tool_call>{\"name\":\"TOOL_NAME\",\"arguments\":{...}}</tool_call>\n"
            << "Use \\\\ for Windows backslashes and \\n for newlines inside JSON strings.\n"
            << "Available Computer Use tools:\n"
            << "- read_file: {\"path\":\"...\"}\n"
            << "- write_file: {\"path\":\"...\",\"content\":\"...\"}\n"
            << "- list_dir: {\"path\":\"...\"}\n"
            << "- run_command: {\"command\":\"...\"}\n";
        if (s.code_pager_enabled) {
            oss << "\n[CODE PAGER (LOW-CONTEXT CODING)]\n"
                << "Workflow on large codebases: code_map/code_search -> code_skeleton -> code_zoom -> code_patch. Never rewrite whole files with write_file.\n"
                << "- code_map: {\"path\":\".\",\"max_depth\":3}\n"
                << "- code_skeleton: {\"path\":\"...\"}\n"
                << "- code_zoom: {\"path\":\"...\",\"symbol\":\"...\"} or {\"path\":\"...\",\"start_line\":1,\"end_line\":80}\n"
                << "- code_search: {\"query\":\"...\",\"path\":\".\"}\n"
                << "- code_patch: {\"path\":\"...\",\"search\":\"old\",\"replace\":\"new\"} (or \"edits\":[{\"search\":\"...\",\"replace\":\"...\"}])\n";
        }
        oss << "After outputting a <tool_call>, wait for <tool_response>, then write a concise final reply.\n";
    }
    if (s.skills_enabled && paths_opt) {
        auto sks = list_skill_names(paths_opt->skills_dir);
        if (!sks.empty()) {
            oss << "\n\n[ON-DEMAND SKILLS AVAILABLE]\n"
                << "Installed skills (NOT loaded until requested): ";
            for (size_t i = 0; i < sks.size(); ++i) oss << (i ? ", " : "") << sks[i];
            oss << "\nTo load one skill on demand, call: <tool_call>{\"name\":\"load_skill\",\"arguments\":{\"name\":\"SKILL_NAME\"}}</tool_call>\n";
        }
    }
    if (s.swarming_enabled && !is_subagent) {
        oss << "\n\n[HYPER CHAT SWARMING — LEAD AGENT]\n"
            << "Delegate parallel or staged tasks with spawn_swarm (or spawn_subagent). Workers inherit enabled tools/skills.\n"
            << "Fields: name, role, tier (\"fast\"|\"coder\"|\"smart\"), model (opt), skill (opt), depends_on ([names] for waves), owned_files ([paths]), task.\n"
            << "<tool_call>{\"name\":\"spawn_swarm\",\"arguments\":{\"agents\":[{\"name\":\"Scout\",\"role\":\"Scout\",\"tier\":\"fast\",\"task\":\"Find targets\"},{\"name\":\"Coder\",\"role\":\"Coder\",\"tier\":\"coder\",\"depends_on\":[\"Scout\"],\"owned_files\":[\"src/a.cpp\"],\"task\":\"Implement fix\"}]}}</tool_call>\n";
        if (s.swarm_auto_verify) {
            oss << "For coding tasks, append a final Verifier agent (tier \"smart\") with depends_on pointing to all Coder agents.\n";
        }
        oss << "All waves finish before your next turn. Review outputs and answer directly—never say you are waiting.\n";
    }
    return oss.str();
}

struct SwarmTaskSpec {
    std::string name;
    std::string role;
    std::string model;
    std::string tier; // fast | coder | smart
    std::string skill;
    std::string task;
    std::vector<std::string> depends_on;
    std::vector<std::string> owned_files;
};

inline double parse_model_billions(const ModelInfo& m) {
    std::string b = m.size_badge;
    std::transform(b.begin(), b.end(), b.begin(), [](unsigned char c) { return (char)std::toupper(c); });
    std::string num;
    bool seen_dot = false;
    for (char c : b) {
        if (std::isdigit((unsigned char)c)) num.push_back(c);
        else if (c == '.' && !seen_dot) { num.push_back(c); seen_dot = true; }
    }
    if (!num.empty()) {
        try { return std::stod(num); } catch (...) {}
    }
    return (m.size_mb > 0.0) ? (m.size_mb / 600.0) : 4.0;
}

inline std::string resolve_swarm_model(
    const SwarmTaskSpec& sp,
    const Settings& s,
    const std::vector<ModelInfo>& models) {

    if (s.swarm_mode == "quality") return s.target_model;
    if (models.empty()) return sp.model.empty() ? s.target_model : sp.model;

    auto model_exists = [&](const std::string& fn) {
        for (const auto& m : models) if (m.filename == fn) return true;
        return false;
    };

    std::string eff_tier;
    if (s.swarm_mode == "speed") {
        eff_tier = "fast";
    } else if (!sp.tier.empty()) {
        eff_tier = cp_to_lower(cp_trim(sp.tier));
    } else if (!sp.model.empty() && model_exists(sp.model)) {
        return sp.model;
    } else {
        eff_tier = "fast";
    }

    if (eff_tier == "smart") return s.target_model;

    if (eff_tier == "coder") {
        std::string best_coder;
        double best_coder_b = -1.0;
        for (const auto& m : models) {
            std::string low = cp_to_lower(m.filename);
            if (low.find("coder") != std::string::npos) {
                double b = parse_model_billions(m);
                if (best_coder.empty() || (m.fit_level == 0 && b > best_coder_b)) {
                    best_coder = m.filename;
                    best_coder_b = b;
                }
            }
        }
        if (!best_coder.empty()) return best_coder;
        std::string best_mid;
        double best_mid_b = 0.0;
        for (const auto& m : models) {
            double b = parse_model_billions(m);
            if (b >= 4.0 && b <= 8.0 && b >= best_mid_b) {
                best_mid = m.filename;
                best_mid_b = b;
            }
        }
        return best_mid.empty() ? s.target_model : best_mid;
    }

    // "fast": smallest installed model between 0.8B and 3.0B (fallback: smallest installed)
    std::string best_fast;
    double best_fast_b = 1e9;
    std::string smallest_any;
    double smallest_any_b = 1e9;
    for (const auto& m : models) {
        double b = parse_model_billions(m);
        if (b < smallest_any_b) { smallest_any_b = b; smallest_any = m.filename; }
        if (b >= 0.8 && b <= 3.0 && b < best_fast_b) { best_fast_b = b; best_fast = m.filename; }
    }
    if (!best_fast.empty()) return best_fast;
    return smallest_any.empty() ? s.target_model : smallest_any;
}

// Kahn's topological wave layering (falls back to flat wave if cycle detected)
inline std::vector<std::vector<size_t>> build_swarm_waves(const std::vector<SwarmTaskSpec>& specs) {
    size_t n = specs.size();
    std::vector<std::vector<size_t>> waves;
    if (n == 0) return waves;

    std::unordered_map<std::string, size_t> name_to_idx;
    for (size_t i = 0; i < n; ++i) {
        if (!specs[i].name.empty()) name_to_idx[cp_to_lower(cp_trim(specs[i].name))] = i;
    }

    std::vector<int> indeg(n, 0);
    std::vector<std::vector<size_t>> adj(n);
    for (size_t i = 0; i < n; ++i) {
        std::unordered_set<size_t> seen_dep;
        for (const auto& dep : specs[i].depends_on) {
            auto it = name_to_idx.find(cp_to_lower(cp_trim(dep)));
            if (it == name_to_idx.end() || it->second == i) continue;
            if (seen_dep.insert(it->second).second) {
                adj[it->second].push_back(i);
                ++indeg[i];
            }
        }
    }

    std::vector<bool> scheduled(n, false);
    size_t done_count = 0;
    while (done_count < n) {
        std::vector<size_t> wave;
        for (size_t i = 0; i < n; ++i) {
            if (!scheduled[i] && indeg[i] == 0) wave.push_back(i);
        }
        if (wave.empty()) {
            // Cycle fallback: schedule remaining nodes together so nothing ever hangs
            for (size_t i = 0; i < n; ++i) {
                if (!scheduled[i]) wave.push_back(i);
            }
        }
        for (size_t u : wave) {
            scheduled[u] = true;
            ++done_count;
            for (size_t v : adj[u]) {
                if (indeg[v] > 0) --indeg[v];
            }
        }
        waves.push_back(std::move(wave));
    }
    return waves;
}

struct SwarmBlackboardEntry {
    std::string worker_name;
    int wave = 1;
    std::string status;
    std::vector<std::string> files_changed;
    std::string summary;
};

struct SwarmBlackboard {
    mutable std::mutex mu;
    std::vector<SwarmBlackboardEntry> entries;

    void record(SwarmBlackboardEntry e) {
        std::lock_guard<std::mutex> lk(mu);
        entries.push_back(std::move(e));
    }

    std::string render_block(int max_tokens = 350) const {
        std::lock_guard<std::mutex> lk(mu);
        if (entries.empty()) return {};
        std::string out = "<swarm_blackboard>\n";
        for (const auto& e : entries) {
            std::string sum = cp_collapse_ws(e.summary, 150);
            std::string line = "- [W" + std::to_string(e.wave) + "] " + e.worker_name + " (" + e.status + ")";
            if (!e.files_changed.empty()) {
                line += " files: ";
                for (size_t i = 0; i < e.files_changed.size() && i < 4; ++i) {
                    if (i > 0) line += ", ";
                    line += wide_to_utf8(fs::path(utf8_to_wide(e.files_changed[i])).filename().wstring());
                }
            }
            if (!sum.empty()) line += " — " + sum;
            line += "\n";
            if (estimate_tokens(out + line + "</swarm_blackboard>\n") > max_tokens) {
                out += "...(older entries trimmed)\n";
                break;
            }
            out += line;
        }
        out += "</swarm_blackboard>";
        return out;
    }
};

struct SwarmWriteGuard {
    std::mutex map_mu;
    std::unordered_map<std::wstring, std::shared_ptr<std::mutex>> file_mutexes;
    std::unordered_map<std::wstring, std::pair<int, std::string>> wave_writers; // key -> {wave, worker}

    static std::wstring normalize_key(const fs::path& p) {
        std::error_code ec;
        std::wstring k = fs::weakly_canonical(p, ec).wstring();
        std::transform(k.begin(), k.end(), k.begin(), ::towlower);
        return k;
    }

    std::shared_ptr<std::mutex> get_file_mutex(const fs::path& p) {
        std::wstring key = normalize_key(p);
        std::lock_guard<std::mutex> lk(map_mu);
        auto& m = file_mutexes[key];
        if (!m) m = std::make_shared<std::mutex>();
        return m;
    }

    bool check_and_claim(const fs::path& p, int wave_num, const std::string& worker_name, std::string& conflict_out) {
        std::wstring key = normalize_key(p);
        std::lock_guard<std::mutex> lk(map_mu);
        auto it = wave_writers.find(key);
        if (it != wave_writers.end() && it->second.first == wave_num && it->second.second != worker_name) {
            conflict_out = "File already modified by " + it->second.second
                         + " in this wave; report needed changes in your summary for Lead to merge.";
            return false;
        }
        wave_writers[key] = {wave_num, worker_name};
        return true;
    }
};

// Compact 1-line receipt for multi-turn observation masking (preserves context window)
inline std::string make_masked_tool_receipt(
    const std::string& name,
    const Json& args,
    const std::string& status,
    const std::string& output) {

    std::string brief_arg;
    for (const char* k : {"path", "symbol", "query", "command", "url", "name"}) {
        if (args.contains(k) && args.at(k).is_string()) {
            std::string v = args.at(k).as_str();
            if (!v.empty()) {
                if (!brief_arg.empty()) brief_arg += ", ";
                brief_arg += v;
                if (k == std::string("path") && args.contains("symbol")) continue;
                break;
            }
        }
    }
    if (brief_arg.size() > 60) brief_arg = brief_arg.substr(0, 57) + "...";

    std::string first_line;
    std::istringstream iss(output);
    while (std::getline(iss, first_line)) {
        first_line = cp_trim(first_line);
        if (!first_line.empty()) break;
    }
    if (first_line.size() > 90) first_line = first_line.substr(0, 87) + "...";

    std::string out = "[Masked prior tool output: " + name + "(" + brief_arg + ") [" + status + "]";
    if (!first_line.empty()) out += " — " + first_line;
    out += "]";
    return out;
}

inline std::string execute_tool_call(
    const ParsedToolCall& tc,
    const Settings& s,
    const AppPaths& paths,
    const HardwareProfile& hw,
    LlamaEngineManager& engine,
    ReviewGate& review_gate,
    std::atomic<bool>& cancel_flag,
    const std::function<void()>& notify_ui,
    std::vector<SwarmWorkerResult>& swarm_out,
    std::string& status_out,
    const std::string& requester = "Lead Agent",
    const std::string& requester_model = "",
    SwarmWriteGuard* write_guard = nullptr,
    int current_wave = 0,
    std::vector<std::string>* files_changed_out = nullptr) {

    status_out = "done";

    // --- ON-DEMAND SKILL LOADER (Strictly reads ONLY the requested skill!) ---
    if (tc.name == "load_skill") {
        if (!s.skills_enabled) { status_out = "denied"; return "Skills are disabled in Settings -> Agent & Tools."; }
        std::string sname = tc.args.at("name").as_str();
        if (!sname.empty() && sname[0] == '/') sname.erase(sname.begin());
        std::string body = load_skill_on_demand(paths.skills_dir, sname);
        if (body.empty()) { status_out = "error"; return "Skill not found: " + sname; }
        return "[Loaded Skill: /" + sname + "]\n" + body;
    }

    // --- WEB ACCESS TOOLS ---
    if (tc.name == "web_search") {
        if (!s.web_access_enabled) { status_out = "denied"; return "Web Access is disabled in Settings -> MCP."; }
        if (is_offline_effective()) { status_out = "offline"; return "Offline mode: web search is unavailable without internet. Answer using local knowledge or local workspace tools."; }
        int eff_ctx = engine.current_active_ctx(paths, s, hw);
        return run_web_search(tc.args.at("query").as_str(), eff_ctx <= 4096 ? 2000 : 3200);
    }
    if (tc.name == "fetch_url") {
        if (!s.web_access_enabled) { status_out = "denied"; return "Web Access is disabled in Settings -> MCP."; }
        if (is_offline_effective()) { status_out = "offline"; return "Offline mode: web fetching is unavailable without internet."; }
        int eff_ctx = engine.current_active_ctx(paths, s, hw);
        return run_fetch_url(tc.args.at("url").as_str(), eff_ctx <= 4096 ? 2600 : 4800);
    }

    // --- MCP TOOLS ---
    if (tc.name.rfind("mcp_", 0) == 0) {
        if (!s.mcp_enabled) { status_out = "denied"; return "MCP is disabled in Settings -> MCP."; }
        McpServerConfig srv;
        std::string real_tool;
        if (!McpToolCache::instance().resolve_tool(s, tc.name, srv, real_tool)) {
            for (const auto& mc : s.mcp_servers) {
                if (!mc.enabled) continue;
                std::vector<McpToolDef> ts;
                std::string lerr;
                if (mcp_list_tools(mc, ts, lerr)) {
                    McpToolCache::instance().set_server_tools(mc.name, ts, "OK (" + std::to_string(ts.size()) + " tools)");
                }
            }
            if (!McpToolCache::instance().resolve_tool(s, tc.name, srv, real_tool)) {
                status_out = "error";
                return "MCP tool not found: " + tc.name + " (click Test in Settings -> MCP to refresh tool list).";
            }
        }
        bool need_rev = s.computer_use_enabled && (s.computer_use_mode == "request_review" || s.computer_use_mode == "closed_request");
        if (need_rev) {
            std::string who_mcp = requester.empty() ? "Lead Agent" : requester;
            std::string wm_mcp = requester_model.empty() ? s.target_model : requester_model;
            if (!review_gate.request_approval(who_mcp, wm_mcp, tc.name, who_mcp + " wants to call MCP tool " + real_tool,
                "Server: " + srv.name + "\nArgs: " + tc.raw_args, notify_ui, cancel_flag)) {
                status_out = "denied";
                return "User DENIED MCP tool call " + tc.name + ".";
            }
        }
        std::string merr;
        std::string mres = mcp_call_tool(srv, real_tool, tc.args, merr);
        if (!merr.empty() && mres.empty()) { status_out = "error"; return "MCP error: " + merr; }
        return mres;
    }

    // --- COMPUTER USE TOOLS ---
    if (!s.computer_use_enabled) {
        status_out = "denied";
        return "Computer Use is disabled in Settings.";
    }

    bool closed = (s.computer_use_mode == "closed_turbo" || s.computer_use_mode == "closed_request");
    bool need_review = (s.computer_use_mode == "request_review" || s.computer_use_mode == "closed_request");
    std::string who = requester.empty() ? "Lead Agent" : requester;
    std::string who_model = requester_model.empty() ? s.target_model : requester_model;

    auto resolve_path = [&](const std::string& raw, fs::path& out, std::string& err) -> bool {
        if (closed) return is_path_allowed_in_closed_mode(s, raw, out, err);
        std::error_code ec;
        fs::path p(utf8_to_wide(raw));
        if (p.is_relative() && !s.workspace_dir.empty()) p = fs::path(utf8_to_wide(s.workspace_dir)) / p;
        out = fs::weakly_canonical(p, ec);
        return true;
    };

    if (tc.name == "read_file") {
        fs::path target; std::string err;
        std::string raw = tc.args.at("path").as_str();
        if (!resolve_path(raw, target, err)) { status_out = "denied"; return err; }
        std::string target_utf8 = wide_to_utf8(target.wstring());
        if (need_review) {
            std::string hl = who + " wants to access " + target_utf8;
            if (!review_gate.request_approval(who, who_model, "read_file", hl, "Read file:\n" + target_utf8, notify_ui, cancel_flag)) {
                status_out = "denied";
                return "User DENIED read_file on " + target_utf8 + ". Do NOT retry this read. Acknowledge politely and ask how to proceed.";
            }
        }
        std::string txt = read_text_file(target);
        if (txt.empty() && !fs::exists(target)) { status_out = "error"; return "File not found: " + target_utf8; }
        if (txt.empty()) return "(File exists and is empty: 0 bytes)";
        if (s.code_pager_enabled) {
            int line_count = 1 + (int)std::count(txt.begin(), txt.end(), '\n');
            if (line_count > 150 || txt.size() > 4500) {
                return code_pager_skeleton(target, code_pager_budget(s))
                     + "\n\n[Code Pager Guard: " + std::to_string(line_count) + " lines ("
                     + std::to_string(txt.size()) + " chars). Returned L1 skeleton — use code_zoom on a symbol or line range.]";
            }
        }
        if (txt.size() > 16000) txt = txt.substr(0, 16000) + "\n...[truncated]";
        return txt;
    }

    if (tc.name == "list_dir") {
        fs::path target; std::string err;
        std::string raw = tc.args.at("path").as_str(".");
        if (!resolve_path(raw, target, err)) { status_out = "denied"; return err; }
        std::string target_utf8 = wide_to_utf8(target.wstring());
        if (need_review) {
            std::string hl = who + " wants to access " + target_utf8;
            if (!review_gate.request_approval(who, who_model, "list_dir", hl, "Browse directory:\n" + target_utf8, notify_ui, cancel_flag)) {
                status_out = "denied";
                return "User DENIED list_dir on " + target_utf8 + ". Do NOT retry. Acknowledge politely and ask how to proceed.";
            }
        }
        std::error_code ec;
        if (!fs::exists(target, ec) || !fs::is_directory(target, ec)) {
            status_out = "error"; return "Not a directory: " + target_utf8;
        }
        std::ostringstream oss;
        int count = 0;
        for (const auto& entry : fs::directory_iterator(target, ec)) {
            oss << (entry.is_directory() ? "[DIR]  " : "[FILE] ") << wide_to_utf8(entry.path().filename().wstring()) << "\n";
            if (++count >= 120) { oss << "...(truncated)\n"; break; }
        }
        return oss.str();
    }

    if (tc.name == "write_file") {
        fs::path target; std::string err;
        std::string raw = tc.args.at("path").as_str();
        std::string content = tc.args.at("content").as_str();
        if (!resolve_path(raw, target, err)) { status_out = "denied"; return err; }
        std::string target_utf8 = wide_to_utf8(target.wstring());
        if (need_review) {
            std::string hl = who + " wants to write " + target_utf8;
            std::string desc = "Write " + std::to_string(content.size()) + " bytes to:\n" + target_utf8;
            if (!review_gate.request_approval(who, who_model, "write_file", hl, desc, notify_ui, cancel_flag)) {
                status_out = "denied";
                return "User DENIED write_file to " + target_utf8 + ". Do NOT retry writing. Acknowledge the refusal concisely and ask what they would like instead.";
            }
        }
        std::shared_ptr<std::mutex> fmu = write_guard ? write_guard->get_file_mutex(target) : nullptr;
        std::unique_lock<std::mutex> flk;
        if (fmu) flk = std::unique_lock<std::mutex>(*fmu);
        if (write_guard) {
            std::string conflict;
            if (!write_guard->check_and_claim(target, current_wave, who, conflict)) {
                status_out = "conflict";
                return conflict;
            }
        }
        if (!write_text_file(target, content)) { status_out = "error"; return "Failed to write file: " + target_utf8; }
        code_pager_cache().invalidate(target);
        if (files_changed_out && std::find(files_changed_out->begin(), files_changed_out->end(), target_utf8) == files_changed_out->end()) {
            files_changed_out->push_back(target_utf8);
        }
        return "Wrote " + std::to_string(content.size()) + " bytes to " + target_utf8;
    }

    if (tc.name == "run_command") {
        std::string cmd = tc.args.at("command").as_str();
        if (closed) {
            if (cmd.find("..") != std::string::npos) {
                status_out = "denied";
                return "Blocked by Closed mode: '..' traversal is not permitted in commands.";
            }
        }
        if (need_review) {
            std::string hl = who + " wants to run a command";
            if (!review_gate.request_approval(who, who_model, "run_command", hl, "PowerShell:\n" + cmd, notify_ui, cancel_flag)) {
                status_out = "denied";
                return "User DENIED run_command. Do NOT retry running it. Acknowledge politely and suggest an alternative.";
            }
        }
        fs::path cwd = s.workspace_dir.empty() ? paths.app_dir : fs::path(utf8_to_wide(s.workspace_dir));
        return run_shell_capture(cmd, cwd);
    }

    // --- CODE PAGER (LOW-CONTEXT CODING) TOOLS ---
    if (tc.name == "code_map" || tc.name == "code_skeleton" || tc.name == "code_zoom" ||
        tc.name == "code_search" || tc.name == "code_patch") {
        if (!s.code_pager_enabled) {
            status_out = "denied";
            return "Code Pager is disabled in Settings -> Agent & Tools.";
        }
        fs::path target; std::string err;
        std::string raw_path = tc.args.at("path").as_str((tc.name == "code_map" || tc.name == "code_search") ? "." : "");
        if (raw_path.empty()) { status_out = "error"; return "Error: missing 'path' argument."; }
        if (!resolve_path(raw_path, target, err)) { status_out = "denied"; return err; }
        std::string target_utf8 = wide_to_utf8(target.wstring());
        int budget = code_pager_budget(s);

        if (tc.name == "code_map") {
            if (need_review) {
                std::string hl = who + " wants to inspect repo map of " + target_utf8;
                if (!review_gate.request_approval(who, who_model, "code_map", hl, "Map directory:\n" + target_utf8, notify_ui, cancel_flag)) {
                    status_out = "denied";
                    return "User DENIED code_map on " + target_utf8 + ". Do NOT retry.";
                }
            }
            int max_depth = tc.args.at("max_depth").as_int(3);
            return code_pager_map(target, max_depth, budget);
        }
        if (tc.name == "code_skeleton") {
            if (need_review) {
                std::string hl = who + " wants to read skeleton of " + target_utf8;
                if (!review_gate.request_approval(who, who_model, "code_skeleton", hl, "Skeletonize file:\n" + target_utf8, notify_ui, cancel_flag)) {
                    status_out = "denied";
                    return "User DENIED code_skeleton on " + target_utf8 + ". Do NOT retry.";
                }
            }
            return code_pager_skeleton(target, budget);
        }
        if (tc.name == "code_zoom") {
            std::string sym = tc.args.at("symbol").as_str();
            int sl = tc.args.at("start_line").as_int(0);
            int el = tc.args.at("end_line").as_int(0);
            if (need_review) {
                std::string detail = sym.empty()
                    ? ("Zoom lines L" + std::to_string(sl) + "-L" + std::to_string(el) + " in:\n" + target_utf8)
                    : ("Zoom symbol '" + sym + "' in:\n" + target_utf8);
                std::string hl = who + " wants to zoom into " + target_utf8;
                if (!review_gate.request_approval(who, who_model, "code_zoom", hl, detail, notify_ui, cancel_flag)) {
                    status_out = "denied";
                    return "User DENIED code_zoom on " + target_utf8 + ". Do NOT retry.";
                }
            }
            return code_pager_zoom(target, sym, sl, el, budget);
        }
        if (tc.name == "code_search") {
            std::string q = tc.args.at("query").as_str();
            if (need_review) {
                std::string hl = who + " wants to search code in " + target_utf8;
                if (!review_gate.request_approval(who, who_model, "code_search", hl, "Search \"" + q + "\" in:\n" + target_utf8, notify_ui, cancel_flag)) {
                    status_out = "denied";
                    return "User DENIED code_search on " + target_utf8 + ". Do NOT retry.";
                }
            }
            return code_pager_search(target, q, budget);
        }
        // code_patch (surgical write approval!)
        std::string srch = tc.args.at("search").as_str();
        std::string repl = tc.args.at("replace").as_str();
        const Json& edits_arr = tc.args.at("edits");
        if (need_review) {
            std::string desc;
            if (edits_arr.is_array() && !edits_arr.aval.empty()) {
                desc = "Apply " + std::to_string(edits_arr.aval.size()) + " surgical edit(s) to:\n" + target_utf8;
            } else {
                desc = "Patch " + target_utf8 + "\n- " + cp_collapse_ws(srch, 80) + "\n+ " + cp_collapse_ws(repl, 80);
            }
            std::string hl = who + " wants to patch " + target_utf8;
            if (!review_gate.request_approval(who, who_model, "code_patch", hl, desc, notify_ui, cancel_flag)) {
                status_out = "denied";
                return "User DENIED code_patch on " + target_utf8 + ". Do NOT retry patching.";
            }
        }
        std::shared_ptr<std::mutex> fmu = write_guard ? write_guard->get_file_mutex(target) : nullptr;
        std::unique_lock<std::mutex> flk;
        if (fmu) flk = std::unique_lock<std::mutex>(*fmu);
        if (write_guard) {
            std::string conflict;
            if (!write_guard->check_and_claim(target, current_wave, who, conflict)) {
                status_out = "conflict";
                return conflict;
            }
        }
        std::string pres = code_pager_patch(target, srch, repl, edits_arr, status_out);
        if (status_out == "done" && files_changed_out &&
            std::find(files_changed_out->begin(), files_changed_out->end(), target_utf8) == files_changed_out->end()) {
            files_changed_out->push_back(target_utf8);
        }
        return pres;
    }

    status_out = "error";
    return "Unknown tool: " + tc.name;
}

// Swarm v2 Batch Orchestrator: DAG waves, tier routing, shared KV prefix, blackboard,
// parallel file write guard, live SSE streaming, duplicate-call loop breaker, and Lead budget cap.
inline std::vector<std::string> execute_swarm_batch(
    const std::vector<SwarmTaskSpec>& specs,
    const Settings& s,
    const AppPaths& paths,
    const HardwareProfile& hw,
    const std::vector<ModelInfo>& models,
    LlamaEngineManager& engine,
    ReviewGate& review_gate,
    std::atomic<bool>& cancel_flag,
    std::mutex& ui_sync_mu,
    std::vector<SwarmWorkerResult>& swarm_out,
    const std::function<void()>& notify_ui,
    const std::function<void()>& notify_review) {

    std::vector<std::string> outputs(specs.size());
    if (specs.empty()) return outputs;
    if (!s.swarming_enabled) {
        for (auto& o : outputs) o = "Swarming is disabled in Settings.";
        return outputs;
    }

    auto waves = build_swarm_waves(specs);
    std::vector<std::string> resolved_models(specs.size());
    std::vector<int> task_wave(specs.size(), 1);
    for (size_t i = 0; i < specs.size(); ++i) {
        resolved_models[i] = resolve_swarm_model(specs[i], s, models);
    }
    for (size_t wi = 0; wi < waves.size(); ++wi) {
        for (size_t idx : waves[wi]) task_wave[idx] = (int)wi + 1;
    }

    // Pre-compute max concurrent slots needed per model across all waves (zero mid-swarm re-swaps!)
    std::unordered_map<std::string, int> max_slots_per_model;
    for (const auto& wave : waves) {
        std::unordered_map<std::string, int> counts;
        for (size_t idx : wave) ++counts[resolved_models[idx]];
        for (const auto& kv : counts) {
            int capped = std::clamp(kv.second, 1, std::clamp(s.swarm_max_workers, 1, 4));
            max_slots_per_model[kv.first] = std::max(max_slots_per_model[kv.first], capped);
        }
    }

    size_t base_idx = 0;
    {
        std::lock_guard<std::mutex> lk(ui_sync_mu);
        base_idx = swarm_out.size();
        for (size_t i = 0; i < specs.size(); ++i) {
            SwarmWorkerResult wr;
            wr.name = specs[i].name.empty() ? ("Agent-" + std::to_string(base_idx + i + 1)) : specs[i].name;
            wr.role = specs[i].role.empty() ? "Sub-Agent" : specs[i].role;
            wr.model = resolved_models[i];
            wr.skill = specs[i].skill;
            wr.task = specs[i].task;
            wr.wave = task_wave[i];
            wr.status = (task_wave[i] == 1) ? "running" : "queued";
            swarm_out.push_back(std::move(wr));
        }
    }
    if (notify_ui) notify_ui();

    // Byte-identical shared KV-cache prefix placed FIRST in every worker's system prompt!
    std::string shared_worker_prefix =
        "[HYPER CHAT SWARM WORKER PROTOCOL]\n"
        "You are a focused Swarm sub-agent reporting to the Lead Agent. Complete your assigned task thoroughly and concisely using enabled tools.\n"
        "Do NOT repeat identical failing tool calls. When done, write a clear summary with exact file paths, changes, or findings."
        + build_agent_tool_instructions(s, models, &paths, true);

    SwarmBlackboard blackboard;
    SwarmWriteGuard write_guard;
    std::vector<std::string> raw_worker_texts(specs.size());
    std::vector<std::string> pool_notes(specs.size());
    std::vector<std::string> worker_statuses(specs.size(), "done");
    std::vector<std::vector<std::string>> worker_files(specs.size());
    std::vector<std::vector<ToolCallEvent>> worker_tools(specs.size());

    int per_slot_ctx = LlamaEngineManager::swarm_per_slot_ctx(s);
    int worker_timeout_ms = std::clamp(s.swarm_worker_timeout_sec, 15, 600) * 1000;
    bool swapped_main_any = false;

    for (size_t wi = 0; wi < waves.size() && !cancel_flag.load(); ++wi) {
        int wave_num = (int)wi + 1;
        std::string bb_block = (wi > 0) ? blackboard.render_block(350) : "";

        // Mark current wave workers as running
        {
            std::lock_guard<std::mutex> lk(ui_sync_mu);
            for (size_t gi : waves[wi]) swarm_out[base_idx + gi].status = "running";
        }
        if (notify_ui) notify_ui();

        // Group current wave by resolved model
        std::vector<std::string> wave_models;
        for (size_t gi : waves[wi]) {
            if (std::find(wave_models.begin(), wave_models.end(), resolved_models[gi]) == wave_models.end()) {
                wave_models.push_back(resolved_models[gi]);
            }
        }

        for (const auto& model_name : wave_models) {
            if (cancel_flag.load()) break;
            std::vector<size_t> group_indices;
            for (size_t gi : waves[wi]) {
                if (resolved_models[gi] == model_name) group_indices.push_back(gi);
            }

            int slots = max_slots_per_model[model_name];
            bool swapped_main = false;
            std::string pool_note;
            int port = engine.acquire_swarm_batch_port(paths, s, hw, model_name, slots, swapped_main, pool_note, &cancel_flag);
            if (swapped_main) swapped_main_any = true;
            if (cancel_flag.load()) break;
            engine.touch_worker_activity();

            std::vector<std::thread> threads;
            for (size_t gi : group_indices) {
                threads.emplace_back([&, gi, port, pool_note, wave_num, bb_block]() {
                    if (cancel_flag.load()) return;
                    const auto& sp = specs[gi];
                    std::string wname = sp.name.empty() ? ("Agent-" + std::to_string(base_idx + gi + 1)) : sp.name;
                    std::string wrole = sp.role.empty() ? "Sub-Agent" : sp.role;
                    std::string wmodel = resolved_models[gi];
                    pool_notes[gi] = pool_note;

                    // Shared prefix FIRST for KV-cache reuse across all parallel slots!
                    std::string wsys = shared_worker_prefix;
                    wsys += "\n\n[WORKER IDENTITY]\nName: " + wname + " | Role: " + wrole + " | Wave: " + std::to_string(wave_num);
                    if (!sp.owned_files.empty()) {
                        wsys += "\nOwned files (prefer editing only these): ";
                        for (size_t oi = 0; oi < sp.owned_files.size(); ++oi) {
                            if (oi) wsys += ", ";
                            wsys += sp.owned_files[oi];
                        }
                    }
                    if (s.skills_enabled && !sp.skill.empty()) {
                        std::string sk_name = sp.skill;
                        if (!sk_name.empty() && sk_name[0] == '/') sk_name.erase(sk_name.begin());
                        std::string sk_body = load_skill_on_demand(paths.skills_dir, sk_name);
                        if (!sk_body.empty()) wsys += "\n\n[ASSIGNED SKILL: /" + sk_name + "]\n" + sk_body;
                    }
                    if (!bb_block.empty()) wsys += "\n\n" + bb_block;

                    Json msgs = Json::array();
                    Json sys_m = Json::object(); sys_m["role"] = "system"; sys_m["content"] = wsys;
                    msgs.push_back(std::move(sys_m));
                    Json usr_m = Json::object(); usr_m["role"] = "user"; usr_m["content"] = sp.task;
                    msgs.push_back(std::move(usr_m));

                    bool has_tools = (s.computer_use_enabled || s.web_access_enabled || s.skills_enabled);
                    int max_wturns = has_tools ? (s.code_pager_enabled ? 10 : 5) : 1;
                    auto worker_t0 = std::chrono::steady_clock::now();
                    std::string worker_reasoning;
                    std::string final_reply;
                    std::string last_err;
                    std::string prev_call_sig;
                    bool dup_loop_hit = false;
                    double last_tps = 0.0;
                    std::vector<SwarmWorkerResult> dummy_swarm;
                    std::vector<ToolCallEvent> wtools;
                    std::vector<std::string> files_changed;
                    std::vector<std::pair<size_t, std::string>> w_mask_entries;

                    auto stream_worker_turn = [&](const Json& cur_msgs, std::string& turn_raw_out, std::string& turn_reason_out) -> bool {
                        turn_raw_out.clear();
                        turn_reason_out.clear();
                        int prompt_est = estimate_tokens(cur_msgs.dump());
                        int dyn_max_tok = std::max(512, per_slot_ctx - prompt_est - 128);
                        bool allow_think = (s.reasoning_effort != "off");
                        int think_budget = allow_think ? std::min(512, std::max(128, per_slot_ctx / 6)) : 0;

                        Json req = Json::object();
                        req["messages"] = cur_msgs;
                        req["temperature"] = 0.45;
                        req["max_tokens"] = dyn_max_tok;
                        req["stream"] = true;
                        req["cache_prompt"] = true;
                        Json so = Json::object(); so["include_usage"] = true;
                        req["stream_options"] = std::move(so);
                        Json ckw = Json::object(); ckw["enable_thinking"] = allow_think;
                        req["chat_template_kwargs"] = std::move(ckw);
                        req["reasoning_budget_tokens"] = think_budget;

                        ULONGLONG last_ui = 0;
                        bool ok = http_stream_sse(
                            engine.base_url(port) + "/v1/chat/completions",
                            req.dump(),
                            cancel_flag,
                            [&](const StreamChunk& sc) {
                                if (!sc.error.empty()) last_err = sc.error;
                                if (!sc.reasoning_delta.empty()) turn_reason_out += sc.reasoning_delta;
                                if (!sc.content_delta.empty()) turn_raw_out += sc.content_delta;
                                if (sc.timings.is_object()) {
                                    last_tps = sc.timings.at("predicted_per_second").as_double(last_tps);
                                }
                                ULONGLONG now = GetTickCount64();
                                if (sc.done || now - last_ui >= 150) {
                                    last_ui = now;
                                    std::string ith, clean_live;
                                    extract_inline_think(turn_raw_out, ith, clean_live);
                                    std::string vis_live = strip_xml_tool_calls(clean_live);
                                    std::string preview = final_reply;
                                    if (!vis_live.empty()) {
                                        if (!preview.empty()) preview += "\n\n";
                                        preview += vis_live;
                                    }
                                    std::string live_reason = worker_reasoning;
                                    std::string cur_r = turn_reason_out;
                                    if (!ith.empty()) {
                                        if (!cur_r.empty()) cur_r += "\n";
                                        cur_r += ith;
                                    }
                                    if (!cur_r.empty()) {
                                        if (!live_reason.empty()) live_reason += "\n\n";
                                        live_reason += cur_r;
                                    }
                                    double el = std::chrono::duration<double>(std::chrono::steady_clock::now() - worker_t0).count();
                                    {
                                        std::lock_guard<std::mutex> lk(ui_sync_mu);
                                        auto& wr = swarm_out[base_idx + gi];
                                        wr.tps = last_tps;
                                        wr.elapsed = el;
                                        if (!live_reason.empty()) wr.reasoning = live_reason;
                                        if (!preview.empty()) wr.output = preview;
                                    }
                                    if (notify_ui) notify_ui();
                                }
                            },
                            worker_timeout_ms);
                        engine.touch_worker_activity();
                        return ok;
                    };

                    for (int wt = 0; wt < max_wturns && !cancel_flag.load(); ++wt) {
                        if ((s.code_pager_auto_mask || s.hyper_context) && w_mask_entries.size() >= 2) {
                            for (size_t mi = 0; mi + 1 < w_mask_entries.size(); ++mi) {
                                size_t idx_m = w_mask_entries[mi].first;
                                if (idx_m < msgs.aval.size()) msgs.aval[idx_m]["content"] = w_mask_entries[mi].second;
                            }
                        }

                        std::string raw_reply, turn_reason;
                        if (!stream_worker_turn(msgs, raw_reply, turn_reason)) {
                            if (last_err.empty()) last_err = "SSE stream failed";
                            break;
                        }

                        std::string ith, clean_reply;
                        extract_inline_think(raw_reply, ith, clean_reply);
                        if (!ith.empty()) {
                            if (!turn_reason.empty()) turn_reason += "\n";
                            turn_reason += ith;
                        }
                        if (!turn_reason.empty()) {
                            if (!worker_reasoning.empty()) worker_reasoning += "\n\n";
                            worker_reasoning += turn_reason;
                        }
                        auto calls = extract_xml_tool_calls(clean_reply);
                        std::string vis = strip_xml_tool_calls(clean_reply);
                        if (!vis.empty()) {
                            if (!final_reply.empty()) final_reply += "\n\n";
                            final_reply += vis;
                        }
                        if (calls.empty() || cancel_flag.load()) break;

                        // Duplicate tool-call loop breaker
                        std::string cur_sig;
                        for (const auto& tc : calls) {
                            if (!cur_sig.empty()) cur_sig += "|";
                            cur_sig += tc.name + ":" + tc.raw_args;
                        }
                        if (!prev_call_sig.empty() && cur_sig == prev_call_sig) {
                            dup_loop_hit = true;
                            break;
                        }
                        prev_call_sig = cur_sig;

                        Json am = Json::object(); am["role"] = "assistant"; am["content"] = clean_reply;
                        msgs.push_back(std::move(am));

                        std::ostringstream tross;
                        std::ostringstream mask_ss;
                        for (const auto& tc : calls) {
                            if (cancel_flag.load()) break;
                            ToolCallEvent ev;
                            ev.id = tc.id; ev.name = tc.name; ev.arguments = tc.raw_args; ev.status = "running";
                            wtools.push_back(ev);
                            size_t tidx = wtools.size() - 1;
                            {
                                std::lock_guard<std::mutex> lk(ui_sync_mu);
                                swarm_out[base_idx + gi].tool_calls = wtools;
                            }
                            if (notify_ui) notify_ui();

                            std::string st_out;
                            std::string tout = execute_tool_call(
                                tc, s, paths, hw, engine, review_gate, cancel_flag,
                                notify_review, dummy_swarm, st_out, wname, wmodel,
                                &write_guard, wave_num, &files_changed);

                            wtools[tidx].status = st_out;
                            wtools[tidx].output = tout;
                            {
                                std::lock_guard<std::mutex> lk(ui_sync_mu);
                                swarm_out[base_idx + gi].tool_calls = wtools;
                            }
                            if (notify_ui) notify_ui();
                            tross << "<tool_response name=\"" << tc.name << "\">\n" << tout << "\n</tool_response>\n";
                            if (mask_ss.tellp() > 0) mask_ss << "\n";
                            mask_ss << make_masked_tool_receipt(tc.name, tc.args, st_out, tout);
                        }
                        tross << "\n[Tools finished. Continue your task or provide your concise final report for the Lead Agent.]";
                        Json trm = Json::object(); trm["role"] = "user"; trm["content"] = tross.str();
                        msgs.push_back(std::move(trm));
                        w_mask_entries.push_back({msgs.aval.size() - 1, mask_ss.str()});
                    }

                    if (dup_loop_hit) {
                        if (final_reply.empty() && !cancel_flag.load()) {
                            Json sum_u = Json::object(); sum_u["role"] = "user";
                            sum_u["content"] = "Stop calling tools and give a concise final summary of your findings and progress.";
                            msgs.push_back(std::move(sum_u));
                            std::string sum_raw, sum_r, sum_th, sum_vis;
                            stream_worker_turn(msgs, sum_raw, sum_r);
                            extract_inline_think(sum_raw, sum_th, sum_vis);
                            if (!sum_r.empty() || !sum_th.empty()) {
                                if (!worker_reasoning.empty()) worker_reasoning += "\n\n";
                                worker_reasoning += sum_r + (sum_r.empty() || sum_th.empty() ? "" : "\n") + sum_th;
                            }
                            final_reply = strip_xml_tool_calls(sum_vis);
                        }
                        final_reply += (final_reply.empty() ? "" : "\n") + std::string("[Stopped duplicate tool-call loop]");
                    }

                    std::ostringstream full_out;
                    full_out << "[W" << wave_num << " · " << pool_note << "]";
                    if (!sp.skill.empty()) full_out << " [/" << sp.skill << "]";
                    full_out << "\n";
                    if (!files_changed.empty()) {
                        full_out << "Files modified: ";
                        for (size_t fi = 0; fi < files_changed.size(); ++fi) {
                            if (fi) full_out << ", ";
                            full_out << wide_to_utf8(fs::path(utf8_to_wide(files_changed[fi])).filename().wstring());
                        }
                        full_out << "\n";
                    }
                    if (!wtools.empty()) {
                        full_out << "Tools (" << wtools.size() << "):\n";
                        for (const auto& wt : wtools) {
                            full_out << "- " << wt.name << " (" << wt.status << "): " << cp_collapse_ws(wt.output, 160) << "\n";
                        }
                    }
                    if (!final_reply.empty()) full_out << "\n" << final_reply;
                    else if (!wtools.empty()) full_out << "\n(Completed tool actions above.)";

                    std::string status_final = cancel_flag.load() ? "stopped"
                        : ((final_reply.empty() && wtools.empty()) ? "error" : "done");
                    std::string display_out = (status_final == "stopped")
                        ? (final_reply.empty() ? "[Stopped by user]" : (final_reply + "\n[Stopped by user]"))
                        : ((status_final == "error")
                            ? ("Sub-agent call failed (" + (last_err.empty() ? "empty response" : last_err) + ")")
                            : full_out.str());

                    raw_worker_texts[gi] = display_out;
                    worker_statuses[gi] = status_final;
                    worker_files[gi] = files_changed;
                    worker_tools[gi] = wtools;

                    SwarmBlackboardEntry bbe;
                    bbe.worker_name = wname;
                    bbe.wave = wave_num;
                    bbe.status = status_final;
                    bbe.files_changed = files_changed;
                    bbe.summary = final_reply.empty() ? display_out : final_reply;
                    blackboard.record(std::move(bbe));

                    double final_elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - worker_t0).count();
                    {
                        std::lock_guard<std::mutex> lk(ui_sync_mu);
                        auto& wr = swarm_out[base_idx + gi];
                        wr.status = status_final;
                        wr.reasoning = worker_reasoning;
                        wr.output = display_out;
                        wr.tool_calls = wtools;
                        wr.tps = last_tps;
                        wr.elapsed = final_elapsed;
                    }
                    if (notify_ui) notify_ui();
                });
            }
            for (auto& th : threads) if (th.joinable()) th.join();
        }
    }

    // Mark any unstarted / still-running workers as stopped if user cancelled
    if (cancel_flag.load()) {
        {
            std::lock_guard<std::mutex> lk(ui_sync_mu);
            for (size_t gi = 0; gi < specs.size(); ++gi) {
                auto& wr = swarm_out[base_idx + gi];
                if (wr.status == "running" || wr.status == "queued") {
                    wr.status = "stopped";
                    if (wr.output.empty()) wr.output = "[Stopped by user]";
                }
            }
        }
        if (notify_ui) notify_ui();
        // Return immediately on cancel; main.cpp restores Lead asynchronously with Loading indicator!
        return outputs;
    }

    // Restore Lead model ONCE after ALL waves finish!
    engine.touch_worker_activity();
    if (swapped_main_any) {
        std::string rmsg;
        engine.restore_lead_after_swarm(paths, s, hw, rmsg);
    }

    // Lead Context Budget Protection (save full untruncated logs to data/swarm_logs/)
    int total_budget = std::min(2400, (s.ctx_size * 35) / 100);
    int per_worker_budget = std::max(180, total_budget / std::max(1, (int)specs.size()));
    std::string batch_id = make_id().substr(0, 8);

    for (size_t gi = 0; gi < specs.size(); ++gi) {
        std::string wname = specs[gi].name.empty() ? ("Agent-" + std::to_string(base_idx + gi + 1)) : specs[gi].name;
        std::string wrole = specs[gi].role.empty() ? "Sub-Agent" : specs[gi].role;
        std::ostringstream hdr;
        hdr << "[Sub-agent " << wname << " (W" << task_wave[gi] << ", " << wrole << ", " << resolved_models[gi]
            << ", " << worker_statuses[gi] << ")]:\n";
        std::string body = raw_worker_texts[gi];
        std::string combined = hdr.str() + body;

        if (estimate_tokens(combined) > per_worker_budget) {
            std::string safe_name;
            for (char c : wname) {
                if (std::isalnum((unsigned char)c) || c == '-' || c == '_') safe_name.push_back(c);
            }
            if (safe_name.empty()) safe_name = "worker" + std::to_string(gi + 1);
            std::string log_fname = batch_id + "_" + safe_name + ".txt";
            fs::path log_path = paths.swarm_logs_dir / log_fname;
            write_text_file(log_path, combined);

            size_t max_chars = (size_t)std::max(160, (per_worker_budget - estimate_tokens(hdr.str()) - 24) * 4);
            if (body.size() > max_chars) body = body.substr(0, max_chars);
            combined = hdr.str() + body + "\n...[full output saved to data/swarm_logs/" + log_fname + "]";
        }
        outputs[gi] = std::move(combined);
    }
    return outputs;
}

} // namespace hc
