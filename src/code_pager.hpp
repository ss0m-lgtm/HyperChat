#pragma once
#define NOMINMAX
#include <windows.h>

#include "json.hpp"
#include "storage.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace hc {

struct SymbolEntry {
    std::string name;
    std::string kind;         // class | struct | enum | interface | trait | namespace | impl | fn | method
    std::string signature;
    int start_line = 0;       // 1-based inclusive
    int end_line = 0;         // 1-based inclusive
    std::string parent_scope; // enclosing class/struct/namespace name (empty if top-level)
};

struct MemberFieldEntry {
    int line = 0;
    std::string scope;
    std::string text;
};

struct IndexedFile {
    std::string canonical_path;
    fs::file_time_type mtime{};
    std::string lang;
    std::vector<std::string> lines;
    std::vector<std::string> includes;
    std::vector<SymbolEntry> symbols;
    std::vector<MemberFieldEntry> fields;
};

inline int code_pager_budget(const Settings& s) {
    if (s.code_pager_budget_tokens > 0) return s.code_pager_budget_tokens;
    return std::clamp((s.ctx_size * 30) / 100, 900, 3200);
}

inline std::string cp_to_lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return (char)std::tolower(c); });
    return s;
}

inline std::string cp_trim(const std::string& s) {
    size_t a = 0;
    while (a < s.size() && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
    size_t b = s.size();
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
    return s.substr(a, b - a);
}

inline std::string cp_crlf_to_lf(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\r' && i + 1 < s.size() && s[i + 1] == '\n') continue;
        out.push_back(s[i]);
    }
    return out;
}

inline std::string cp_lf_to_crlf(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 32);
    for (char c : s) {
        if (c == '\n') out.push_back('\r');
        out.push_back(c);
    }
    return out;
}

inline std::string cp_collapse_ws(const std::string& s, size_t max_len = 120) {
    std::string out;
    out.reserve((std::min)(s.size(), max_len + 8));
    bool prev_ws = false;
    for (unsigned char c : s) {
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            if (!out.empty() && !prev_ws) {
                out.push_back(' ');
                prev_ws = true;
            }
        } else {
            out.push_back((char)c);
            prev_ws = false;
        }
        if (out.size() >= max_len) break;
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    if (out.size() >= max_len) out += "...";
    return out;
}

inline bool cp_is_ident_char(unsigned char c) {
    return std::isalnum(c) || c == '_';
}

inline bool is_ignored_dir(const std::string& lower_name) {
    static const std::unordered_set<std::string> ignored = {
        ".git", "node_modules", "build", "dist", "bin", "obj",
        "models", "llama", ".vs", "__pycache__", "target"
    };
    return ignored.find(lower_name) != ignored.end();
}

inline bool is_binary_extension(const std::string& lower_ext) {
    static const std::unordered_set<std::string> bin_ext = {
        ".exe", ".dll", ".obj", ".lib", ".pdb", ".png", ".jpg", ".jpeg",
        ".webp", ".gif", ".ico", ".pdf", ".zip", ".7z", ".tar", ".gz",
        ".gguf", ".bin", ".mp3", ".mp4", ".wav", ".woff", ".woff2", ".ttf",
        ".otf", ".so", ".dylib", ".a", ".pyc", ".class", ".ilk", ".exp"
    };
    return bin_ext.find(lower_ext) != bin_ext.end();
}

inline std::string detect_code_lang(const fs::path& p) {
    std::string ext = cp_to_lower(wide_to_utf8(p.extension().wstring()));
    if (is_binary_extension(ext)) return {};
    if (ext == ".c" || ext == ".cc" || ext == ".cpp" || ext == ".cxx" ||
        ext == ".h" || ext == ".hh" || ext == ".hpp" || ext == ".hxx" || ext == ".ino") {
        return "cpp";
    }
    if (ext == ".py" || ext == ".pyw") return "py";
    if (ext == ".js" || ext == ".jsx" || ext == ".ts" || ext == ".tsx" ||
        ext == ".mjs" || ext == ".cjs") {
        return "js";
    }
    if (ext == ".rs") return "rs";
    if (ext == ".go") return "go";
    if (ext == ".cs" || ext == ".java") return "csjava";
    return "generic";
}

inline bool cp_file_is_indexable(const fs::path& p, uint64_t max_bytes = 1024 * 1024) {
    std::error_code ec;
    if (!fs::exists(p, ec) || !fs::is_regular_file(p, ec)) return false;
    std::string lang = detect_code_lang(p);
    if (lang.empty()) return false;
    uint64_t sz = fs::file_size(p, ec);
    if (ec || sz > max_bytes) return false;
    std::ifstream ifs(p, std::ios::binary);
    if (!ifs) return false;
    char buf[4096];
    ifs.read(buf, sizeof(buf));
    std::streamsize n = ifs.gcount();
    for (std::streamsize i = 0; i < n; ++i) {
        if (buf[i] == '\0') return false;
    }
    return true;
}

inline std::string rel_path_utf8(const fs::path& base, const fs::path& p) {
    std::error_code ec;
    fs::path rel = fs::relative(p, base, ec);
    std::string out = ec ? wide_to_utf8(p.filename().wstring()) : wide_to_utf8(rel.wstring());
    if (out.empty() || out == ".") out = wide_to_utf8(p.filename().wstring());
    std::replace(out.begin(), out.end(), '\\', '/');
    return out;
}

inline std::vector<std::string> cp_split_lines(const std::string& content) {
    std::vector<std::string> lines;
    size_t start = 0;
    while (start <= content.size()) {
        size_t nl = content.find('\n', start);
        std::string line = (nl == std::string::npos) ? content.substr(start) : content.substr(start, nl - start);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        lines.push_back(std::move(line));
        if (nl == std::string::npos) break;
        start = nl + 1;
    }
    if (!lines.empty() && lines.back().empty() && !content.empty() && content.back() == '\n') {
        lines.pop_back();
    }
    return lines;
}

