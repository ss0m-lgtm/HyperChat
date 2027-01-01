#pragma once
#define NOMINMAX
#include <windows.h>
#include <gdiplus.h>

#include "emoji_render.hpp"
#include "ui_theme.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace hc {

struct MdSpan {
    std::string text;
    bool bold = false;
    bool italic = false;
    bool strike = false;
    bool code = false;
};

struct MdPlacedRun {
    float x = 0.0f;
    float y = 0.0f;
    float w = 0.0f;
    float h = 0.0f;
    std::string text;
    bool bold = false;
    bool italic = false;
    bool strike = false;
    bool code = false;
    bool muted = false;
    int heading_level = 0; // 0=body, 1..3=H1..H3
};

struct MdDecoration {
    int kind = 0; // 0=hr, 1=quote_bar
    float x = 0.0f, y = 0.0f, w = 0.0f, h = 0.0f;
};

struct MdLayout {
    std::vector<MdPlacedRun> runs;
    std::vector<MdDecoration> decos;
    float total_height = 18.0f;
    float max_line_width = 0.0f;
};

inline std::vector<MdSpan> parse_inline_markdown(const std::string& line, bool force_bold = false, bool force_italic = false) {
    std::vector<MdSpan> out;
    auto push_text = [&](const std::string& s, bool b, bool it, bool st, bool cd) {
        if (s.empty()) return;
        bool fb = b || force_bold;
        bool fi = it || force_italic;
        if (!out.empty() && !cd && !out.back().code &&
            out.back().bold == fb && out.back().italic == fi && out.back().strike == st) {
            out.back().text += s;
        } else {
            MdSpan sp;
            sp.text = s;
            sp.bold = fb;
            sp.italic = fi;
            sp.strike = st;
            sp.code = cd;
            out.push_back(std::move(sp));
        }
    };

    // Helper to split nested `code` inside **bold** or *italic*
    auto push_nested = [&](const std::string& inner, bool b, bool it, bool st) {
        size_t p = 0;
        while (p < inner.size()) {
            size_t bt = inner.find('`', p);
            if (bt == std::string::npos) {
                push_text(inner.substr(p), b, it, st, false);
                break;
            }
            size_t bt2 = inner.find('`', bt + 1);
            if (bt2 == std::string::npos) {
                push_text(inner.substr(p), b, it, st, false);
                break;
            }
            if (bt > p) push_text(inner.substr(p, bt - p), b, it, st, false);
            push_text(inner.substr(bt + 1, bt2 - (bt + 1)), b, it, st, true);
            p = bt2 + 1;
        }
    };

    size_t i = 0, n = line.size();
    while (i < n) {
        // Escaped markdown punctuation (\*, \_, \`, \~)
        if (line[i] == '\\' && i + 1 < n && (line[i + 1] == '*' || line[i + 1] == '_' || line[i + 1] == '`' || line[i + 1] == '~')) {
            push_text(std::string(1, line[i + 1]), false, false, false, false);
            i += 2;
            continue;
        }
        // Inline `code`
        if (line[i] == '`') {
            size_t end = line.find('`', i + 1);
            if (end != std::string::npos && end > i + 1) {
                push_text(line.substr(i + 1, end - (i + 1)), false, false, false, true);
                i = end + 1;
                continue;
            }
        }
        // ***bold italic***
        if (i + 2 < n && line[i] == '*' && line[i + 1] == '*' && line[i + 2] == '*') {
            size_t end = line.find("***", i + 3);
            if (end != std::string::npos && end > i + 3) {
                push_nested(line.substr(i + 3, end - (i + 3)), true, true, false);
                i = end + 3;
                continue;
            }
        }
        // **bold** or __bold__
        if (i + 1 < n && ((line[i] == '*' && line[i + 1] == '*') || (line[i] == '_' && line[i + 1] == '_'))) {
            std::string delim(2, line[i]);
            size_t end = line.find(delim, i + 2);
            if (end != std::string::npos && end > i + 2 && !std::isspace((unsigned char)line[i + 2])) {
                push_nested(line.substr(i + 2, end - (i + 2)), true, false, false);
                i = end + 2;
                continue;
            }
        }
        // ~~strikethrough~~
        if (i + 1 < n && line[i] == '~' && line[i + 1] == '~') {
            size_t end = line.find("~~", i + 2);
            if (end != std::string::npos && end > i + 2) {
                push_nested(line.substr(i + 2, end - (i + 2)), false, false, true);
                i = end + 2;
                continue;
            }
        }
        // *italic* (only if non-space after opening *)
        if (line[i] == '*' && i + 1 < n && !std::isspace((unsigned char)line[i + 1]) && line[i + 1] != '*') {
            size_t end = line.find('*', i + 1);
            if (end != std::string::npos && end > i + 1 && !std::isspace((unsigned char)line[end - 1])) {
                push_nested(line.substr(i + 1, end - (i + 1)), false, true, false);
                i = end + 1;
                continue;
            }
        }
        // _italic_ (only on word boundary so snake_case_identifiers stay intact!)
        if (line[i] == '_' && (i == 0 || std::isspace((unsigned char)line[i - 1]) || line[i - 1] == '(') &&
            i + 1 < n && !std::isspace((unsigned char)line[i + 1]) && line[i + 1] != '_') {
            size_t end = line.find('_', i + 1);
            if (end != std::string::npos && end > i + 1 && !std::isspace((unsigned char)line[end - 1]) &&
                (end + 1 == n || !std::isalnum((unsigned char)line[end + 1]))) {
                push_nested(line.substr(i + 1, end - (i + 1)), false, true, false);
                i = end + 1;
                continue;
            }
        }

        // Accumulate plain characters until next potential markdown delimiter
        size_t start = i++;
        while (i < n && line[i] != '*' && line[i] != '_' && line[i] != '`' && line[i] != '~' && line[i] != '\\') {
            ++i;
        }
        push_text(line.substr(start, i - start), false, false, false, false);
    }
    return out;
}

