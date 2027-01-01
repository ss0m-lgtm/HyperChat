#pragma once
#define NOMINMAX
#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>
#include <wincodec.h>
#include <gdiplus.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace hc {

struct TextRunSegment {
    bool is_emoji = false;
    std::wstring text;
};

inline float emoji_box_px_for_pt(float font_pt) {
    return std::max(14.0f, std::round(font_pt * (96.0f / 72.0f) * 1.18f));
}

inline bool is_regional_indicator(uint32_t cp) {
    return cp >= 0x1F1E6 && cp <= 0x1F1FF;
}

inline bool is_skin_tone_mod(uint32_t cp) {
    return cp >= 0x1F3FB && cp <= 0x1F3FF;
}

inline bool is_emoji_tag_char(uint32_t cp) {
    return (cp >= 0xE0020 && cp <= 0xE007F);
}

inline bool is_keycap_base(uint32_t cp) {
    return (cp >= '0' && cp <= '9') || cp == '#' || cp == '*';
}

inline bool is_emoji_codepoint(uint32_t cp) {
    if (cp >= 0x1F000 && cp <= 0x1FAFF) return true;
    if (cp >= 0x231A && cp <= 0x231B) return true;
    if (cp >= 0x23E9 && cp <= 0x23FA) return true;
    if (cp >= 0x2600 && cp <= 0x27BF) {
        if (cp == 0x2713 || cp == 0x2715) return false; // Keep crisp UI check/close marks in main font
        return true;
    }
    if (cp == 0x2B50 || cp == 0x2B55 || cp == 0x2934 || cp == 0x2935 ||
        cp == 0x3030 || cp == 0x303D || cp == 0x3297 || cp == 0x3299) {
        return true;
    }
    return false;
}

inline uint32_t decode_utf16_cp(const std::wstring& w, size_t i, size_t& out_len) {
    wchar_t c = w[i];
    if (c >= 0xD800 && c <= 0xDBFF && i + 1 < w.size()) {
        wchar_t lo = w[i + 1];
        if (lo >= 0xDC00 && lo <= 0xDFFF) {
            out_len = 2;
            return 0x10000u + (((uint32_t)(c - 0xD800) << 10) | (uint32_t)(lo - 0xDC00));
        }
    }
    out_len = 1;
    return (uint32_t)c;
}

// Ultra-fast single-pass check; returns false immediately for 99% of UI labels
inline bool contains_emoji_utf16(const std::wstring& w) {
    for (size_t i = 0; i < w.size(); ++i) {
        wchar_t c = w[i];
        if (c < 0x2000) {
            if (is_keycap_base((uint32_t)c)) {
                if (i + 1 < w.size() && w[i + 1] == 0x20E3) return true;
                if (i + 2 < w.size() && w[i + 1] == 0xFE0F && w[i + 2] == 0x20E3) return true;
            }
            continue;
        }
        if (c >= 0xD800 && c <= 0xDBFF) return true;
        if (c == 0xFE0F || c == 0x20E3) return true;
        if (is_emoji_codepoint((uint32_t)c)) return true;
    }
    return false;
}

inline std::vector<TextRunSegment> split_emoji_segments(const std::wstring& w) {
    std::vector<TextRunSegment> segs;
    size_t i = 0, n = w.size();
    std::wstring cur_text;

    auto flush_text = [&]() {
        if (!cur_text.empty()) {
            segs.push_back({false, std::move(cur_text)});
            cur_text.clear();
        }
    };

    while (i < n) {
        size_t len = 1;
        uint32_t cp = decode_utf16_cp(w, i, len);

        // Keycap sequence: [0-9#*] [FE0F]? 20E3
        if (is_keycap_base(cp)) {
            if (i + len < n && w[i + len] == 0x20E3) {
                flush_text();
                segs.push_back({true, w.substr(i, len + 1)});
                i += len + 1;
                continue;
            }
            if (i + len + 1 < n && w[i + len] == 0xFE0F && w[i + len + 1] == 0x20E3) {
                flush_text();
                segs.push_back({true, w.substr(i, len + 2)});
                i += len + 2;
                continue;
            }
        }

        // Check if this codepoint starts an emoji cluster
        bool starts_emoji = is_emoji_codepoint(cp);
        if (!starts_emoji && i + len < n && w[i + len] == 0xFE0F) {
            starts_emoji = true;
        }

        if (!starts_emoji) {
            cur_text.append(w, i, len);
            i += len;
            continue;
        }

        flush_text();
        size_t start = i;
        i += len;

        // Regional indicator flag pair
        if (is_regional_indicator(cp) && i < n) {
            size_t len2 = 1;
            uint32_t cp2 = decode_utf16_cp(w, i, len2);
            if (is_regional_indicator(cp2)) i += len2;
        }

        // Consume variation selectors, skin-tone modifiers, tag sequences, and ZWJ chains
        while (i < n) {
            size_t nlen = 1;
            uint32_t ncp = decode_utf16_cp(w, i, nlen);
            if (ncp == 0xFE0F || ncp == 0xFE0E || ncp == 0x20E3 ||
                is_skin_tone_mod(ncp) || is_emoji_tag_char(ncp)) {
                i += nlen;
                continue;
            }
            if (ncp == 0x200D && i + nlen < n) { // ZWJ + next emoji
                i += nlen;
                size_t jlen = 1;
                decode_utf16_cp(w, i, jlen);
                i += jlen;
                continue;
            }
            break;
        }
        segs.push_back({true, w.substr(start, i - start)});
    }
    flush_text();
    return segs;
}