// Strip C-like comments and string/char literals while preserving layout length roughly for brace counting
inline std::string cp_strip_clike_line(const std::string& line, bool& in_block_comment, bool is_js) {
    std::string out;
    out.reserve(line.size());
    size_t n = line.size();
    bool in_str = false;
    char str_ch = 0;
    for (size_t i = 0; i < n; ++i) {
        char c = line[i];
        char next = (i + 1 < n) ? line[i + 1] : '\0';
        if (in_block_comment) {
            if (c == '*' && next == '/') {
                in_block_comment = false;
                ++i;
            }
            continue;
        }
        if (in_str) {
            if (c == '\\' && i + 1 < n) {
                ++i;
                continue;
            }
            if (c == str_ch) in_str = false;
            continue;
        }
        if (c == '/' && next == '/') {
            break;
        }
        if (c == '/' && next == '*') {
            in_block_comment = true;
            ++i;
            continue;
        }
        if (c == '"' || c == '\'' || (is_js && c == '`')) {
            in_str = true;
            str_ch = c;
            out.push_back(c);
            out.push_back(c); // empty placeholder so expressions like `= ""` remain syntactically visible
            continue;
        }
        out.push_back(c);
    }
    return out;
}

inline bool cp_is_control_keyword(const std::string& w) {
    static const std::unordered_set<std::string> kws = {
        "if", "else", "for", "while", "switch", "catch", "return", "case",
        "throw", "delete", "new", "sizeof", "alignof", "static_assert",
        "decltype", "typeof", "try", "finally", "do", "match", "loop",
        "select", "defer", "go", "with", "assert", "synchronized", "when"
    };
    return kws.find(w) != kws.end();
}

inline bool cp_is_type_keyword(const std::string& w) {
    return w == "class" || w == "struct" || w == "enum" || w == "interface" ||
           w == "trait" || w == "namespace" || w == "impl";
}

inline std::vector<std::string> cp_tokenize_words(const std::string& s) {
    std::vector<std::string> words;
    size_t i = 0, n = s.size();
    while (i < n) {
        if (cp_is_ident_char((unsigned char)s[i])) {
            size_t st = i;
            while (i < n && cp_is_ident_char((unsigned char)s[i])) ++i;
            words.push_back(s.substr(st, i - st));
        } else {
            ++i;
        }
    }
    return words;
}

inline std::string cp_extract_type_name(const std::string& code, std::string& kind_out) {
    auto words = cp_tokenize_words(code);
    for (size_t i = 0; i < words.size(); ++i) {
        if (words[i] == "enum" && i + 1 < words.size() && (words[i + 1] == "class" || words[i + 1] == "struct")) {
            kind_out = "enum";
            if (i + 2 < words.size()) return words[i + 2];
            return {};
        }
        if (cp_is_type_keyword(words[i])) {
            kind_out = words[i];
            if (i + 1 < words.size()) {
                // Handle Rust `impl Trait for Type`
                if (words[i] == "impl") {
                    for (size_t j = i + 1; j < words.size(); ++j) {
                        if (words[j] == "for" && j + 1 < words.size()) return words[j + 1];
                    }
                }
                return words[i + 1];
            }
            return {};
        }
    }
    return {};
}

// Extract Go `type Name struct/interface`
inline std::string cp_extract_go_type(const std::string& code, std::string& kind_out) {
    auto words = cp_tokenize_words(code);
    if (words.size() >= 3 && words[0] == "type" && (words[2] == "struct" || words[2] == "interface")) {
        kind_out = words[2];
        return words[1];
    }
    return {};
}

// Extract function/method name from a C-like declaration candidate (excluding control keywords)
inline std::string cp_extract_func_name(const std::string& code, const std::string& lang, bool is_method) {
    std::string trimmed = cp_trim(code);
    if (trimmed.empty() || trimmed[0] == '#' || trimmed[0] == '.') return {};

    // JS arrow function: (const|let|var) name = (...) =>
    if (lang == "js") {
        size_t eq = trimmed.find('=');
        size_t arrow = trimmed.find("=>");
        if (eq != std::string::npos && arrow != std::string::npos && arrow > eq) {
            std::string lhs = cp_trim(trimmed.substr(0, eq));
            auto ws = cp_tokenize_words(lhs);
            if (!ws.empty() && !cp_is_control_keyword(ws.back())) return ws.back();
        }
        size_t fp = trimmed.find("function");
        if (fp != std::string::npos) {
            size_t lp = trimmed.find('(', fp + 8);
            if (lp != std::string::npos) {
                std::string mid = cp_trim(trimmed.substr(fp + 8, lp - (fp + 8)));
                auto ws = cp_tokenize_words(mid);
                if (!ws.empty()) return ws.back();
            }
        }
    }

    // Rust `fn name(`
    if (lang == "rs") {
        auto ws = cp_tokenize_words(trimmed);
        for (size_t i = 0; i + 1 < ws.size(); ++i) {
            if (ws[i] == "fn") return ws[i + 1];
        }
        return {};
    }

    // Go `func (recv) Name(` or `func Name(`
    if (lang == "go") {
        size_t fp = trimmed.find("func ");
        if (fp == std::string::npos && trimmed.rfind("func(", 0) != 0) return {};
        size_t p = (fp != std::string::npos) ? (fp + 5) : 4;
        while (p < trimmed.size() && std::isspace((unsigned char)trimmed[p])) ++p;
        if (p < trimmed.size() && trimmed[p] == '(') {
            size_t rp = trimmed.find(')', p);
            if (rp == std::string::npos) return {};
            p = rp + 1;
            while (p < trimmed.size() && std::isspace((unsigned char)trimmed[p])) ++p;
        }
        size_t st = p;
        while (p < trimmed.size() && cp_is_ident_char((unsigned char)trimmed[p])) ++p;
        if (p > st) return trimmed.substr(st, p - st);
        return {};
    }

    // Reject obvious non-function statements
    if (trimmed.find('=') != std::string::npos) {
        size_t lp = trimmed.find('(');
        size_t eq = trimmed.find('=');
        if (eq < lp && trimmed.find("operator") == std::string::npos) return {};
    }

    size_t lp = trimmed.find('(');
    if (lp == std::string::npos) return {};
    // Make sure it's not a control flow statement
    {
        size_t i = 0;
        while (i < trimmed.size() && std::isspace((unsigned char)trimmed[i])) ++i;
        size_t st = i;
        while (i < trimmed.size() && cp_is_ident_char((unsigned char)trimmed[i])) ++i;
        std::string first_w = trimmed.substr(st, i - st);
        if (cp_is_control_keyword(first_w)) return {};
    }

    std::string before = cp_trim(trimmed.substr(0, lp));
    if (before.empty()) return {};

    // Handle `operator...`
    size_t op_pos = before.rfind("operator");
    if (op_pos != std::string::npos && (op_pos == 0 || !cp_is_ident_char((unsigned char)before[op_pos - 1]))) {
        return cp_trim(before.substr(op_pos));
    }

    // Extract identifier (and optional ~ for destructors, or strip Class:: prefix)
    size_t end = before.size();
    while (end > 0 && std::isspace((unsigned char)before[end - 1])) --end;
    size_t start = end;
    while (start > 0 && (cp_is_ident_char((unsigned char)before[start - 1]) || before[start - 1] == '~')) --start;
    if (start == end) return {};
    std::string name = before.substr(start, end - start);
    if (cp_is_control_keyword(name)) return {};

    // In C++ require either return type / template / qualifier OR constructor/destructor inside class
    if (lang == "cpp" || lang == "csjava") {
        if (!is_method && name[0] != '~') {
            auto ws = cp_tokenize_words(before.substr(0, start));
            bool has_colons = (start >= 2 && before[start - 1] == ':' && before[start - 2] == ':');
            if (ws.empty() && !has_colons) {
                return {};
            }
        }
    }
    return name;
}