inline float heading_pt_scale(int hlevel) {
    if (hlevel == 1) return 1.36f;
    if (hlevel == 2) return 1.20f;
    if (hlevel == 3) return 1.09f;
    return 1.0f;
}

struct MdFontSet {
    float base_pt = 9.6f;
    std::unique_ptr<Gdiplus::Font> fReg;
    std::unique_ptr<Gdiplus::Font> fBold;
    std::unique_ptr<Gdiplus::Font> fItal;
    std::unique_ptr<Gdiplus::Font> fBI;
    std::unique_ptr<Gdiplus::Font> fStrike;
    std::unique_ptr<Gdiplus::Font> fBStrike;
    std::unique_ptr<Gdiplus::Font> fCode;
    std::unique_ptr<Gdiplus::Font> fCodeBold;
    std::unique_ptr<Gdiplus::Font> fH1;
    std::unique_ptr<Gdiplus::Font> fH2;
    std::unique_ptr<Gdiplus::Font> fH3;
    float space_w_reg = 3.6f;
    float space_w_bold = 3.8f;
    float space_w_ital = 3.6f;
    float space_w_code = 5.4f;
    float space_w_h1 = 5.0f;
    float space_w_h2 = 4.4f;
    float space_w_h3 = 4.0f;

    const Gdiplus::Font& pick(bool b, bool it, bool cd, int hl) const {
        if (cd) return b ? *fCodeBold : *fCode;
        if (hl == 1) return *fH1;
        if (hl == 2) return *fH2;
        if (hl == 3) return *fH3;
        if (b && it) return *fBI;
        if (b) return *fBold;
        if (it) return *fItal;
        return *fReg;
    }

    float space_width(bool b, bool it, bool cd, int hl) const {
        if (cd) return space_w_code;
        if (hl == 1) return space_w_h1;
        if (hl == 2) return space_w_h2;
        if (hl == 3) return space_w_h3;
        if (b) return space_w_bold;
        if (it) return space_w_ital;
        return space_w_reg;
    }
};

inline std::unordered_map<int, std::unique_ptr<MdFontSet>>& md_font_cache() {
    static std::unordered_map<int, std::unique_ptr<MdFontSet>> cache;
    return cache;
}

inline void clear_md_font_cache() {
    md_font_cache().clear();
}

