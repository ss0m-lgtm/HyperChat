#pragma once
#define NOMINMAX
#include <windows.h>

#include "hw_detect.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <sstream>
#include <string>
#include <vector>

namespace hc {

namespace fs = std::filesystem;

struct GitWorktreeInfo {
    std::string path;
    std::string head;
    std::string branch;
    bool is_main = false;
    bool is_bare = false;
    bool is_detached = false;
    bool is_current = false;
};

inline std::string git_trim(std::string s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r' || s.front() == '\n')) s.erase(s.begin());
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n')) s.pop_back();
    return s;
}

inline std::string run_git_capture(const std::string& args, const fs::path& cwd, int& exit_code, int timeout_ms = 6000) {
    exit_code = -1;
    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE hRead = nullptr, hWrite = nullptr;
    if (!CreatePipe(&hRead, &hWrite, &sa, 0)) return "CreatePipe failed";
    SetHandleInformation(hRead, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.hStdOutput = hWrite;
    si.hStdError = hWrite;
    si.wShowWindow = SW_HIDE;

    PROCESS_INFORMATION pi{};
    std::wstring cmd = utf8_to_wide("git " + args);
    std::vector<wchar_t> cmd_buf(cmd.begin(), cmd.end());
    cmd_buf.push_back(L'\0');

    std::error_code ec;
    std::wstring wcwd = (!cwd.empty() && fs::exists(cwd, ec)) ? cwd.wstring() : L"";
    LPCWSTR cwd_ptr = wcwd.empty() ? nullptr : wcwd.c_str();

    BOOL ok = CreateProcessW(nullptr, cmd_buf.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, cwd_ptr, &si, &pi);
    CloseHandle(hWrite);
    if (!ok) {
        CloseHandle(hRead);
        return "git not found or failed to launch";
    }

    std::string out;
    char buf[4096];
    ULONGLONG t0 = GetTickCount64();
    while (true) {
        DWORD avail = 0;
        if (PeekNamedPipe(hRead, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
            DWORD rd = 0;
            if (ReadFile(hRead, buf, std::min<DWORD>(avail, sizeof(buf)), &rd, nullptr) && rd > 0) {
                out.append(buf, rd);
                if (out.size() > 65536) break;
                continue;
            }
        }
        DWORD wr = WaitForSingleObject(pi.hProcess, 25);
        if (wr == WAIT_OBJECT_0) {
            DWORD rd = 0;
            while (PeekNamedPipe(hRead, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
                if (!ReadFile(hRead, buf, std::min<DWORD>(avail, sizeof(buf)), &rd, nullptr) || rd == 0) break;
                out.append(buf, rd);
                if (out.size() > 65536) break;
            }
            break;
        }
        if ((int)(GetTickCount64() - t0) >= timeout_ms) {
            TerminateProcess(pi.hProcess, 1);
            out += "\n[git command timed out]";
            break;
        }
    }

    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    exit_code = (int)code;
    CloseHandle(hRead);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return out;
}

inline bool is_git_available() {
    static int cached = -1;
    if (cached != -1) return cached == 1;
    int code = -1;
    run_git_capture("--version", fs::path(), code, 3000);
    cached = (code == 0) ? 1 : 0;
    return cached == 1;
}

inline std::string detect_git_repo_root(const std::string& dir) {
    if (dir.empty() || !is_git_available()) return {};
    std::error_code ec;
    fs::path p(utf8_to_wide(dir));
    if (!fs::exists(p, ec)) return {};
    int code = -1;
    std::string out = git_trim(run_git_capture("rev-parse --show-toplevel", p, code, 4000));
    if (code != 0 || out.empty()) return {};
    fs::path canon = fs::weakly_canonical(fs::path(utf8_to_wide(out)), ec);
    return ec ? out : wide_to_utf8(canon.wstring());
}

inline std::string detect_git_branch(const std::string& dir) {
    if (dir.empty() || !is_git_available()) return {};
    std::error_code ec;
    fs::path p(utf8_to_wide(dir));
    if (!fs::exists(p, ec)) return {};
    int code = -1;
    std::string out = git_trim(run_git_capture("rev-parse --abbrev-ref HEAD", p, code, 4000));
    if (code != 0 || out.empty()) return {};
    return out;
}

inline std::vector<GitWorktreeInfo> list_git_worktrees(const std::string& workspace_dir) {
    std::vector<GitWorktreeInfo> list;
    if (workspace_dir.empty() || !is_git_available()) return list;
    std::error_code ec;
    fs::path cwd(utf8_to_wide(workspace_dir));
    if (!fs::exists(cwd, ec)) return list;

    int code = -1;
    std::string raw = run_git_capture("worktree list --porcelain", cwd, code, 5000);
    if (code != 0 || raw.empty()) return list;

    fs::path cur_canon = fs::weakly_canonical(cwd, ec);
    std::string cur_low = wide_to_utf8(cur_canon.wstring());
    std::transform(cur_low.begin(), cur_low.end(), cur_low.begin(), [](unsigned char c) { return (char)std::tolower(c); });
    std::replace(cur_low.begin(), cur_low.end(), '/', '\\');

    std::istringstream iss(raw);
    std::string line;
    GitWorktreeInfo cur;
    bool has_cur = false;

    auto flush = [&]() {
        if (!has_cur || cur.path.empty()) return;
        std::error_code ec2;
        fs::path wp = fs::weakly_canonical(fs::path(utf8_to_wide(cur.path)), ec2);
        if (!ec2) cur.path = wide_to_utf8(wp.wstring());
        std::string low = cur.path;
        std::transform(low.begin(), low.end(), low.begin(), [](unsigned char c) { return (char)std::tolower(c); });
        std::replace(low.begin(), low.end(), '/', '\\');
        cur.is_current = (low == cur_low);
        cur.is_main = list.empty();
        if (cur.branch.empty()) cur.branch = cur.is_bare ? "(bare)" : (cur.is_detached ? ("@" + cur.head.substr(0, 7)) : "HEAD");
        list.push_back(std::move(cur));
        cur = GitWorktreeInfo{};
        has_cur = false;
    };

    while (std::getline(iss, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) {
            flush();
            continue;
        }
        if (line.rfind("worktree ", 0) == 0) {
            flush();
            cur.path = git_trim(line.substr(9));
            has_cur = true;
        } else if (line.rfind("HEAD ", 0) == 0) {
            cur.head = git_trim(line.substr(5));
        } else if (line.rfind("branch ", 0) == 0) {
            std::string b = git_trim(line.substr(7));
            const std::string pfx = "refs/heads/";
            if (b.rfind(pfx, 0) == 0) b = b.substr(pfx.size());
            cur.branch = b;
        } else if (line == "bare") {
            cur.is_bare = true;
        } else if (line == "detached") {
            cur.is_detached = true;
        }
    }
    flush();
    return list;
}

inline std::string sanitize_branch_name(const std::string& raw) {
    std::string out;
    for (unsigned char c : raw) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '/' || c == '.') out.push_back((char)c);
        else if (c == ' ') out.push_back('-');
    }
    while (!out.empty() && (out.front() == '/' || out.front() == '.')) out.erase(out.begin());
    while (!out.empty() && (out.back() == '/' || out.back() == '.')) out.pop_back();
    return out;
}

inline bool create_git_worktree(
    const std::string& workspace_dir,
    const std::string& branch_raw,
    const std::string& custom_dir,
    std::string& out_path,
    std::string& err_out) {

    std::string branch = sanitize_branch_name(branch_raw);
    if (branch.empty()) { err_out = "Invalid branch name."; return false; }

    std::string repo_root = detect_git_repo_root(workspace_dir);
    if (repo_root.empty()) { err_out = "Workspace is not inside a git repository."; return false; }

    fs::path root_p(utf8_to_wide(repo_root));
    fs::path target_p;
    if (!custom_dir.empty()) {
        target_p = fs::path(utf8_to_wide(custom_dir));
    } else {
        std::string safe_dir = branch;
        std::replace(safe_dir.begin(), safe_dir.end(), '/', '-');
        std::string repo_name = wide_to_utf8(root_p.filename().wstring());
        target_p = root_p.parent_path() / utf8_to_wide(repo_name + "-wt-" + safe_dir);
    }
    std::string target_utf8 = wide_to_utf8(target_p.wstring());

    int ref_code = -1;
    run_git_capture("show-ref --verify --quiet \"refs/heads/" + branch + "\"", root_p, ref_code, 4000);

    std::string cmd = (ref_code == 0)
        ? ("worktree add \"" + target_utf8 + "\" \"" + branch + "\"")
        : ("worktree add -b \"" + branch + "\" \"" + target_utf8 + "\"");

    int add_code = -1;
    std::string out = run_git_capture(cmd, root_p, add_code, 15000);
    if (add_code != 0) {
        err_out = git_trim(out);
        if (err_out.empty()) err_out = "git worktree add failed.";
        return false;
    }

    std::error_code ec;
    fs::path canon = fs::weakly_canonical(target_p, ec);
    out_path = ec ? target_utf8 : wide_to_utf8(canon.wstring());
    return true;
}

inline bool remove_git_worktree(
    const std::string& workspace_dir,
    const std::string& worktree_path,
    bool force,
    std::string& err_out) {

    std::string repo_root = detect_git_repo_root(workspace_dir);
    if (repo_root.empty()) { err_out = "Workspace is not inside a git repository."; return false; }

    fs::path root_p(utf8_to_wide(repo_root));
    std::string cmd = std::string("worktree remove ") + (force ? "--force " : "") + "\"" + worktree_path + "\"";
    int code = -1;
    std::string out = run_git_capture(cmd, root_p, code, 10000);
    if (code != 0) {
        err_out = git_trim(out);
        if (err_out.empty()) err_out = "git worktree remove failed.";
        return false;
    }
    int pcode = -1;
    run_git_capture("worktree prune", root_p, pcode, 5000);
    return true;
}

} // namespace hc