inline void cp_index_clike(IndexedFile& idx) {
    struct ScopeFrame {
        int open_depth = 0; // brace_depth after pushing '{'
        std::string name;
        std::string kind;   // namespace | class | struct | enum | interface | trait | impl | fn | method
        int sym_idx = -1;
    };

    bool is_js = (idx.lang == "js");
    bool in_block_comment = false;
    int brace_depth = 0;
    std::vector<ScopeFrame> scopes;

    std::string pending_code;
    std::string pending_raw;
    int pending_start_line = 0;
    int pending_lines = 0;

    auto current_parent_name = [&]() -> std::string {
        for (int i = (int)scopes.size() - 1; i >= 0; --i) {
            if (!scopes[i].name.empty() && scopes[i].kind != "fn" && scopes[i].kind != "method") {
                return scopes[i].name;
            }
        }
        return {};
    };

    auto in_func_body = [&]() -> bool {
        for (const auto& sc : scopes) {
            if (sc.kind == "fn" || sc.kind == "method") return true;
        }
        return false;
    };

    auto in_type_scope = [&]() -> bool {
        if (scopes.empty()) return false;
        const std::string& k = scopes.back().kind;
        return k == "class" || k == "struct" || k == "interface" || k == "trait" || k == "impl";
    };

    auto clear_pending = [&]() {
        pending_code.clear();
        pending_raw.clear();
        pending_start_line = 0;
        pending_lines = 0;
    };

    for (size_t li = 0; li < idx.lines.size(); ++li) {
        int line_no = (int)li + 1;
        const std::string& raw = idx.lines[li];
        std::string trimmed_raw = cp_trim(raw);
        std::string code = cp_strip_clike_line(raw, in_block_comment, is_js);
        std::string trimmed_code = cp_trim(code);

        // Capture top-level includes/imports
        if (brace_depth == 0 && !trimmed_raw.empty()) {
            if (trimmed_raw.rfind("#include", 0) == 0 ||
                trimmed_raw.rfind("import ", 0) == 0 ||
                trimmed_raw.rfind("using namespace ", 0) == 0 ||
                trimmed_raw.rfind("use ", 0) == 0 ||
                trimmed_raw.rfind("package ", 0) == 0) {
                idx.includes.push_back(cp_collapse_ws(trimmed_raw, 100));
            }
        }

        // Count braces on this line and record new scope when '{' opens outside function body
        int open_count = 0;
        int close_count = 0;
        for (char c : code) {
            if (c == '{') ++open_count;
            else if (c == '}') ++close_count;
        }

        bool inside_fn = in_func_body();

        if (!inside_fn && !trimmed_code.empty() && trimmed_code[0] != '#') {
            bool is_decl_brace = (open_count > 0);
            if (is_decl_brace) {
                size_t brace_pos = trimmed_code.find('{');
                std::string head_code = (brace_pos != std::string::npos) ? trimmed_code.substr(0, brace_pos) : trimmed_code;
                std::string head_raw = raw;
                size_t rbp = head_raw.find('{');
                if (rbp != std::string::npos) head_raw = head_raw.substr(0, rbp);

                std::string full_code = pending_code.empty() ? head_code : (pending_code + " " + head_code);
                std::string full_raw = pending_raw.empty() ? head_raw : (pending_raw + " " + cp_trim(head_raw));
                int start_ln = (pending_start_line > 0) ? pending_start_line : line_no;

                std::string clean_fc = cp_trim(full_code);
                std::string sym_kind, sym_name;

                if (idx.lang == "go") {
                    sym_name = cp_extract_go_type(clean_fc, sym_kind);
                }
                if (sym_name.empty()) {
                    // Check type keywords before '(' (avoid `enum class` confused with function or template params)
                    size_t lp = clean_fc.find('(');
                    std::string pre_paren = (lp == std::string::npos) ? clean_fc : clean_fc.substr(0, lp);
                    if (pre_paren.find('=') == std::string::npos) {
                        sym_name = cp_extract_type_name(pre_paren, sym_kind);
                    }
                }
                bool is_method = in_type_scope();
                if (sym_name.empty()) {
                    sym_name = cp_extract_func_name(clean_fc, idx.lang, is_method);
                    if (!sym_name.empty()) sym_kind = is_method ? "method" : "fn";
                }

                if (!sym_name.empty() && !sym_kind.empty()) {
                    SymbolEntry sym;
                    sym.name = sym_name;
                    sym.kind = sym_kind;
                    sym.signature = cp_collapse_ws(cp_trim(full_raw), 118);
                    sym.start_line = start_ln;
                    sym.end_line = line_no;
                    sym.parent_scope = current_parent_name();

                    int sidx = (int)idx.symbols.size();
                    idx.symbols.push_back(std::move(sym));

                    // Advance depth and push scope frame for the matching '{'
                    brace_depth += open_count;
                    scopes.push_back({brace_depth - open_count + 1, sym_name, sym_kind, sidx});
                    for (int cc = 0; cc < close_count; ++cc) {
                        if (!scopes.empty() && brace_depth <= scopes.back().open_depth) {
                            idx.symbols[scopes.back().sym_idx].end_line = line_no;
                            scopes.pop_back();
                        }
                        brace_depth = (std::max)(0, brace_depth - 1);
                    }
                    clear_pending();
                    continue;
                }
                clear_pending();
            } else {
                // Accumulate multi-line declaration candidates (up to 4 lines) if no ';' terminator
                bool ends_semi = (!trimmed_code.empty() && trimmed_code.back() == ';');
                if (ends_semi) {
                    // Capture class/struct member field lines directly inside type scope
                    if (in_type_scope() && !scopes.empty() && brace_depth == scopes.back().open_depth &&
                        trimmed_raw.find("typedef ") != 0 && trimmed_raw.find("using ") != 0 &&
                        trimmed_raw.find("public:") != 0 && trimmed_raw.find("private:") != 0 &&
                        trimmed_raw.find("protected:") != 0 && trimmed_raw.find("friend ") != 0 &&
                        trimmed_code.find('(') == std::string::npos) {
                        MemberFieldEntry mf;
                        mf.line = line_no;
                        mf.scope = scopes.back().name;
                        mf.text = cp_collapse_ws(trimmed_raw, 100);
                        idx.fields.push_back(std::move(mf));
                    }
                    clear_pending();
                } else if (trimmed_code.find('(') != std::string::npos ||
                           trimmed_code.find("class ") != std::string::npos ||
                           trimmed_code.find("struct ") != std::string::npos ||
                           trimmed_code.find("enum ") != std::string::npos ||
                           trimmed_code.find("func ") != std::string::npos ||
                           trimmed_code.find("fn ") != std::string::npos ||
                           trimmed_code.find("impl ") != std::string::npos ||
                           trimmed_code.find("namespace ") != std::string::npos ||
                           pending_lines > 0) {
                    if (pending_lines == 0) pending_start_line = line_no;
                    if (pending_lines < 4) {
                        if (!pending_code.empty()) pending_code += " ";
                        pending_code += trimmed_code;
                        if (!pending_raw.empty()) pending_raw += " ";
                        pending_raw += trimmed_raw;
                        ++pending_lines;
                    } else {
                        clear_pending();
                    }
                } else {
                    clear_pending();
                }
            }
        } else {
            clear_pending();
        }

        // Standard brace tracking
        for (char c : code) {
            if (c == '{') {
                ++brace_depth;
            } else if (c == '}') {
                while (!scopes.empty() && brace_depth <= scopes.back().open_depth) {
                    idx.symbols[scopes.back().sym_idx].end_line = line_no;
                    scopes.pop_back();
                }
                brace_depth = (std::max)(0, brace_depth - 1);
            }
        }
    }

    int last_line = (int)idx.lines.size();
    while (!scopes.empty()) {
        idx.symbols[scopes.back().sym_idx].end_line = last_line;
        scopes.pop_back();
    }
}

