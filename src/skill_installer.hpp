#pragma once
#define NOMINMAX
#include <windows.h>

#include "storage.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <sstream>
#include <string>
#include <vector>

namespace hc {

namespace fs = std::filesystem;

struct SkillInstallResult {
    bool ok = false;
    std::vector<std::string> installed_names;
    std::string message;
};

inline std::string skill_to_lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return (char)std::tolower(c); });
    return s;
}

inline std::string sanitize_skill_name(const std::string& raw) {
    std::string out;
    for (unsigned char c : raw) {
        if (std::isalnum(c)) out.push_back((char)std::tolower(c));
        else if (c == '-' || c == '_' || c == ' ') {
            char ch = (c == ' ') ? '-' : (char)c;
            if (!out.empty() && out.back() != '-') out.push_back(ch);
        }
    }
    while (!out.empty() && (out.front() == '-' || out.front() == '_')) out.erase(out.begin());
    while (!out.empty() && (out.back() == '-' || out.back() == '_')) out.pop_back();
    return out.empty() ? "custom-skill" : out;
}

inline std::string extract_frontmatter_skill_name(const std::string& md_text) {
    std::istringstream iss(md_text);
    std::string line;
    bool started = false;
    while (std::getline(iss, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (!started) {
            if (line == "---") { started = true; continue; }
            if (line.empty()) continue;
            return {};
        }
        if (line == "---") break;
        if (line.rfind("name:", 0) == 0) {
            std::string val = line.substr(5);
            while (!val.empty() && (val.front() == ' ' || val.front() == '\t' || val.front() == '"' || val.front() == '\'')) val.erase(val.begin());
            while (!val.empty() && (val.back() == ' ' || val.back() == '\t' || val.back() == '"' || val.back() == '\'')) val.pop_back();
            return sanitize_skill_name(val);
        }
    }
    return {};
}

inline bool run_hidden_process(const std::wstring& cmd, const fs::path& cwd, DWORD timeout_ms, int& exit_code) {
    exit_code = -1;
    std::vector<wchar_t> buf(cmd.begin(), cmd.end());
    buf.push_back(L'\0');

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;

    PROCESS_INFORMATION pi{};
    std::error_code ec;
    std::wstring wcwd = (!cwd.empty() && fs::exists(cwd, ec)) ? cwd.wstring() : L"";
    LPCWSTR cwd_ptr = wcwd.empty() ? nullptr : wcwd.c_str();

    BOOL ok = CreateProcessW(nullptr, buf.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, cwd_ptr, &si, &pi);
    if (!ok) return false;

    DWORD wr = WaitForSingleObject(pi.hProcess, timeout_ms);
    if (wr == WAIT_TIMEOUT) {
        TerminateProcess(pi.hProcess, 1);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        return false;
    }
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    exit_code = (int)code;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return (code == 0);
}

inline bool is_skill_archive_ext(const std::string& ext_low) {
    return ext_low == ".zip" || ext_low == ".rar" || ext_low == ".7z" ||
           ext_low == ".tar" || ext_low == ".tgz" || ext_low == ".gz";
}

inline bool extract_archive_to_dir(const fs::path& archive_path, const fs::path& stage_dir, std::string& err_out) {
    std::error_code ec;
    fs::create_directories(stage_dir, ec);
    std::string ext = skill_to_lower(wide_to_utf8(archive_path.extension().wstring()));
    std::wstring warch = archive_path.wstring();
    std::wstring wdst = stage_dir.wstring();
    if (!wdst.empty() && wdst.back() != L'\\' && wdst.back() != L'/') wdst.push_back(L'\\');

    int code = -1;
    auto try_unrar = [&](const wchar_t* exe) -> bool {
        if (!fs::exists(fs::path(exe), ec)) return false;
        std::wstring cmd = std::wstring(L"\"") + exe + L"\" x -o+ -y \"" + warch + L"\" \"" + wdst + L"\"";
        return run_hidden_process(cmd, stage_dir, 60000, code);
    };
    auto try_7z = [&](const wchar_t* exe) -> bool {
        if (!fs::exists(fs::path(exe), ec)) return false;
        std::wstring cmd = std::wstring(L"\"") + exe + L"\" x -y \"-o" + stage_dir.wstring() + L"\" \"" + warch + L"\"";
        return run_hidden_process(cmd, stage_dir, 60000, code);
    };
    auto try_tar = [&]() -> bool {
        std::wstring cmd = L"tar.exe -xf \"" + warch + L"\" -C \"" + stage_dir.wstring() + L"\"";
        return run_hidden_process(cmd, stage_dir, 60000, code);
    };
    auto try_ps_zip = [&]() -> bool {
        auto esc = [](std::wstring s) {
            size_t p = 0;
            while ((p = s.find(L'\'', p)) != std::wstring::npos) { s.replace(p, 1, L"''"); p += 2; }
            return s;
        };
        std::wstring cmd = L"powershell.exe -NoProfile -NonInteractive -ExecutionPolicy Bypass -Command \"Expand-Archive -LiteralPath '"
                         + esc(warch) + L"' -DestinationPath '" + esc(stage_dir.wstring()) + L"' -Force\"";
        return run_hidden_process(cmd, stage_dir, 60000, code);
    };

    if (ext == ".rar") {
        if (try_unrar(L"C:\\Program Files\\WinRAR\\UnRAR.exe")) return true;
        if (try_unrar(L"C:\\Program Files (x86)\\WinRAR\\UnRAR.exe")) return true;
        if (try_7z(L"C:\\Program Files\\7-Zip\\7z.exe")) return true;
        if (try_7z(L"C:\\Program Files (x86)\\7-Zip\\7z.exe")) return true;
        if (try_tar()) return true;
        err_out = "Could not extract .rar archive (requires WinRAR/UnRAR, 7-Zip, or convert to .zip).";
        return false;
    }
    if (ext == ".zip") {
        if (try_tar()) return true;
        if (try_ps_zip()) return true;
        err_out = "Failed to extract .zip archive.";
        return false;
    }
    if (ext == ".7z") {
        if (try_7z(L"C:\\Program Files\\7-Zip\\7z.exe")) return true;
        if (try_7z(L"C:\\Program Files (x86)\\7-Zip\\7z.exe")) return true;
        if (try_tar()) return true;
        err_out = "Could not extract .7z archive (requires 7-Zip or convert to .zip).";
        return false;
    }
    if (try_tar()) return true;
    err_out = "Unsupported or corrupted archive: " + ext;
    return false;
}

inline fs::path find_skill_md_in_dir(const fs::path& dir) {
    std::error_code ec;
    if (!fs::exists(dir, ec) || !fs::is_directory(dir, ec)) return {};
    for (const auto& e : fs::directory_iterator(dir, ec)) {
        if (!e.is_regular_file(ec)) continue;
        if (skill_to_lower(wide_to_utf8(e.path().filename().wstring())) == "skill.md") {
            return e.path();
        }
    }
    return {};
}

inline bool is_ignored_skill_dir_name(const std::string& name) {
    std::string low = skill_to_lower(name);
    return low == "__macosx" || low == ".git" || low == ".ds_store";
}

inline void install_single_skill_folder(const fs::path& folder, const fs::path& skill_md_path, const fs::path& skills_dir, SkillInstallResult& res) {
    std::string body = read_text_file(skill_md_path);
    std::string name = extract_frontmatter_skill_name(body);
    if (name.empty()) name = sanitize_skill_name(wide_to_utf8(folder.filename().wstring()));

    fs::path dst = skills_dir / utf8_to_wide(name);
    std::error_code ec;
    fs::remove_all(dst, ec);
    fs::create_directories(dst, ec);
    fs::copy(folder, dst, fs::copy_options::recursive | fs::copy_options::overwrite_existing, ec);
    if (ec) {
        res.message = "Failed copying skill folder: " + ec.message();
        return;
    }
    // Ensure canonical SKILL.md exists inside target folder
    fs::path canon_md = dst / L"SKILL.md";
    if (!fs::exists(canon_md, ec)) {
        fs::copy_file(skill_md_path, canon_md, fs::copy_options::overwrite_existing, ec);
    }
    if (std::find(res.installed_names.begin(), res.installed_names.end(), name) == res.installed_names.end()) {
        res.installed_names.push_back(name);
    }
}

inline void install_single_skill_md(const fs::path& md_file, const fs::path& skills_dir, SkillInstallResult& res) {
    std::string body = read_text_file(md_file);
    std::string name = extract_frontmatter_skill_name(body);
    if (name.empty()) {
        std::string stem = wide_to_utf8(md_file.stem().wstring());
        name = sanitize_skill_name(stem);
    }
    fs::path dst = skills_dir / utf8_to_wide(name + ".md");
    std::error_code ec;
    fs::create_directories(skills_dir, ec);
    fs::copy_file(md_file, dst, fs::copy_options::overwrite_existing, ec);
    if (ec) {
        res.message = "Failed copying skill file: " + ec.message();
        return;
    }
    if (std::find(res.installed_names.begin(), res.installed_names.end(), name) == res.installed_names.end()) {
        res.installed_names.push_back(name);
    }
}

inline void install_skill_from_directory(const fs::path& src_dir, const fs::path& skills_dir, SkillInstallResult& res) {
    std::error_code ec;
    fs::path dir = src_dir;

    // Unwrap single wrapper directory if archive extracted into one nested folder
    for (int depth = 0; depth < 3; ++depth) {
        if (!find_skill_md_in_dir(dir).empty()) break;
        std::vector<fs::path> subdirs;
        std::vector<fs::path> root_mds;
        for (const auto& e : fs::directory_iterator(dir, ec)) {
            std::string nm = wide_to_utf8(e.path().filename().wstring());
            if (is_ignored_skill_dir_name(nm)) continue;
            if (e.is_directory(ec)) subdirs.push_back(e.path());
            else if (e.is_regular_file(ec) && skill_to_lower(wide_to_utf8(e.path().extension().wstring())) == ".md") {
                root_mds.push_back(e.path());
            }
        }
        if (subdirs.size() == 1 && root_mds.empty()) {
            dir = subdirs[0];
        } else {
            break;
        }
    }

    // Case A: single Antigravity skill folder containing SKILL.md
    fs::path root_skill_md = find_skill_md_in_dir(dir);
    if (!root_skill_md.empty()) {
        install_single_skill_folder(dir, root_skill_md, skills_dir, res);
        return;
    }

    // Case B: multi-skill pack folder (child dirs with SKILL.md and/or root .md files)
    std::vector<fs::path> root_mds;
    bool installed_any_dir = false;
    for (const auto& e : fs::directory_iterator(dir, ec)) {
        std::string nm = wide_to_utf8(e.path().filename().wstring());
        if (is_ignored_skill_dir_name(nm)) continue;
        if (e.is_directory(ec)) {
            fs::path smd = find_skill_md_in_dir(e.path());
            if (!smd.empty()) {
                install_single_skill_folder(e.path(), smd, skills_dir, res);
                installed_any_dir = true;
            }
        } else if (e.is_regular_file(ec) && skill_to_lower(wide_to_utf8(e.path().extension().wstring())) == ".md") {
            root_mds.push_back(e.path());
        }
    }

    if (installed_any_dir) {
        for (const auto& md : root_mds) {
            if (skill_to_lower(wide_to_utf8(md.filename().wstring())) == "readme.md") continue;
            install_single_skill_md(md, skills_dir, res);
        }
        return;
    }

    // Case C: folder with a single .md file (no SKILL.md) -> install as folder skill preserving companions
    if (root_mds.size() == 1) {
        install_single_skill_folder(dir, root_mds[0], skills_dir, res);
        return;
    }

    // Multiple loose .md files without SKILL.md folders
    for (const auto& md : root_mds) {
        install_single_skill_md(md, skills_dir, res);
    }
}

inline SkillInstallResult install_skill_from_path(const fs::path& source_path, const AppPaths& paths) {
    SkillInstallResult res;
    std::error_code ec;
    if (!fs::exists(source_path, ec)) {
        res.message = "Source path does not exist.";
        return res;
    }
    fs::create_directories(paths.skills_dir, ec);

    if (fs::is_directory(source_path, ec)) {
        install_skill_from_directory(source_path, paths.skills_dir, res);
    } else if (fs::is_regular_file(source_path, ec)) {
        std::string ext = skill_to_lower(wide_to_utf8(source_path.extension().wstring()));
        if (ext == ".md") {
            install_single_skill_md(source_path, paths.skills_dir, res);
        } else if (is_skill_archive_ext(ext)) {
            fs::path stage = paths.data_dir / L"skill_import_tmp" / utf8_to_wide(make_id());
            std::string err;
            if (!extract_archive_to_dir(source_path, stage, err)) {
                fs::remove_all(stage, ec);
                res.message = err;
                return res;
            }
            install_skill_from_directory(stage, paths.skills_dir, res);
            fs::remove_all(stage, ec);
        } else {
            res.message = "Unsupported file type: " + ext + " (use .md, folder, .zip, .rar, or .7z).";
            return res;
        }
    }

    if (res.installed_names.empty()) {
        res.ok = false;
        if (res.message.empty()) res.message = "No SKILL.md or .md skill files found inside selection.";
        return res;
    }

    res.ok = true;
    std::ostringstream oss;
    oss << "Installed " << res.installed_names.size()
        << (res.installed_names.size() == 1 ? " skill: " : " skills: ");
    for (size_t i = 0; i < res.installed_names.size(); ++i) {
        if (i > 0) oss << ", ";
        oss << "/" << res.installed_names[i];
    }
    res.message = oss.str();
    return res;
}

} // namespace hc
