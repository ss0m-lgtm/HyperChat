#pragma once
#define NOMINMAX
#include <windows.h>

#include "http_client.hpp"
#include "storage.hpp"

#include <algorithm>
#include <cctype>
#include <mutex>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

namespace hc {

struct McpCatalogEntry {
    std::string id;
    std::string name;
    std::string category; // "local" | "remote"
    std::string desc;
    std::string transport; // "stdio" | "http"
    std::string url;
    std::string command;
    std::string args;
    bool needs_auth = false;
    bool works_offline = false;
};

struct McpToolDef {
    std::string server_name;
    std::string name;
    std::string safe_name;
    std::string description;
    std::string schema_summary;
};

inline bool has_cli_tool(const std::wstring& exe_name) {
    wchar_t found[MAX_PATH] = {};
    DWORD r = SearchPathW(nullptr, exe_name.c_str(), nullptr, MAX_PATH, found, nullptr);
    return r > 0;
}

inline std::vector<McpCatalogEntry> curated_mcp_catalog(const std::string& workspace_dir, const std::string& data_dir) {
    std::string ws = workspace_dir.empty() ? "." : workspace_dir;
    std::string db = (fs::path(utf8_to_wide(data_dir)) / L"local.db").empty() ? "local.db" : wide_to_utf8((fs::path(utf8_to_wide(data_dir)) / L"local.db").wstring());
    return {
        // Local 1-click stdio servers
        {"fs", "Filesystem", "local", "Read, write & search workspace files.", "stdio", "", "npx", "-y @modelcontextprotocol/server-filesystem \"" + ws + "\"", false, true},
        {"git", "Git", "local", "Inspect diffs, history, branches & commits.", "stdio", "", "uvx", "mcp-server-git --repository \"" + ws + "\"", false, true},
        {"memory", "Memory Graph", "local", "Persistent local knowledge graph memory.", "stdio", "", "npx", "-y @modelcontextprotocol/server-memory", false, true},
        {"think", "Sequential Thinking", "local", "Structured step-by-step reasoning tool.", "stdio", "", "npx", "-y @modelcontextprotocol/server-sequential-thinking", false, true},
        {"sqlite", "SQLite DB", "local", "Query and manage a local SQLite database.", "stdio", "", "uvx", "mcp-server-sqlite --db-path \"" + db + "\"", false, true},
        {"fetch", "Fetch Web", "local", "Fetch web pages as clean Markdown.", "stdio", "", "uvx", "mcp-server-fetch", false, false},
        {"playwright", "Playwright Browser", "local", "Automate & inspect live web pages.", "stdio", "", "npx", "-y @playwright/mcp@latest", false, false},
        // Remote hosted 1-click HTTP servers
        {"context7", "Context7 Docs", "remote", "Up-to-date library docs & examples.", "http", "https://mcp.context7.com/mcp", "", "", false, false},
        {"hf", "Hugging Face", "remote", "Search models, datasets & Spaces.", "http", "https://huggingface.co/mcp", "", "", false, false},
        {"exa", "Exa Search", "remote", "AI web search & markdown extraction.", "http", "https://mcp.exa.ai/mcp", "", "", false, false},
        {"github", "GitHub", "remote", "Repos, issues, PRs & code search.", "http", "https://api.githubcopilot.com/mcp/", "", "", true, false},
    };
}

inline std::string sanitize_mcp_ident(const std::string& raw) {
    std::string out;
    for (unsigned char c : raw) {
        if (std::isalnum(c)) out.push_back((char)std::tolower(c));
        else if (c == '_' || c == '-' || c == ' ') {
            if (out.empty() || out.back() != '_') out.push_back('_');
        }
    }
    while (!out.empty() && out.back() == '_') out.pop_back();
    return out.empty() ? "srv" : out;
}

inline bool parse_mcp_json_snippet(
    const std::string& raw,
    std::vector<McpServerConfig>& out_servers,
    std::string& err_out) {

    Json j;
    if (!Json::parse(raw, j) || !j.is_object()) {
        err_out = "Clipboard text is not valid JSON.";
        return false;
    }

    auto parse_one = [&](const std::string& name, const Json& obj) {
        if (!obj.is_object()) return;
        McpServerConfig mc;
        mc.name = obj.at("name").as_str(name);
        mc.enabled = true;
        if (obj.contains("url") && obj.at("url").is_string()) {
            mc.url = obj.at("url").as_str();
            mc.is_local_stdio = false;
        }
        if (obj.contains("command") && obj.at("command").is_string()) {
            mc.command = obj.at("command").as_str();
            mc.is_local_stdio = true;
            if (obj.contains("args") && obj.at("args").is_array()) {
                std::ostringstream oss;
                for (size_t i = 0; i < obj.at("args").aval.size(); ++i) {
                    std::string a = obj.at("args").aval[i].as_str();
                    if (i > 0) oss << ' ';
                    if (a.find(' ') != std::string::npos && (a.empty() || a.front() != '"')) oss << '"' << a << '"';
                    else oss << a;
                }
                mc.args = oss.str();
            } else if (obj.contains("args") && obj.at("args").is_string()) {
                mc.args = obj.at("args").as_str();
            }
        }
        if (obj.contains("description") && obj.at("description").is_string()) {
            mc.description = obj.at("description").as_str();
        }
        if (!mc.url.empty() || !mc.command.empty()) {
            if (mc.name.empty()) mc.name = mc.is_local_stdio ? mc.command : mc.url;
            out_servers.push_back(std::move(mc));
        }
    };

    if (j.contains("mcpServers") && j.at("mcpServers").is_object()) {
        for (const auto& kv : j.at("mcpServers").oval) parse_one(kv.first, kv.second);
    } else if (j.contains("servers") && j.at("servers").is_object()) {
        for (const auto& kv : j.at("servers").oval) parse_one(kv.first, kv.second);
    } else if (j.contains("url") || j.contains("command")) {
        parse_one(j.at("name").as_str("Custom MCP"), j);
    } else {
        for (const auto& kv : j.oval) parse_one(kv.first, kv.second);
    }

    if (out_servers.empty()) {
        err_out = "No MCP server entries found in JSON.";
        return false;
    }
    return true;
}

inline Json extract_json_rpc_payload(const std::string& body) {
    Json j;
    if (Json::parse(body, j) && j.is_object()) return j;
    // Handle SSE response frames (data: {...})
    std::istringstream iss(body);
    std::string line;
    Json last;
    while (std::getline(iss, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.rfind("data:", 0) == 0) {
            std::string d = line.substr(5);
            while (!d.empty() && d.front() == ' ') d.erase(d.begin());
            Json tmp;
            if (Json::parse(d, tmp) && tmp.is_object() && (tmp.contains("result") || tmp.contains("error"))) {
                last = std::move(tmp);
            }
        }
    }
    return last;
}

inline bool mcp_http_rpc(
    const McpServerConfig& mc,
    const std::string& req_json,
    Json& out_resp,
    std::string& err_out,
    int timeout_ms = 12000) {

    ParsedUrl pu;
    if (!parse_url(mc.url, pu)) { err_out = "Invalid MCP URL"; return false; }
    if (!pu.is_local && is_offline_effective()) { err_out = "Offline — remote MCP unavailable"; return false; }

    std::string hdrs;
    if (mc.auth_enabled && !mc.auth_token.empty()) {
        hdrs = "Authorization: Bearer " + mc.auth_token;
    }
    auto r = http_request("POST", mc.url, req_json, timeout_ms, hdrs);
    if (r.status < 200 || r.status >= 300) {
        err_out = r.error.empty() ? ("HTTP " + std::to_string(r.status)) : r.error;
        return false;
    }
    out_resp = extract_json_rpc_payload(r.body);
    if (!out_resp.is_object()) { err_out = "Invalid JSON-RPC response"; return false; }
    if (out_resp.contains("error")) {
        err_out = out_resp.at("error").at("message").as_str("MCP RPC error");
        return false;
    }
    return true;
}

inline bool mcp_stdio_rpc_session(
    const McpServerConfig& mc,
    const std::vector<std::string>& requests,
    int target_id,
    Json& out_resp,
    std::string& err_out,
    int timeout_ms = 15000) {

    HANDLE hJob = CreateJobObjectW(nullptr, nullptr);
    if (hJob) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION jeli{};
        jeli.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(hJob, JobObjectExtendedLimitInformation, &jeli, sizeof(jeli));
    }

    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;
    HANDLE hInR = nullptr, hInW = nullptr, hOutR = nullptr, hOutW = nullptr;
    if (!CreatePipe(&hInR, &hInW, &sa, 0) || !CreatePipe(&hOutR, &hOutW, &sa, 0)) {
        if (hInR) CloseHandle(hInR); if (hInW) CloseHandle(hInW);
        if (hOutR) CloseHandle(hOutR); if (hOutW) CloseHandle(hOutW);
        if (hJob) CloseHandle(hJob);
        err_out = "Pipe creation failed";
        return false;
    }
    SetHandleInformation(hInW, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(hOutR, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.hStdInput = hInR;
    si.hStdOutput = hOutW;
    si.hStdError = hOutW;
    si.wShowWindow = SW_HIDE;

    std::string full = "cmd.exe /c " + mc.command + (mc.args.empty() ? "" : (" " + mc.args));
    std::wstring wcmd = utf8_to_wide(full);
    std::vector<wchar_t> cmd_buf(wcmd.begin(), wcmd.end());
    cmd_buf.push_back(L'\0');

    PROCESS_INFORMATION pi{};
    BOOL ok = CreateProcessW(nullptr, cmd_buf.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    CloseHandle(hInR);
    CloseHandle(hOutW);
    if (!ok) {
        CloseHandle(hInW); CloseHandle(hOutR);
        if (hJob) CloseHandle(hJob);
        err_out = "Failed to launch " + mc.command;
        return false;
    }
    if (hJob) AssignProcessToJobObject(hJob, pi.hProcess);

    for (const auto& req : requests) {
        std::string line = req + "\n";
        DWORD wr = 0;
        WriteFile(hInW, line.data(), (DWORD)line.size(), &wr, nullptr);
    }

    std::string acc;
    char buf[4096];
    bool found = false;
    ULONGLONG t0 = GetTickCount64();
    while (!found && (int)(GetTickCount64() - t0) < timeout_ms) {
        DWORD avail = 0;
        if (PeekNamedPipe(hOutR, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
            DWORD rd = 0;
            if (ReadFile(hOutR, buf, std::min<DWORD>(avail, sizeof(buf)), &rd, nullptr) && rd > 0) {
                acc.append(buf, rd);
                size_t nl;
                while ((nl = acc.find('\n')) != std::string::npos) {
                    std::string line = acc.substr(0, nl);
                    acc.erase(0, nl + 1);
                    if (!line.empty() && line.back() == '\r') line.pop_back();
                    if (line.empty() || line.front() != '{') continue;
                    Json j;
                    if (Json::parse(line, j) && j.is_object() && j.at("id").as_int(-999) == target_id) {
                        out_resp = std::move(j);
                        found = true;
                        break;
                    }
                }
                continue;
            }
        }
        if (WaitForSingleObject(pi.hProcess, 30) == WAIT_OBJECT_0) break;
    }

    CloseHandle(hInW);
    CloseHandle(hOutR);
    TerminateProcess(pi.hProcess, 0);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    if (hJob) CloseHandle(hJob);

    if (!found) {
        err_out = "Timed out waiting for MCP server response.";
        return false;
    }
    if (out_resp.contains("error")) {
        err_out = out_resp.at("error").at("message").as_str("MCP error");
        return false;
    }
    return true;
}

inline std::vector<McpToolDef> parse_mcp_tools_result(const McpServerConfig& mc, const Json& resp) {
    std::vector<McpToolDef> out;
    const auto& tools = resp.at("result").at("tools");
    if (!tools.is_array()) return out;
    std::string spfx = "mcp_" + sanitize_mcp_ident(mc.name) + "_";
    for (const auto& t : tools.aval) {
        McpToolDef d;
        d.server_name = mc.name;
        d.name = t.at("name").as_str();
        if (d.name.empty()) continue;
        d.safe_name = spfx + sanitize_mcp_ident(d.name);
        d.description = t.at("description").as_str();
        if (d.description.size() > 90) d.description = d.description.substr(0, 87) + "...";
        const auto& props = t.at("inputSchema").at("properties");
        if (props.is_object()) {
            std::ostringstream oss;
            int cnt = 0;
            for (const auto& kv : props.oval) {
                if (cnt++ > 0) oss << ",";
                oss << "\"" << kv.first << "\":...";
                if (cnt >= 4) break;
            }
            d.schema_summary = "{" + oss.str() + "}";
        } else {
            d.schema_summary = "{}";
        }
        out.push_back(std::move(d));
    }
    return out;
}

inline bool mcp_list_tools(const McpServerConfig& mc, std::vector<McpToolDef>& out_tools, std::string& err_out) {
    std::string init_req = R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2024-11-05","capabilities":{},"clientInfo":{"name":"HyperChat","version":"1.0"}}})";
    std::string list_req = R"({"jsonrpc":"2.0","id":2,"method":"tools/list","params":{}})";
    Json resp;
    if (mc.is_local_stdio) {
        std::string notif = R"({"jsonrpc":"2.0","method":"notifications/initialized"})";
        if (!mcp_stdio_rpc_session(mc, {init_req, notif, list_req}, 2, resp, err_out, 14000)) return false;
    } else {
        Json init_resp;
        std::string dummy_err;
        mcp_http_rpc(mc, init_req, init_resp, dummy_err, 8000);
        if (!mcp_http_rpc(mc, list_req, resp, err_out, 10000)) return false;
    }
    out_tools = parse_mcp_tools_result(mc, resp);
    return true;
}

inline std::string mcp_call_tool(const McpServerConfig& mc, const std::string& tool_name, const Json& args, std::string& err_out) {
    Json req = Json::object();
    req["jsonrpc"] = "2.0";
    req["id"] = 3;
    req["method"] = "tools/call";
    Json params = Json::object();
    params["name"] = tool_name;
    params["arguments"] = args.is_object() ? args : Json::object();
    req["params"] = std::move(params);

    std::string init_req = R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2024-11-05","capabilities":{},"clientInfo":{"name":"HyperChat","version":"1.0"}}})";
    Json resp;
    if (mc.is_local_stdio) {
        std::string notif = R"({"jsonrpc":"2.0","method":"notifications/initialized"})";
        if (!mcp_stdio_rpc_session(mc, {init_req, notif, req.dump()}, 3, resp, err_out, 25000)) return {};
    } else {
        if (!mcp_http_rpc(mc, req.dump(), resp, err_out, 20000)) return {};
    }

    const auto& content = resp.at("result").at("content");
    if (content.is_array()) {
        std::ostringstream oss;
        for (const auto& item : content.aval) {
            std::string tx = item.at("text").as_str();
            if (!tx.empty()) oss << tx << "\n";
        }
        std::string res = oss.str();
        if (res.size() > 8000) res = res.substr(0, 8000) + "\n...[truncated]";
        return res.empty() ? resp.at("result").dump() : res;
    }
    std::string d = resp.at("result").dump();
    if (d.size() > 8000) d = d.substr(0, 8000) + "\n...[truncated]";
    return d;
}

class McpToolCache {
public:
    static McpToolCache& instance() {
        static McpToolCache c;
        return c;
    }

    void set_server_tools(const std::string& server_name, const std::vector<McpToolDef>& tools, const std::string& status_msg) {
        std::lock_guard<std::mutex> lk(mu_);
        by_server_[server_name] = tools;
        status_[server_name] = status_msg;
    }

    std::string get_status(const std::string& server_name) {
        std::lock_guard<std::mutex> lk(mu_);
        auto it = status_.find(server_name);
        return it == status_.end() ? "" : it->second;
    }

    std::vector<McpToolDef> get_active_tools(const Settings& s) {
        std::lock_guard<std::mutex> lk(mu_);
        std::vector<McpToolDef> out;
        bool offline = is_offline_effective();
        for (const auto& mc : s.mcp_servers) {
            if (!mc.enabled) continue;
            if (!mc.is_local_stdio && offline) {
                ParsedUrl pu;
                if (!parse_url(mc.url, pu) || !pu.is_local) continue;
            }
            auto it = by_server_.find(mc.name);
            if (it != by_server_.end()) {
                for (const auto& t : it->second) out.push_back(t);
            }
        }
        return out;
    }

    bool resolve_tool(const Settings& s, const std::string& safe_name, McpServerConfig& out_srv, std::string& out_tool) {
        std::lock_guard<std::mutex> lk(mu_);
        for (const auto& mc : s.mcp_servers) {
            if (!mc.enabled) continue;
            auto it = by_server_.find(mc.name);
            if (it == by_server_.end()) continue;
            for (const auto& t : it->second) {
                if (t.safe_name == safe_name) {
                    out_srv = mc;
                    out_tool = t.name;
                    return true;
                }
            }
        }
        return false;
    }

private:
    std::mutex mu_;
    std::unordered_map<std::string, std::vector<McpToolDef>> by_server_;
    std::unordered_map<std::string, std::string> status_;
};

} // namespace hc