inline void cp_index_python(IndexedFile& idx) {
    struct PyScope {
        int indent = 0;
        std::string name;
        std::string kind;
        int sym_idx = -1;
    };

    std::vector<PyScope> scopes;
    bool in_triple = false;
    std::string triple_delim;
    int prev_nonblank_line = 1;

    auto current_parent = [&]() -> std::string {
        for (int i = (int)scopes.size() - 1; i >= 0; --i) {
            if (scopes[i].kind == "class") return scopes[i].name;
        }
        return {};
    };

    for (size_t li = 0; li < idx.lines.size(); ++li) {
        int line_no = (int)li + 1;
        const std::string& raw = idx.lines[li];
        std::string trimmed = cp_trim(raw);

        if (in_triple) {
            if (raw.find(triple_delim) != std::string::npos) in_triple = false;
            continue;
        }
        if (trimmed.empty() || trimmed[0] == '#') continue;

        // Check triple-quoted string toggles (simple docstring handling)
        size_t q3d = trimmed.find("\"\"\"");
        size_t q3s = trimmed.find("'''");
        if (q3d != std::string::npos || q3s != std::string::npos) {
            std::string delim = (q3d != std::string::npos && (q3s == std::string::npos || q3d < q3s)) ? "\"\"\"" : "'''";
            size_t first = trimmed.find(delim);
            size_t second = trimmed.find(delim, first + 3);
            if (second == std::string::npos) {
                in_triple = true;
                triple_delim = delim;
                prev_nonblank_line = line_no;
                continue;
            }
        }

        int indent = 0;
        for (char c : raw) {
            if (c == ' ') ++indent;
            else if (c == '\t') indent += 4;
            else break;
        }

        // Close scopes whose indent >= current line's indent
        while (!scopes.empty() && indent <= scopes.back().indent) {
            idx.symbols[scopes.back().sym_idx].end_line = prev_nonblank_line;
            scopes.pop_back();
        }

        if (indent == 0 && (trimmed.rfind("import ", 0) == 0 || trimmed.rfind("from ", 0) == 0)) {
            idx.includes.push_back(cp_collapse_ws(trimmed, 100));
        }

        bool is_class = (trimmed.rfind("class ", 0) == 0);
        bool is_def = (trimmed.rfind("def ", 0) == 0 || trimmed.rfind("async def ", 0) == 0);
        if (is_class || is_def) {
            std::string kind = is_class ? "class" : (current_parent().empty() ? "fn" : "method");
            size_t kw_end = is_class ? 6 : (trimmed.rfind("async def ", 0) == 0 ? 10 : 4);
            size_t p = kw_end;
            while (p < trimmed.size() && cp_is_ident_char((unsigned char)trimmed[p])) ++p;
            std::string name = trimmed.substr(kw_end, p - kw_end);
            if (!name.empty()) {
                SymbolEntry sym;
                sym.name = name;
                sym.kind = kind;
                sym.signature = cp_collapse_ws(trimmed, 118);
                sym.start_line = line_no;
                sym.end_line = line_no;
                sym.parent_scope = current_parent();
                int sidx = (int)idx.symbols.size();
                idx.symbols.push_back(std::move(sym));
                scopes.push_back({indent, name, kind, sidx});
            }
        }
        prev_nonblank_line = line_no;
    }

    int last_line = (int)idx.lines.size();
    while (!scopes.empty()) {
        idx.symbols[scopes.back().sym_idx].end_line = last_line;
        scopes.pop_back();
    }
}