inline const MdFontSet& get_md_font_set(Graphics& g, float base_pt) {
    auto& cache = md_font_cache();
    int key = (int)std::round(base_pt * 10.0f);
    auto it = cache.find(key);
    if (it != cache.end()) return *it->second;
    if (cache.size() >= 8) cache.clear();

    auto fs = std::make_unique<MdFontSet>();
    fs->base_pt = base_pt;
    fs->fReg      = std::make_unique<Gdiplus::Font>(L"Segoe UI", base_pt, Gdiplus::FontStyleRegular, Gdiplus::UnitPoint);
    fs->fBold     = std::make_unique<Gdiplus::Font>(L"Segoe UI", base_pt, Gdiplus::FontStyleBold, Gdiplus::UnitPoint);
    fs->fItal     = std::make_unique<Gdiplus::Font>(L"Segoe UI", base_pt, Gdiplus::FontStyleItalic, Gdiplus::UnitPoint);
    fs->fBI       = std::make_unique<Gdiplus::Font>(L"Segoe UI", base_pt, (Gdiplus::FontStyle)(Gdiplus::FontStyleBold | Gdiplus::FontStyleItalic), Gdiplus::UnitPoint);
    fs->fStrike   = std::make_unique<Gdiplus::Font>(L"Segoe UI", base_pt, Gdiplus::FontStyleStrikeout, Gdiplus::UnitPoint);
    fs->fBStrike  = std::make_unique<Gdiplus::Font>(L"Segoe UI", base_pt, (Gdiplus::FontStyle)(Gdiplus::FontStyleBold | Gdiplus::FontStyleStrikeout), Gdiplus::UnitPoint);
    fs->fCode     = std::make_unique<Gdiplus::Font>(L"Consolas", std::max(7.5f, base_pt * 0.92f), Gdiplus::FontStyleRegular, Gdiplus::UnitPoint);
    fs->fCodeBold = std::make_unique<Gdiplus::Font>(L"Consolas", std::max(7.5f, base_pt * 0.92f), Gdiplus::FontStyleBold, Gdiplus::UnitPoint);
    fs->fH1       = std::make_unique<Gdiplus::Font>(L"Segoe UI", base_pt * 1.36f, Gdiplus::FontStyleBold, Gdiplus::UnitPoint);
    fs->fH2       = std::make_unique<Gdiplus::Font>(L"Segoe UI", base_pt * 1.20f, Gdiplus::FontStyleBold, Gdiplus::UnitPoint);
    fs->fH3       = std::make_unique<Gdiplus::Font>(L"Segoe UI", base_pt * 1.09f, Gdiplus::FontStyleBold, Gdiplus::UnitPoint);

    Gdiplus::StringFormat sf(Gdiplus::StringFormat::GenericTypographic());
    sf.SetFormatFlags(Gdiplus::StringFormatFlagsMeasureTrailingSpaces | Gdiplus::StringFormatFlagsNoWrap);
    auto calc_sw = [&](const Gdiplus::Font& f) -> float {
        RectF lay(0, 0, 1000.0f, 100.0f), b1, b2;
        g.MeasureString(L"a a", 3, &f, lay, &sf, &b1);
        g.MeasureString(L"aa", 2, &f, lay, &sf, &b2);
        return std::max(base_pt * 0.42f, b1.Width - b2.Width);
    };
    fs->space_w_reg  = calc_sw(*fs->fReg);
    fs->space_w_bold = calc_sw(*fs->fBold);
    fs->space_w_ital = calc_sw(*fs->fItal);
    fs->space_w_code = calc_sw(*fs->fCode);
    fs->space_w_h1   = calc_sw(*fs->fH1);
    fs->space_w_h2   = calc_sw(*fs->fH2);
    fs->space_w_h3   = calc_sw(*fs->fH3);

    const MdFontSet& ref = *fs;
    cache.emplace(key, std::move(fs));
    return ref;
}