// === Full-Color Software Emoji Atlas (0% GPU, lazy-loaded d2d1/dwrite ONLY on first emoji!) ===
class EmojiAtlas {
public:
    static EmojiAtlas& instance() {
        static EmojiAtlas atlas;
        return atlas;
    }

    ~EmojiAtlas() {
        clear();
    }

    void clear() {
        glyph_cache_.clear();
        for (auto& kv : fmt_cache_) {
            if (kv.second) kv.second->Release();
        }
        fmt_cache_.clear();
        if (wic_factory_) { wic_factory_->Release(); wic_factory_ = nullptr; }
        if (dwrite_factory_) { dwrite_factory_->Release(); dwrite_factory_ = nullptr; }
        if (d2d_factory_) { d2d_factory_->Release(); d2d_factory_ = nullptr; }
        ready_ = false;
        tried_init_ = false;
    }

    Gdiplus::Bitmap* get_glyph(const std::wstring& grapheme, int px_size, bool /*is_dark*/) {
        if (grapheme.empty()) return nullptr;
        int box = std::max(14, px_size);
        Key key{grapheme, box};
        auto it = glyph_cache_.find(key);
        if (it != glyph_cache_.end()) return it->second.get();

        if (!ensure_factories()) return nullptr;
        if (glyph_cache_.size() >= 256) glyph_cache_.clear();

        IDWriteTextFormat* fmt = get_text_format(box);
        if (!fmt) return nullptr;

        IWICBitmap* wic_bmp = nullptr;
        HRESULT hr = wic_factory_->CreateBitmap(
            (UINT)box, (UINT)box, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &wic_bmp);
        if (FAILED(hr) || !wic_bmp) return nullptr;

        D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_SOFTWARE,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
            96.0f, 96.0f);

        ID2D1RenderTarget* rt = nullptr;
        hr = d2d_factory_->CreateWicBitmapRenderTarget(wic_bmp, props, &rt);
        if (FAILED(hr) || !rt) {
            wic_bmp->Release();
            return nullptr;
        }