inline std::shared_ptr<IndexedFile> index_file_from_disk(const fs::path& canon) {
    std::error_code ec;
    auto mtime = fs::last_write_time(canon, ec);
    std::string raw = read_text_file(canon);
    auto idx = std::make_shared<IndexedFile>();
    idx->canonical_path = wide_to_utf8(canon.wstring());
    idx->mtime = mtime;
    idx->lang = detect_code_lang(canon);
    idx->lines = cp_split_lines(raw);

    if (idx->lang == "py") {
        cp_index_python(*idx);
    } else if (!idx->lang.empty() && idx->lang != "generic") {
        cp_index_clike(*idx);
    }
    return idx;
}

class CodePagerCache {
public:
    std::shared_ptr<const IndexedFile> get_or_index(const fs::path& path) {
        std::error_code ec;
        fs::path canon = fs::weakly_canonical(path, ec);
        if (ec || !cp_file_is_indexable(canon)) return nullptr;

        std::wstring key = canon.wstring();
        std::transform(key.begin(), key.end(), key.begin(), ::towlower);
        auto mtime = fs::last_write_time(canon, ec);

        {
            std::lock_guard<std::mutex> lk(mu_);
            auto it = map_.find(key);
            if (it != map_.end() && it->second->mtime == mtime) {
                return it->second;
            }
        }

        auto fresh = index_file_from_disk(canon);
        {
            std::lock_guard<std::mutex> lk(mu_);
            map_[key] = fresh;
        }
        return fresh;
    }

    void invalidate(const fs::path& path) {
        std::error_code ec;
        fs::path canon = fs::weakly_canonical(path, ec);
        std::wstring key = canon.wstring();
        std::transform(key.begin(), key.end(), key.begin(), ::towlower);
        std::lock_guard<std::mutex> lk(mu_);
        map_.erase(key);
    }

private:
    std::mutex mu_;
    std::unordered_map<std::wstring, std::shared_ptr<const IndexedFile>> map_;
};

inline CodePagerCache& code_pager_cache() {
    static CodePagerCache cache;
    return cache;
}

// --- TOOL 1: code_map (L0 Repo Map) ---
inline std::string code_pager_map(const fs::path& root, int max_depth, int budget_tokens) {
    std::error_code ec;
    if (!fs::exists(root, ec) || !fs::is_directory(root, ec)) {
        return "Error: not a directory: " + wide_to_utf8(root.wstring());
    }
    max_depth = std::clamp(max_depth, 1, 6);
    budget_tokens = (std::max)(200, budget_tokens);

    struct MapItem {
        std::string rel;
        bool is_code = false;
        std::shared_ptr<const IndexedFile> idx;
    };
    std::vector<MapItem> items;

    std::function<void(const fs::path&, int)> walk = [&](const fs::path& dir, int depth) {
        if (depth > max_depth || items.size() >= 300) return;
        std::error_code dec;
        for (const auto& entry : fs::directory_iterator(dir, dec)) {
            if (dec) break;
            std::string name_low = cp_to_lower(wide_to_utf8(entry.path().filename().wstring()));
            if (entry.is_directory(dec)) {
                if (is_ignored_dir(name_low)) continue;
                walk(entry.path(), depth + 1);
            } else if (entry.is_regular_file(dec)) {
                if (!cp_file_is_indexable(entry.path())) continue;
                auto idx = code_pager_cache().get_or_index(entry.path());
                if (!idx) continue;
                items.push_back({rel_path_utf8(root, entry.path()), idx->lang != "generic", idx});
            }
        }
    };
    walk(root, 1);

    std::sort(items.begin(), items.end(), [](const MapItem& a, const MapItem& b) {
        if (a.is_code != b.is_code) return a.is_code > b.is_code;
        if (a.idx->symbols.size() != b.idx->symbols.size()) return a.idx->symbols.size() > b.idx->symbols.size();
        if (a.idx->lines.size() != b.idx->lines.size()) return a.idx->lines.size() > b.idx->lines.size();
        return a.rel < b.rel;
    });

    std::ostringstream oss;
    oss << "# Repo Map: " << wide_to_utf8(root.filename().wstring())
        << " (" << items.size() << " files, depth<=" << max_depth << ")\n";

    std::string out = oss.str();
    int shown = 0;
    for (const auto& it : items) {
        std::string line = "- " + it.rel + " (" + std::to_string(it.idx->lines.size()) + "L)";
        std::vector<std::string> top_syms;
        int total_non_ns = 0;
        for (const auto& s : it.idx->symbols) {
            if (s.kind == "namespace") continue;
            ++total_non_ns;
            if (top_syms.size() < 6) top_syms.push_back(s.name);
        }
        if (!top_syms.empty()) {
            line += ": ";
            for (size_t i = 0; i < top_syms.size(); ++i) {
                if (i > 0) line += ", ";
                line += top_syms[i];
            }
            if (total_non_ns > (int)top_syms.size()) {
                line += " (+" + std::to_string(total_non_ns - (int)top_syms.size()) + ")";
            }
        }
        line += "\n";
        if (estimate_tokens(out + line) > budget_tokens - 30) {
            out += "... [Truncated: " + std::to_string((int)items.size() - shown) + " more files omitted for budget]\n";
            break;
        }
        out += line;
        ++shown;
    }
    return out;
}