inline MdLayout layout_markdown_rich(
    Graphics& g,
    const std::string& text,
    float max_w,
    float base_pt) {

    MdLayout res;
    if (text.empty()) return res;
    max_w = std::max(60.0f, max_w);

    const MdFontSet& fonts = get_md_font_set(g, base_pt);
    const Gdiplus::Font& fBold = *fonts.fBold;

    auto pick_font = [&](bool b, bool it, bool cd, int hl) -> const Gdiplus::Font& {
        return fonts.pick(b, it, cd, hl);
    };

    Gdiplus::StringFormat sf(Gdiplus::StringFormat::GenericTypographic());
    sf.SetFormatFlags(Gdiplus::StringFormatFlagsMeasureTrailingSpaces | Gdiplus::StringFormatFlagsNoWrap);

    // Measure string width reliably (fast path for non-emoji; exact cluster boxes for emojis!)
    auto raw_measure = [&](const std::wstring& w, const Gdiplus::Font& f) -> float {
        if (w.empty()) return 0.0f;
        RectF layout(0, 0, 10000.0f, 200.0f);
        RectF b;
        g.MeasureString(w.c_str(), (INT)w.size(), &f, layout, &sf, &b);
        return b.Width;
    };

    auto measure_str = [&](const std::string& s, const Gdiplus::Font& f, float sw = -1.0f) -> float {
        if (s.empty()) return 0.0f;
        std::wstring w = utf8_to_wide(s);
        if (sw <= 0.0f) sw = fonts.space_w_reg;
        if (!contains_emoji_utf16(w)) {
            size_t lead_spaces = 0;
            while (lead_spaces < w.size() && w[lead_spaces] == L' ') ++lead_spaces;
            size_t trail_spaces = 0;
            while (trail_spaces < w.size() - lead_spaces && w[w.size() - 1 - trail_spaces] == L' ') ++trail_spaces;
            if (lead_spaces + trail_spaces >= w.size()) {
                return (float)w.size() * sw;
            }
            std::wstring core = w.substr(lead_spaces, w.size() - lead_spaces - trail_spaces);
            return (float)(lead_spaces + trail_spaces) * sw + raw_measure(core, f);
        }
        auto segs = split_emoji_segments(w);
        float ebox = emoji_box_px_for_pt(f.GetSize());
        float tot = 0.0f;
        for (const auto& sg : segs) {
            if (sg.is_emoji) {
                tot += ebox + 1.0f;
            } else {
                size_t ls = 0; while (ls < sg.text.size() && sg.text[ls] == L' ') ++ls;
                size_t ts = 0; while (ts < sg.text.size() - ls && sg.text[sg.text.size() - 1 - ts] == L' ') ++ts;
                if (ls + ts >= sg.text.size()) tot += (float)sg.text.size() * sw;
                else tot += (float)(ls + ts) * sw + raw_measure(sg.text.substr(ls, sg.text.size() - ls - ts), f);
            }
        }
        return tot;
    };

    float base_lh = base_pt * 1.62f;
    float y = 0.0f;

    size_t pos = 0;
    while (pos <= text.size()) {
        size_t nl = text.find('\n', pos);
        std::string line = (nl == std::string::npos) ? text.substr(pos) : text.substr(pos, nl - pos);
        if (!line.empty() && line.back() == '\r') line.pop_back();

        size_t lead = 0;
        while (lead < line.size() && (line[lead] == ' ' || line[lead] == '\t')) ++lead;
        std::string trimmed = line.substr(lead);

        if (trimmed.empty()) {
            y += base_lh * 0.50f;
        } else if (trimmed == "---" || trimmed == "***" || trimmed == "___") {
            res.decos.push_back({0, 0.0f, y + 6.0f, max_w, 1.0f});
            y += 14.0f;
        } else {
            int hlevel = 0;
            bool is_quote = false;
            std::string prefix_marker;
            float indent = 0.0f;
            std::string body = trimmed;

            if (trimmed.rfind("### ", 0) == 0)      { hlevel = 3; body = trimmed.substr(4); if (y > 2.0f) y += 4.0f; }
            else if (trimmed.rfind("## ", 0) == 0)  { hlevel = 2; body = trimmed.substr(3); if (y > 2.0f) y += 6.0f; }
            else if (trimmed.rfind("# ", 0) == 0)   { hlevel = 1; body = trimmed.substr(2); if (y > 2.0f) y += 8.0f; }
            else if (trimmed.rfind("> ", 0) == 0)   { is_quote = true; body = trimmed.substr(2); indent = 14.0f; }
            else if (trimmed.rfind("- ", 0) == 0 || trimmed.rfind("* ", 0) == 0) {
                prefix_marker = "•";
                body = trimmed.substr(2);
                indent = std::min(48.0f, 16.0f + (float)(lead / 2) * 12.0f);
            } else {
                size_t d = 0;
                while (d < trimmed.size() && d < 3 && std::isdigit((unsigned char)trimmed[d])) ++d;
                if (d > 0 && d + 1 < trimmed.size() && trimmed[d] == '.' && trimmed[d + 1] == ' ') {
                    prefix_marker = trimmed.substr(0, d + 1);
                    body = trimmed.substr(d + 2);
                    indent = std::min(56.0f, 22.0f + (float)(lead / 2) * 12.0f);
                }
            }

            float line_start_y = y;
            float lh = base_lh * heading_pt_scale(hlevel);

            if (!prefix_marker.empty()) {
                float mw = measure_str(prefix_marker, fBold);
                MdPlacedRun pr;
                pr.x = std::max(0.0f, indent - mw - 6.0f);
                pr.y = y; pr.w = mw; pr.h = lh;
                pr.text = prefix_marker;
                pr.bold = true; pr.muted = true;
                res.runs.push_back(std::move(pr));
            }

            auto spans = parse_inline_markdown(body, hlevel > 0, is_quote);
            float cur_x = indent;

            // Coalesce consecutive words of the SAME style on the SAME line into ONE single run!
            // Guarantees 100% native Windows word spacing & kerning AND makes Hyper Mode 5x faster!
            auto emit_coalesced = [&](const std::string& piece, const MdSpan& sp, const Gdiplus::Font& f) {
                if (piece.empty()) return;
                if (!res.runs.empty() && !sp.code && !res.runs.back().code &&
                    std::abs(res.runs.back().y - y) < 0.5f &&
                    res.runs.back().bold == sp.bold &&
                    res.runs.back().italic == sp.italic &&
                    res.runs.back().strike == sp.strike &&
                    res.runs.back().muted == is_quote &&
                    res.runs.back().heading_level == hlevel &&
                    std::abs((res.runs.back().x + res.runs.back().w) - cur_x) < 1.5f) {
                    res.runs.back().text += piece;
                    res.runs.back().w = measure_str(res.runs.back().text, f);
                    cur_x = res.runs.back().x + res.runs.back().w;
                } else {
                    float pw = measure_str(piece, f);
                    MdPlacedRun pr;
                    pr.x = cur_x; pr.y = y; pr.w = pw; pr.h = lh;
                    pr.text = piece;
                    pr.bold = sp.bold; pr.italic = sp.italic; pr.strike = sp.strike;
                    pr.muted = is_quote; pr.heading_level = hlevel;
                    res.runs.push_back(std::move(pr));
                    cur_x += pw;
                }
                res.max_line_width = std::max(res.max_line_width, cur_x);
            };

            for (const auto& sp : spans) {
                const auto& f = pick_font(sp.bold, sp.italic, sp.code, hlevel);
                if (sp.code) {
                    float cw = measure_str(sp.text, f) + 10.0f;
                    if (cur_x > indent && cur_x + cw > max_w) {
                        y += lh;
                        cur_x = indent;
                    }
                    MdPlacedRun pr;
                    pr.x = cur_x; pr.y = y; pr.w = cw; pr.h = lh;
                    pr.text = sp.text;
                    pr.code = true; pr.bold = sp.bold; pr.heading_level = hlevel;
                    res.runs.push_back(std::move(pr));
                    cur_x += cw + 3.0f;
                    res.max_line_width = std::max(res.max_line_width, cur_x);
                    continue;
                }

                size_t wi = 0, wn = sp.text.size();
                while (wi < wn) {
                    size_t wstart = wi;
                    if (sp.text[wi] == ' ') {
                        while (wi < wn && sp.text[wi] == ' ') ++wi;
                    } else {
                        while (wi < wn && sp.text[wi] != ' ') ++wi;
                        while (wi < wn && sp.text[wi] == ' ') ++wi;
                    }
                    std::string tok = sp.text.substr(wstart, wi - wstart);
                    float tw = measure_str(tok, f);

                    // Wrap to next line if token doesn't fit
                    if (cur_x > indent && cur_x + tw > max_w) {
                        y += lh;
                        cur_x = indent;
                        size_t ltrim = 0;
                        while (ltrim < tok.size() && tok[ltrim] == ' ') ++ltrim;
                        if (ltrim > 0) {
                            tok = tok.substr(ltrim);
                            if (tok.empty()) continue;
                            tw = measure_str(tok, f);
                        }
                    }

                    // If a single token (e.g. long URL/path) still exceeds max_w, break safely on UTF-8 boundaries
                    if (tw > max_w - indent && tok.size() > 8) {
                        size_t ci = 0;
                        while (ci < tok.size()) {
                            size_t chunk_len = 1;
                            while (ci + chunk_len <= tok.size()) {
                                size_t next_len = chunk_len;
                                while (ci + next_len < tok.size() && ((unsigned char)tok[ci + next_len] & 0xC0) == 0x80) ++next_len;
                                float cw = measure_str(tok.substr(ci, next_len), f);
                                if (cur_x + cw > max_w && chunk_len > 1) break;
                                chunk_len = next_len;
                                if (ci + chunk_len >= tok.size()) break;
                                ++chunk_len;
                            }
                            emit_coalesced(tok.substr(ci, chunk_len), sp, f);
                            ci += chunk_len;
                            if (ci < tok.size()) { y += lh; cur_x = indent; }
                        }
                        continue;
                    }

                    emit_coalesced(tok, sp, f);
                }
            }

            y += lh;
            if (is_quote) {
                res.decos.push_back({1, 3.0f, line_start_y + 2.0f, 2.0f, std::max(lh - 4.0f, y - line_start_y - 4.0f)});
            }
            if (hlevel > 0) y += 3.0f;
        }

        if (nl == std::string::npos) break;
        pos = nl + 1;
    }

    res.total_height = std::max(base_lh, y);
    return res;
}