        ID2D1SolidColorBrush* brush = nullptr;
        rt->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f), &brush);

        rt->BeginDraw();
        rt->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
        D2D1_RECT_F rc = D2D1::RectF(0.0f, 0.0f, (float)box, (float)box);
        if (brush) {
            rt->DrawText(
                grapheme.c_str(),
                (UINT32)grapheme.size(),
                fmt,
                rc,
                brush,
                (D2D1_DRAW_TEXT_OPTIONS)0x00000004 /* D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT */);
        }
        hr = rt->EndDraw();

        if (brush) brush->Release();
        rt->Release();

        if (FAILED(hr)) {
            wic_bmp->Release();
            return nullptr;
        }

        WICRect wrc{0, 0, box, box};
        IWICBitmapLock* lock = nullptr;
        hr = wic_bmp->Lock(&wrc, WICBitmapLockRead, &lock);
        if (FAILED(hr) || !lock) {
            wic_bmp->Release();
            return nullptr;
        }

        UINT buf_sz = 0, stride = 0;
        BYTE* src_ptr = nullptr;
        lock->GetStride(&stride);
        hr = lock->GetDataPointer(&buf_sz, &src_ptr);

        std::unique_ptr<Gdiplus::Bitmap> gdip_bmp;
        if (SUCCEEDED(hr) && src_ptr) {
            gdip_bmp = std::make_unique<Gdiplus::Bitmap>(box, box, PixelFormat32bppPARGB);
            Gdiplus::Rect gr(0, 0, box, box);
            Gdiplus::BitmapData bd{};
            if (gdip_bmp->LockBits(&gr, Gdiplus::ImageLockModeWrite, PixelFormat32bppPARGB, &bd) == Gdiplus::Ok) {
                BYTE* dst_ptr = static_cast<BYTE*>(bd.Scan0);
                UINT copy_bytes = std::min<UINT>(stride, (UINT)std::abs(bd.Stride));
                for (int row = 0; row < box; ++row) {
                    std::memcpy(dst_ptr + row * bd.Stride, src_ptr + row * stride, copy_bytes);
                }
                gdip_bmp->UnlockBits(&bd);
            } else {
                gdip_bmp.reset();
            }
        }

        lock->Release();
        wic_bmp->Release();

        Gdiplus::Bitmap* raw = gdip_bmp.get();
        glyph_cache_.emplace(std::move(key), std::move(gdip_bmp));
        return raw;
    }

private:
    struct Key {
        std::wstring grapheme;
        int px_size;
        bool operator==(const Key& o) const {
            return px_size == o.px_size && grapheme == o.grapheme;
        }
    };
    struct KeyHash {
        size_t operator()(const Key& k) const {
            size_t h = std::hash<std::wstring>{}(k.grapheme);
            h ^= std::hash<int>{}(k.px_size) + 0x9e3779b9 + (h << 6) + (h >> 2);
            return h;
        }
    };

    bool tried_init_ = false;
    bool ready_ = false;
    ID2D1Factory* d2d_factory_ = nullptr;
    IDWriteFactory* dwrite_factory_ = nullptr;
    IWICImagingFactory* wic_factory_ = nullptr;
    std::unordered_map<int, IDWriteTextFormat*> fmt_cache_;
    std::unordered_map<Key, std::unique_ptr<Gdiplus::Bitmap>, KeyHash> glyph_cache_;

    using D2D1CreateFactoryFn = HRESULT(WINAPI*)(D2D1_FACTORY_TYPE, REFIID, const D2D1_FACTORY_OPTIONS*, void**);
    using DWriteCreateFactoryFn = HRESULT(WINAPI*)(DWRITE_FACTORY_TYPE, REFIID, IUnknown**);

    bool ensure_factories() {
        if (ready_) return true;
        if (tried_init_) return false;
        tried_init_ = true;

        HMODULE hD2D = LoadLibraryW(L"d2d1.dll");
        HMODULE hDW = LoadLibraryW(L"dwrite.dll");
        if (!hD2D || !hDW) return false;

        auto fnD2D = reinterpret_cast<D2D1CreateFactoryFn>(GetProcAddress(hD2D, "D2D1CreateFactory"));
        auto fnDW = reinterpret_cast<DWriteCreateFactoryFn>(GetProcAddress(hDW, "DWriteCreateFactory"));
        if (!fnD2D || !fnDW) return false;

        HRESULT hr = fnD2D(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory), nullptr,
            reinterpret_cast<void**>(&d2d_factory_));
        if (FAILED(hr) || !d2d_factory_) return false;

        hr = fnDW(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
            reinterpret_cast<IUnknown**>(&dwrite_factory_));
        if (FAILED(hr) || !dwrite_factory_) return false;

        hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
            IID_PPV_ARGS(&wic_factory_));
        if (FAILED(hr) || !wic_factory_) return false;

        ready_ = true;
        return true;
    }

    IDWriteTextFormat* get_text_format(int box_px) {
        auto it = fmt_cache_.find(box_px);
        if (it != fmt_cache_.end()) return it->second;
        IDWriteTextFormat* fmt = nullptr;
        float font_sz = std::max(10.0f, (float)box_px * 0.86f);
        HRESULT hr = dwrite_factory_->CreateTextFormat(
            L"Segoe UI Emoji", nullptr,
            DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
            font_sz, L"", &fmt);
        if (FAILED(hr) || !fmt) return nullptr;
        fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        fmt_cache_[box_px] = fmt;
        return fmt;
    }
};

} // namespace hc