// --- TOOL 2: code_skeleton (L1 File Skeleton) ---
inline std::string code_pager_skeleton(const fs::path& file, int budget_tokens) {
    auto idx = code_pager_cache().get_or_index(file);
    if (!idx) return "Error: cannot index file (missing, binary, or >1MB): " + wide_to_utf8(file.wstring());
    budget_tokens = (std::max)(200, budget_tokens);

    std::string fname = wide_to_utf8(file.filename().wstring());
    std::string out = "# Skeleton: " + fname + " (" + std::to_string(idx->lines.size()) + "L, "
                    + std::to_string(idx->symbols.size()) + " symbols)\n";

    auto try_append = [&](const std::string& chunk) -> bool {
        if (estimate_tokens(out + chunk) > budget_tokens - 28) return false;
        out += chunk;
        return true;
    };

    bool truncated = false;
    // Compact includes/imports
    if (!idx->includes.empty()) {
        size_t max_inc = std::min<size_t>(10, idx->includes.size());
        std::string inc_block;
        for (size_t i = 0; i < max_inc; ++i) inc_block += idx->includes[i] + "\n";
        if (idx->includes.size() > max_inc) {
            inc_block += "// ... (+" + std::to_string(idx->includes.size() - max_inc) + " more includes)\n";
        }
        if (!try_append(inc_block)) truncated = true;
    }

    if (idx->symbols.empty()) {
        // Generic fallback: show first ~40 lines with line numbers
        if (!truncated) {
            out += "\n(No structural symbols detected; previewing top lines)\n";
            for (size_t i = 0; i < idx->lines.size() && i < 40; ++i) {
                std::string ln = std::to_string(i + 1) + ": " + idx->lines[i].substr(0, 120) + "\n";
                if (!try_append(ln)) { truncated = true; break; }
            }
        }
    } else {
        std::vector<bool> emitted(idx->symbols.size(), false);
        for (size_t i = 0; i < idx->symbols.size() && !truncated; ++i) {
            if (emitted[i]) continue;
            const auto& sym = idx->symbols[i];
            if (sym.kind == "namespace") {
                emitted[i] = true;
                continue;
            }

            std::string range = "[L" + std::to_string(sym.start_line) + "-L" + std::to_string(sym.end_line) + "]";
            bool is_type = (sym.kind == "class" || sym.kind == "struct" || sym.kind == "enum" ||
                            sym.kind == "interface" || sym.kind == "trait" || sym.kind == "impl");
            if (is_type) {
                emitted[i] = true;
                std::string header = sym.kind + " " + sym.name + " " + range + " {\n";
                if (!try_append(header)) { truncated = true; break; }

                // Member fields (capped at 12 per class/struct)
                int field_shown = 0, field_total = 0;
                for (const auto& mf : idx->fields) {
                    if (mf.scope == sym.name && mf.line >= sym.start_line && mf.line <= sym.end_line) {
                        ++field_total;
                        if (field_shown < 12) {
                            std::string fl = "  " + mf.text + "\n";
                            if (!try_append(fl)) { truncated = true; break; }
                            ++field_shown;
                        }
                    }
                }
                if (truncated) break;
                if (field_total > field_shown) {
                    if (!try_append("  // ... (+" + std::to_string(field_total - field_shown) + " more fields)\n")) {
                        truncated = true;
                        break;
                    }
                }

                // Child methods belonging to this type
                for (size_t j = 0; j < idx->symbols.size(); ++j) {
                    if (emitted[j]) continue;
                    const auto& ch = idx->symbols[j];
                    if (ch.parent_scope == sym.name && ch.start_line >= sym.start_line && ch.end_line <= sym.end_line) {
                        emitted[j] = true;
                        std::string cr = "[L" + std::to_string(ch.start_line) + "-L" + std::to_string(ch.end_line) + "]";
                        std::string ml = "  " + ch.signature + " " + cr + " { ... }\n";
                        if (!try_append(ml)) { truncated = true; break; }
                    }
                }
                if (truncated) break;
                if (!try_append("}\n")) { truncated = true; break; }
            } else {
                emitted[i] = true;
                std::string fl = sym.signature + " " + range + " { ... }\n";
                if (!try_append(fl)) { truncated = true; break; }
            }
        }
    }

    if (truncated) {
        out += "... [Truncated at budget; use code_search or code_zoom with start_line/end_line]\n";
    }
    return out;
}