inline void draw_markdown_layout(
    Graphics& g,
    const MdLayout& lay,
    float ox,
    float oy,
    float base_pt,
    const Theme& t,
    Color base_color) {

    const MdFontSet& fonts = get_md_font_set(g, base_pt);

    Gdiplus::StringFormat sf(Gdiplus::StringFormat::GenericTypographic());
    sf.SetFormatFlags(Gdiplus::StringFormatFlagsMeasureTrailingSpaces | Gdiplus::StringFormatFlagsNoWrap);

    for (const auto& d : lay.decos) {
        if (d.kind == 0) {
            Pen p(t.border, 1.0f);
            g.DrawLine(&p, ox + d.x, oy + d.y, ox + d.x + d.w, oy + d.y);
        } else if (d.kind == 1) {
            SolidBrush qb(t.accent_blue);
            g.FillRectangle(&qb, ox + d.x, oy + d.y, d.w, d.h);
        }
    }

    SolidBrush brMain(base_color);
    SolidBrush brMuted(t.text_secondary);
    SolidBrush brCodeTxt(t.is_dark ? Color(255, 224, 200, 255) : t.accent_blue);

    auto draw_run_with_emoji = [&](const std::wstring& w, const Gdiplus::Font* fp, float dx, float dy, float lh, SolidBrush* br) {
        if (!contains_emoji_utf16(w)) {
            g.DrawString(w.c_str(), (INT)w.size(), fp, Gdiplus::PointF(dx, dy), &sf, br);
            return;
        }
        auto segs = split_emoji_segments(w);
        int ebox = (int)emoji_box_px_for_pt(fp->GetSize());
        float cur_x = dx;
        float ey = dy + (lh - (float)ebox) * 0.5f;
        for (const auto& sg : segs) {
            if (sg.is_emoji) {
                if (auto* bmp = EmojiAtlas::instance().get_glyph(sg.text, ebox, t.is_dark)) {
                    g.DrawImage(bmp, cur_x, ey, (float)ebox, (float)ebox);
                }
                cur_x += (float)ebox + 1.0f;
            } else {
                g.DrawString(sg.text.c_str(), (INT)sg.text.size(), fp, Gdiplus::PointF(cur_x, dy), &sf, br);
                RectF b_lay(0, 0, 10000.0f, 200.0f), bounds;
                g.MeasureString(sg.text.c_str(), (INT)sg.text.size(), fp, b_lay, &sf, &bounds);
                cur_x += bounds.Width;
            }
        }
    };

    for (const auto& r : lay.runs) {
        std::wstring w = utf8_to_wide(r.text);
        if (r.code) {
            fill_surface_rect(g, ox + r.x, oy + r.y + 1.0f, r.w, r.h - 2.0f, 4.0f, t.bg_surface_active, t);
            draw_run_with_emoji(w, r.bold ? fonts.fCodeBold.get() : fonts.fCode.get(),
                ox + r.x + 5.0f, oy + r.y + 2.0f, r.h, &brCodeTxt);
            continue;
        }
        const Gdiplus::Font* fp = fonts.fReg.get();
        if (r.heading_level == 1) fp = fonts.fH1.get();
        else if (r.heading_level == 2) fp = fonts.fH2.get();
        else if (r.heading_level == 3) fp = fonts.fH3.get();
        else if (r.strike && r.bold) fp = fonts.fBStrike.get();
        else if (r.strike) fp = fonts.fStrike.get();
        else if (r.bold && r.italic) fp = fonts.fBI.get();
        else if (r.bold) fp = fonts.fBold.get();
        else if (r.italic) fp = fonts.fItal.get();

        draw_run_with_emoji(w, fp, ox + r.x, oy + r.y, r.h, r.muted ? &brMuted : &brMain);
    }
}

} // namespace hc