// --- TOOL 3: code_zoom (L2 Context Capsule) ---
inline std::string code_pager_zoom(
    const fs::path& file,
    const std::string& symbol_query,
    int start_line,
    int end_line,
    int budget_tokens) {

    auto idx = code_pager_cache().get_or_index(file);
    if (!idx) return "Error: cannot index file (missing, binary, or >1MB): " + wide_to_utf8(file.wstring());
    if (idx->lines.empty()) return "(File is empty: 0 lines)";

    budget_tokens = (std::max)(250, budget_tokens);
    int total_lines = (int)idx->lines.size();
    std::string fname = wide_to_utf8(file.filename().wstring());
    std::string header_label;
    std::string target_parent;
    int s_line = 1, e_line = total_lines;

    if (!symbol_query.empty()) {
        std::string ql = cp_to_lower(cp_trim(symbol_query));
        std::vector<int> exact_matches;
        std::vector<int> ci_matches;
        std::vector<int> sub_matches;

        for (int i = 0; i < (int)idx->symbols.size(); ++i) {
            const auto& sym = idx->symbols[i];
            std::string qual = sym.parent_scope.empty() ? sym.name : (sym.parent_scope + "::" + sym.name);
            if (sym.name == symbol_query || qual == symbol_query) exact_matches.push_back(i);
            else if (cp_to_lower(sym.name) == ql || cp_to_lower(qual) == ql) ci_matches.push_back(i);
            else if (cp_to_lower(sym.name).find(ql) != std::string::npos || cp_to_lower(qual).find(ql) != std::string::npos) {
                sub_matches.push_back(i);
            }
        }

        const auto& picked = !exact_matches.empty() ? exact_matches : (!ci_matches.empty() ? ci_matches : sub_matches);
        if (picked.empty()) {
            std::ostringstream err;
            err << "Symbol '" << symbol_query << "' not found in " << fname << ". Available symbols:\n";
            int shown = 0;
            for (const auto& s : idx->symbols) {
                if (s.kind == "namespace") continue;
                err << "- " << (s.parent_scope.empty() ? "" : s.parent_scope + "::") << s.name
                    << " [L" << s.start_line << "-L" << s.end_line << "]\n";
                if (++shown >= 10) break;
            }
            return err.str();
        }
        if (picked.size() > 1 && exact_matches.size() != 1) {
            std::ostringstream amb;
            amb << "Multiple symbols match '" << symbol_query << "' in " << fname << ". Specify one:\n";
            for (size_t i = 0; i < picked.size() && i < 12; ++i) {
                const auto& s = idx->symbols[picked[i]];
                amb << "- " << (s.parent_scope.empty() ? "" : s.parent_scope + "::") << s.name
                    << " (" << s.kind << ") [L" << s.start_line << "-L" << s.end_line << "]\n";
            }
            return amb.str();
        }

        const auto& sym = idx->symbols[picked[0]];
        s_line = std::clamp(sym.start_line, 1, total_lines);
        e_line = std::clamp(sym.end_line, s_line, total_lines);
        target_parent = sym.parent_scope;
        header_label = (sym.parent_scope.empty() ? "" : sym.parent_scope + "::") + sym.name;
    } else {
        s_line = std::clamp(start_line <= 0 ? 1 : start_line, 1, total_lines);
        e_line = std::clamp(end_line <= 0 ? s_line + 120 : end_line, s_line, total_lines);
        header_label = "L" + std::to_string(s_line) + "-L" + std::to_string(e_line);
        // Find enclosing parent scope if any
        for (const auto& s : idx->symbols) {
            if (s.kind != "namespace" && s.kind != "fn" && s.kind != "method" &&
                s.start_line <= s_line && s.end_line >= e_line) {
                target_parent = s.name;
                break;
            }
        }
    }

    int body_budget = (budget_tokens * 75) / 100;
    std::string out = "# Zoom: " + fname + " :: " + header_label + " [L" + std::to_string(s_line) + "-L" + std::to_string(e_line) + " / " + std::to_string(total_lines) + "L]\n";
    int last_shown = s_line - 1;
    std::string shown_body;

    for (int ln = s_line; ln <= e_line; ++ln) {
        std::string row = std::to_string(ln) + ": " + idx->lines[ln - 1] + "\n";
        if (ln > s_line && estimate_tokens(out + row) > body_budget) {
            out += "[Truncated at L" + std::to_string(last_shown) + "/L" + std::to_string(e_line)
                + "; call code_zoom with start_line=" + std::to_string(last_shown + 1)
                + " end_line=" + std::to_string(e_line) + " to continue]\n";
            break;
        }
        out += row;
        shown_body += idx->lines[ln - 1] + "\n";
        last_shown = ln;
    }

    // Remaining ~25% budget for [Context Signatures]
    std::string ctx;
    if (!target_parent.empty()) {
        int fc = 0;
        for (const auto& mf : idx->fields) {
            if (mf.scope == target_parent && (mf.line < s_line || mf.line > e_line)) {
                std::string fl = "  field " + target_parent + ": " + mf.text + " [L" + std::to_string(mf.line) + "]\n";
                if (estimate_tokens(out + "\n[Context Signatures]\n" + ctx + fl) > budget_tokens) break;
                ctx += fl;
                if (++fc >= 12) break;
            }
        }
    }

    // Reference matching against other symbols in the same file
    std::unordered_set<std::string> refs;
    for (auto& w : cp_tokenize_words(shown_body)) {
        if (w.size() >= 3) refs.insert(std::move(w));
    }
    int ref_shown = 0;
    for (const auto& sym : idx->symbols) {
        if (sym.kind == "namespace") continue;
        if (sym.start_line >= s_line && sym.end_line <= e_line) continue;
        if (refs.find(sym.name) == refs.end()) continue;
        std::string rl = "  " + sym.kind + " " + sym.name + ": " + sym.signature
                       + " [L" + std::to_string(sym.start_line) + "-L" + std::to_string(sym.end_line) + "]\n";
        if (estimate_tokens(out + "\n[Context Signatures]\n" + ctx + rl) > budget_tokens) break;
        ctx += rl;
        if (++ref_shown >= 12) break;
    }

    if (!ctx.empty()) {
        out += "\n[Context Signatures]\n" + ctx;
    }
    return out;
}

// --- TOOL 4: code_search ---
inline std::string code_pager_search(const fs::path& root, const std::string& query, int budget_tokens) {
    std::string q = cp_trim(query);
    if (q.empty()) return "Error: empty search query.";
    std::string ql = cp_to_lower(q);
    budget_tokens = (std::max)(200, budget_tokens);

    std::error_code ec;
    if (!fs::exists(root, ec)) return "Error: path not found: " + wide_to_utf8(root.wstring());

    std::string out = "# Search: \"" + q + "\"\n";
    int hits = 0;
    bool hit_limit = false;

    auto search_file = [&](const fs::path& fp, const fs::path& base) {
        if (hits >= 25 || hit_limit) return;
        if (!cp_file_is_indexable(fp)) return;
        auto idx = code_pager_cache().get_or_index(fp);
        if (!idx) return;
        std::string rel = rel_path_utf8(base, fp);
        for (size_t i = 0; i < idx->lines.size() && hits < 25; ++i) {
            if (cp_to_lower(idx->lines[i]).find(ql) != std::string::npos) {
                std::string snippet = cp_trim(idx->lines[i]);
                if (snippet.size() > 140) snippet = snippet.substr(0, 137) + "...";
                std::string row = rel + ":" + std::to_string(i + 1) + ": " + snippet + "\n";
                if (estimate_tokens(out + row) > budget_tokens - 20) {
                    hit_limit = true;
                    break;
                }
                out += row;
                ++hits;
            }
        }
    };

    if (fs::is_regular_file(root, ec)) {
        search_file(root, root.parent_path());
    } else if (fs::is_directory(root, ec)) {
        std::function<void(const fs::path&, int)> walk = [&](const fs::path& dir, int depth) {
            if (depth > 8 || hits >= 25 || hit_limit) return;
            std::error_code dec;
            for (const auto& entry : fs::directory_iterator(dir, dec)) {
                if (dec || hits >= 25 || hit_limit) break;
                std::string name_low = cp_to_lower(wide_to_utf8(entry.path().filename().wstring()));
                if (entry.is_directory(dec)) {
                    if (is_ignored_dir(name_low)) continue;
                    walk(entry.path(), depth + 1);
                } else if (entry.is_regular_file(dec)) {
                    search_file(entry.path(), root);
                }
            }
        };
        walk(root, 1);
    }

    if (hits == 0) return "No matches found for \"" + q + "\" in " + wide_to_utf8(root.wstring());
    if (hits >= 25 || hit_limit) out += "... [Reached limit: narrow query or path for more]\n";
    return out;
}

// --- TOOL 5: code_patch (Surgical Atomic In-Place Patch) ---
inline std::string code_pager_patch(
    const fs::path& file,
    const std::string& single_search,
    const std::string& single_replace,
    const Json& edits_arr,
    std::string& status_out) {

    std::error_code ec;
    if (!fs::exists(file, ec) || !fs::is_regular_file(file, ec)) {
        status_out = "error";
        return "File not found: " + wide_to_utf8(file.wstring());
    }

    struct PatchPair { std::string search; std::string replace; };
    std::vector<PatchPair> pairs;
    if (edits_arr.is_array() && !edits_arr.aval.empty()) {
        for (const auto& item : edits_arr.aval) {
            pairs.push_back({cp_crlf_to_lf(item.at("search").as_str()), cp_crlf_to_lf(item.at("replace").as_str())});
        }
    } else {
        pairs.push_back({cp_crlf_to_lf(single_search), cp_crlf_to_lf(single_replace)});
    }

    std::string raw = read_text_file(file);
    bool had_crlf = (raw.find("\r\n") != std::string::npos);
    std::string work = cp_crlf_to_lf(raw);
    std::string fname = wide_to_utf8(file.filename().wstring());

    auto line_of_offset = [&](const std::string& buf, size_t off) -> int {
        int ln = 1;
        for (size_t i = 0; i < off && i < buf.size(); ++i) {
            if (buf[i] == '\n') ++ln;
        }
        return ln;
    };

    std::vector<std::string> applied_ranges;
    for (size_t ei = 0; ei < pairs.size(); ++ei) {
        const auto& pr = pairs[ei];
        if (pr.search.empty()) {
            status_out = "error";
            return "Error: empty search block in " + fname + " (edit #" + std::to_string(ei + 1) + ").";
        }
        std::vector<size_t> positions;
        size_t pos = 0;
        while ((pos = work.find(pr.search, pos)) != std::string::npos) {
            positions.push_back(pos);
            pos += std::max<size_t>(1, pr.search.size());
        }
        if (positions.empty()) {
            status_out = "error";
            return "Search block not found in " + fname + " (edit #" + std::to_string(ei + 1)
                 + "). Call code_zoom to inspect exact lines.";
        }
        if (positions.size() > 1) {
            status_out = "error";
            std::ostringstream err;
            err << "Ambiguous search block in " << fname << " (edit #" << (ei + 1)
                << "): matched " << positions.size() << " times at lines ";
            for (size_t i = 0; i < positions.size(); ++i) {
                if (i > 0) err << ", ";
                err << "L" << line_of_offset(work, positions[i]);
            }
            err << ". Include surrounding context lines to make it unique.";
            return err.str();
        }

        size_t at = positions[0];
        int start_ln = line_of_offset(work, at);
        int rep_lines = 1 + (int)std::count(pr.replace.begin(), pr.replace.end(), '\n');
        int end_ln = start_ln + rep_lines - 1;
        work.replace(at, pr.search.size(), pr.replace);
        applied_ranges.push_back("L" + std::to_string(start_ln) + (end_ln > start_ln ? ("-L" + std::to_string(end_ln)) : ""));
    }

    std::string final_text = had_crlf ? cp_lf_to_crlf(work) : work;
    if (!write_text_file(file, final_text)) {
        status_out = "error";
        return "Failed to write patched file: " + wide_to_utf8(file.wstring());
    }
    code_pager_cache().invalidate(file);
    status_out = "done";

    std::ostringstream ok;
    ok << "Patched " << wide_to_utf8(file.wstring()) << " (" << pairs.size()
       << (pairs.size() == 1 ? " edit" : " edits") << " at ";
    for (size_t i = 0; i < applied_ranges.size(); ++i) {
        if (i > 0) ok << ", ";
        ok << applied_ranges[i];
    }
    ok << ")";
    return ok.str();
}

} // namespace hc
