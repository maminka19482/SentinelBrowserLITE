#include "font_layout.h"
#include <icu.h>
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cwctype>
#include <numeric>
#include <numbers>

namespace sbl {
namespace {
using litehtml::font_tag;
using Options = litehtml::FontOptions;
using Key = litehtml::FontOption;
using Emoji = Options::Emoji;

// GDI font linking can leave missing-glyph boxes for common punctuation,
// arrows, math operators and dingbats. Honor author fonts before trying a
// system symbol face. Other scripts still use the platform's run mapper.
constexpr bool symbol_range(unsigned cp) { return cp >= 0x2000 && cp <= 0x2bff; }

// Windows 10 exposes ICU via icuuc.dll or the unified icu.dll, depending
// on the OS build. Consult Unicode data only on a requested emoji run.
bool unicode_property(unsigned cp, UProperty property) {
    static const auto query = [] {
        auto dll = LoadLibraryExW(L"icu.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
        if(!dll) dll = LoadLibraryExW(L"icuuc.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
        return dll ? std::bit_cast<decltype(&u_hasBinaryProperty)>(GetProcAddress(dll,"u_hasBinaryProperty")) : nullptr;
    }();
    return query && query(cp,property);
}

struct Cache {
    SCRIPT_CACHE handle = nullptr;
    ~Cache() { if(handle) ScriptFreeCache(&handle); }
};
struct Family {
    bool bold = false, italic = false;
    static int CALLBACK visit(const LOGFONTW* face, const TEXTMETRICW*, DWORD, LPARAM param) {
        auto& info = *reinterpret_cast<Family*>(param);
        info.bold |= face->lfWeight >= FW_SEMIBOLD;
        info.italic |= face->lfItalic != FALSE;
        return !(info.bold && info.italic);
    }
};

float measure_metric(HDC dc, Options::Metric metric, int height) {
    if(metric == Options::Metric::ic_height) return float(height);
    if(metric == Options::Metric::ch || metric == Options::Metric::ic) {
        const wchar_t* glyph = metric == Options::Metric::ch ? L"0" : L"\u6c34";
        SIZE advance{};
        WORD index = 0;
        if(GetGlyphIndicesW(dc, glyph, 1, &index, GGI_MARK_NONEXISTING_GLYPHS) != GDI_ERROR && index != 0xffff &&
           GetTextExtentPoint32W(dc, glyph, 1, &advance) && advance.cx > 0) return float(advance.cx);
        return float(height);
    }
    const MAT2 transform{{0, 1}, {0, 0}, {0, 0}, {0, 1}};
    GLYPHMETRICS glyph{};
    const auto ch = metric == Options::Metric::cap ? L'H' : L'x';
    if(GetGlyphOutlineW(dc, ch, GGO_METRICS, &glyph, 0, nullptr, &transform) != GDI_ERROR && glyph.gmBlackBoxY)
        return float(glyph.gmBlackBoxY);
    return float(height) * .5f;
}

LONG scaled(float v) { return std::lround(std::clamp(v, 1.f, 16384.f)); }
}

float script_metric(HDC dc, float value, bool subscript, bool size, float fallback) {
    if(value >= 0) return value;
    if(value != LocalFont::ScriptMetric::from_font) return fallback;
    // OpenType OS/2 stores the suggested subscript and superscript height
    // and baseline displacement in signed big-endian font design units.
    const auto word = [&](DWORD table, DWORD offset) {
        unsigned char bytes[2];
        if(GetFontData(dc,table,offset,bytes,sizeof(bytes)) != sizeof(bytes)) return 0;
        return int((unsigned(bytes[0]) << 8) | bytes[1]);
    };
    const auto em = word(font_tag("head"),18);
    const auto raw = word(font_tag("OS/2"),(subscript ? 12 : 20) + (size ? 0 : 4));
    const auto units = raw < 0x8000 ? raw : 0x10000 - raw;
    return em >= 16 && em <= 16384 && units && units <= em*4 ? float(units)/em : fallback;
}

struct FontLayout::Cascade {
    struct Face {
        LOGFONTW font;
        FontCoverage ranges;
        std::unique_ptr<FontLayout> layout;
        HFONT handle = nullptr;
        LONG ascent = 0;

        bool contains(unsigned cp) const {
            if(!ranges) return true;
            const auto range = std::lower_bound(ranges->begin(),ranges->end(),cp,
                [](const UnicodeRange& r, unsigned value) { return r.second < value; });
            return range != ranges->end() && range->first <= cp;
        }
    };
    std::vector<Face> faces;
    std::unique_ptr<Face> symbol, pictograph;
    bool ascii_checked = false, all_ascii = false;
    ~Cascade() {
        for(const auto& face : faces) if(face.handle) DeleteObject(face.handle);
        for(const auto* special : {symbol.get(),pictograph.get()}) if(special && special->handle) DeleteObject(special->handle);
    }

    // The primary font is already selected by the reader. Additional GDI
    // handles are created only if their coverage is actually requested.
    HGDIOBJ activate(HDC dc, Face& face) {
        if(&face == faces.data()) return nullptr;
        if(!face.handle) face.handle = CreateFontIndirectW(&face.font);
        if(!face.handle) return nullptr;
        const auto old = SelectObject(dc,face.handle);
        if(old && !face.ascent) {
            TEXTMETRICW tm{};
            if(GetTextMetricsW(dc,&tm)) face.ascent = tm.tmAscent;
        }
        return old;
    }
    void check_ascii(HDC dc) {
        ascii_checked = true;
        TEXTMETRICW tm{};
        if(GetTextMetricsW(dc,&tm)) faces.front().ascent = tm.tmAscent;
        if(faces.front().ranges) return;
        wchar_t text[95];
        WORD glyphs[95];
        std::iota(std::begin(text),std::end(text),wchar_t(32));
        all_ascii = GetGlyphIndicesW(dc,text,95,glyphs,GGI_MARK_NONEXISTING_GLYPHS) != GDI_ERROR &&
            std::find(std::begin(glyphs),std::end(glyphs),WORD(0xffff)) == std::end(glyphs);
    }
    Face& special_face(bool color) {
        auto& selected = color ? pictograph : symbol;
        if(!selected) {
            selected = std::make_unique<Face>();
            selected->font = faces.front().font;
            wcscpy_s(selected->font.lfFaceName,color ? L"Segoe UI Emoji" : L"Segoe UI Symbol");
        }
        return *selected;
    }
    bool has_glyph(HDC dc, Face& face, wchar_t ch) {
        const auto old = activate(dc,face);
        if(!old && &face != faces.data()) return false;
        WORD index = 0;
        const bool found = GetGlyphIndicesW(dc,&ch,1,&index,GGI_MARK_NONEXISTING_GLYPHS) != GDI_ERROR &&
                           index != 0 && index != 0xffff;
        if(old) SelectObject(dc,old);
        return found;
    }
    Face& resolve(HDC dc, unsigned cp, Emoji mode, wchar_t selector) {
        if(mode != Emoji::normal && (cp > 126 || selector == 0xfe0e || selector == 0xfe0f) &&
           unicode_property(cp,UCHAR_EMOJI)) {
            const bool color = selector == 0xfe0f || (selector != 0xfe0e &&
                (mode == Emoji::emoji || (mode == Emoji::unicode && unicode_property(cp,UCHAR_EMOJI_PRESENTATION))));
            return special_face(color);
        }
        if(all_ascii && cp >= 32 && cp <= 126) return faces.front();
        for(auto& face : faces) {
            if(!face.contains(cp)) continue;
            // GetGlyphIndicesW reports UTF-16 code units, not supplementary
            // scalars. Leave shaping of surrogate pairs to the run mapper.
            if(cp > 0xffff || (&face == &faces.back() && !symbol_range(cp))) return face;
            if(has_glyph(dc,face,wchar_t(cp))) return face;
        }
        if(symbol_range(cp)) {
            auto& fallback = special_face(false);
            if(has_glyph(dc,fallback,wchar_t(cp))) return fallback;
        }
        return faces.back();
    }
};

FontLayout::FontLayout() = default;
FontLayout::~FontLayout() {
    if(shaping_cache) ScriptFreeCache(&shaping_cache);
    if(caps) DeleteObject(caps);
}

bool FontLayout::needs_symbol_check(std::wstring_view text) {
    return std::any_of(text.begin(),text.end(),symbol_range);
}

void FontLayout::add_face(const LOGFONTW& font, FontCoverage coverage, std::unique_ptr<FontLayout> layout) {
    if(!cascade) cascade = std::make_unique<Cascade>();
    cascade->faces.push_back({font,std::move(coverage),std::move(layout)});
}

void FontLayout::select(HDC dc, LOGFONTW& font, const Options& options, bool oblique, const LocalFont* local,
                        std::optional<float>& first_aspect) {
    emoji = options.emoji;
    if(options.slant && options.style != Options::Synthesis::none) {
        // Keep advances unchanged. Synthesize an oblique upright face around
        // the baseline, limiting the singular transform at +/-90 degrees.
        shear = std::tan(std::clamp(*options.slant,-89.f,89.f) * std::numbers::pi_v<float> / 180);
        font.lfItalic = FALSE;
    }
    language = options.language;
    letters = options.letters;
    words = options.words;
    // Apply text-rendering hints before the author's explicit OpenType choices.
    // The speed path can use plain GDI when no feature needs shaping.
    if(options.rendering == Options::Rendering::speed) font.lfQuality = NONANTIALIASED_QUALITY;
    if(options.rendering == Options::Rendering::precision) font.lfQuality = CLEARTYPE_NATURAL_QUALITY;
    if(options.rendering == Options::Rendering::legibility || options.rendering == Options::Rendering::precision) {
        features = {{font_tag("kern"), 1}, {font_tag("liga"), 1}, {font_tag("clig"), 1}};
    }
    for(const auto& [group, list] : options.groups) {
        for(const auto& [tag, parameter] : list) {
            const auto current = std::find_if(features.begin(), features.end(), [=](const auto& f) { return f.tagFeature == tag; });
            if(current == features.end()) features.push_back({tag, parameter});
            else current->lParameter = parameter;
        }
    }
    float stretch = options.stretch;
    // GDI's font mapper supports the registered weight, width and slant
    // dimensions. Faces without another requested axis use their default.
    for(const auto& [tag, value] : options.axes) {
        if(tag == font_tag("wght")) font.lfWeight = std::lround(std::clamp(value, 1.f, 1000.f));
        if(tag == font_tag("wdth")) stretch = value / 100;
        if(tag == font_tag("ital")) { font.lfItalic = value >= .5f; shear = 0; }
        if(tag == font_tag("slnt")) { font.lfItalic = value != 0; shear = 0; }
    }
    if(!dc) return;
    const bool restrict_weight = options.weight == Options::Synthesis::none && font.lfWeight >= FW_SEMIBOLD;
    const bool restrict_style = font.lfItalic && (options.style == Options::Synthesis::none ||
        (options.style == Options::Synthesis::oblique_only && !oblique));
    if(restrict_style || restrict_weight) {
        Family family;
        LOGFONTW query{};
        query.lfCharSet = DEFAULT_CHARSET;
        std::copy_n(font.lfFaceName, LF_FACESIZE, query.lfFaceName);
        EnumFontFamiliesExW(dc, &query, Family::visit, reinterpret_cast<LPARAM>(&family), 0);
        if(restrict_weight && !family.bold) font.lfWeight = FW_NORMAL;
        if(restrict_style && !family.italic) font.lfItalic = FALSE;
    }
    if(options.adjust == 0 || stretch == 0) { invisible = true; return; }
    if(stretch == 1 && options.adjust == -1 && !options.groups.count(Key::caps) && !options.groups.count(Key::position)) return;
    HFONT base = CreateFontIndirectW(&font);
    if(!base) return;
    const auto old = SelectObject(dc, base);
    TEXTMETRICW metrics{};
    if(GetTextMetricsW(dc, &metrics)) {
        const auto height = static_cast<int>(-font.lfHeight);
        float factor = 1;
        if(options.adjust != -1) {
            const auto aspect = measure_metric(dc,options.metric,height) / height;
            if(!first_aspect) first_aspect = aspect;
            factor = (options.adjust < 0 ? *first_aspect : options.adjust) / aspect;
            font.lfHeight = -scaled(height * factor);
        }
        if(stretch != 1) font.lfWidth = scaled(metrics.tmAveCharWidth * factor * stretch);
        if(options.groups.count(Key::caps) || options.groups.count(Key::position)) {
            std::array<OPENTYPE_TAG, 256> tags{};
            int count = 0;
            Cache cache;
            if(FAILED(ScriptGetFontFeatureTags(dc, &cache.handle, nullptr, font_tag("latn"), language,
                                               static_cast<int>(tags.size()), tags.data(), &count))) count = 0;
            const auto missing = [&](OPENTYPE_TAG tag) {
                return std::find(tags.begin(), tags.begin()+count, tag) == tags.begin()+count;
            };
            const auto active = [&](OPENTYPE_TAG tag) {
                for(const auto& f : features) if(f.tagFeature == tag) return f.lParameter != 0;
                return false;
            };
            if(options.synthesize_position && options.groups.count(Key::position)) {
                const bool sub = active(font_tag("subs"));
                if((sub || active(font_tag("sups"))) && missing(sub ? font_tag("subs") : font_tag("sups"))) {
                    const auto script = local ? (sub ? local->subscript : local->superscript) : LocalFont::ScriptMetric{};
                    const float size = script_metric(dc,script.size,sub,true,.7f);
                    const float shift = script_metric(dc,script.position,sub,false,sub ? .35f : .1f);
                    offset = std::lround(-font.lfHeight * (sub ? shift : -shift));
                    if(size == 0) invisible = true;
                    font.lfHeight = -scaled(-font.lfHeight * size);
                    if(font.lfWidth) font.lfWidth = scaled(font.lfWidth * size);
                }
            }
            if(options.synthesize_caps && options.groups.count(Key::caps)) {
                const bool petite = active(font_tag("pcap"));
                if((petite || active(font_tag("smcp"))) && missing(petite ? font_tag("pcap") : font_tag("smcp"))) {
                    all_caps = active(font_tag("c2sc")) || active(font_tag("c2pc"));
                    auto small = font;
                    const float scale = petite ? .65f : .8f;
                    small.lfHeight = -scaled(-font.lfHeight * scale);
                    if(font.lfWidth) small.lfWidth = scaled(font.lfWidth * scale);
                    caps_offset = static_cast<int>(-font.lfHeight * (1 - scale) * metrics.tmAscent / height);
                    caps = CreateFontIndirectW(&small);
                }
            }
        }
    }
    SelectObject(dc, old);
    DeleteObject(base);
}

int FontLayout::layout(HDC dc, std::wstring_view text, Mode mode, int x, int y) {
    const bool measuring = mode == Mode::measure;
    if(!cascade && (emoji != Emoji::normal || needs_symbol_check(text))) {
        LOGFONTW font{};
        if(GetObjectW(GetCurrentObject(dc,OBJ_FONT),sizeof(font),&font)) add_face(font,nullptr);
    }
    if(!cascade || text.empty()) return single(dc,text,mode,x,y,measuring);
    if(!cascade->ascii_checked) cascade->check_ascii(dc);
    if(cascade->all_ascii && std::all_of(text.begin(),text.end(),[](wchar_t c) { return c >= 32 && c <= 126; }))
        return single(dc,text,mode,x,y,measuring);

    // Coalesce adjacent clusters with the same face so kerning and ligatures
    // still work. Keep selectors, combining marks and joined emoji attached.
    Cascade::Face* active = nullptr;
    size_t start = 0;
    int width = 0;
    const auto flush = [&](size_t end) {
        const auto part = text.substr(start,end-start);
        // Painting only needs advances to place the next fragment. Avoid a
        // second GDI measurement for the last (usually only) word fragment.
        const bool need_width = measuring || end < text.size();
        const auto old = cascade->activate(dc,*active);
        if(old) {
            const int top = y + cascade->faces.front().ascent - active->ascent;
            if(active == cascade->symbol.get() || active == cascade->pictograph.get()) width += single(dc,part,mode,x+width,top,need_width);
            else if(active->layout) width += active->layout->single(dc,part,mode,x+width,top,need_width);
            else {
                if(!measuring) TextOutW(dc,x+width,top,part.data(),int(part.size()));
                if(need_width) {
                    SIZE size{};
                    GetTextExtentPoint32W(dc,part.data(),int(part.size()),&size);
                    width += size.cx;
                }
            }
            SelectObject(dc,old);
        } else width += single(dc,part,mode,x+width,y,need_width);
        start = end;
    };
    bool joined = false, regional = false;
    for(size_t i = 0; i < text.size();) {
        const auto at = i;
        unsigned cp = text[i++];
        if(IS_HIGH_SURROGATE(cp) && i < text.size() && IS_LOW_SURROGATE(text[i])) {
            cp = 0x10000 + ((cp-0xd800) << 10) + (text[i++]-0xdc00);
        }
        WORD kind = 0;
        if(cp >= 0x300 && cp <= 0xffff) GetStringTypeW(CT_CTYPE3,text.data()+at,1,&kind);
        const bool flag = cp >= 0x1f1e6 && cp <= 0x1f1ff;
        const bool attached = joined || cp == 0x200d || (flag && regional) ||
            (kind & (C3_NONSPACING | C3_DIACRITIC | C3_VOWELMARK)) || (cp >= 0xfe00 && cp <= 0xfe0f) ||
            (cp >= 0x1f3fb && cp <= 0x1f3ff) || (cp >= 0xe0100 && cp <= 0xe01ef);
        joined = cp == 0x200d;
        regional = flag && !regional;
        if(attached && active) continue;
        auto& face = cascade->resolve(dc,cp,emoji,i < text.size() ? text[i] : 0);
        if(active && active != &face) flush(at);
        active = &face;
    }
    flush(text.size());
    return width;
}

int FontLayout::single(HDC dc, std::wstring_view text, Mode mode, int x, int y, bool need_width) {
    if(invisible) return 0;
    y += offset;
    struct Restore {
        HDC dc;
        int saved = 0;
        ~Restore() { if(saved) RestoreDC(dc,saved); }
    } transform{dc};
    if(mode != Mode::measure && shear) {
        TEXTMETRICW tm{};
        if(GetTextMetricsW(dc,&tm) && (transform.saved = SaveDC(dc)) && SetGraphicsMode(dc,GM_ADVANCED)) {
            const XFORM slant{1,0,-shear,1,shear * (y + tm.tmAscent),0};
            ModifyWorldTransform(dc,&slant,MWT_LEFTMULTIPLY);
        }
    }
    if(!caps || text.size() > 2048) return run(dc, text, mode, x, y, need_width);
    // Synthesized capitals shrink lowercase runs only, keeping the author's
    // uppercase initials at their original size and on the same baseline.
    int width = 0;
    for(size_t i = 0; i < text.size();) {
        const auto small = [&](wchar_t c) { return all_caps || IsCharLowerW(c); };
        const bool reduce = small(text[i]);
        size_t end = i + 1;
        while(end < text.size() && small(text[end]) == reduce) ++end;
        const auto part = text.substr(i, end-i);
        if(reduce) {
            std::wstring upper(part);
            CharUpperBuffW(upper.data(), static_cast<DWORD>(upper.size()));
            const auto previous = SelectObject(dc, caps);
            width += run(dc, upper, mode, x+width, y+caps_offset, need_width || end < text.size());
            SelectObject(dc, previous);
        } else width += run(dc, part, mode, x+width, y, need_width || end < text.size());
        i = end;
    }
    return width;
}

int FontLayout::run(HDC dc, std::wstring_view text, Mode mode, int x, int y, bool need_width) {
    const bool paint = mode != Mode::measure;
    const auto length = static_cast<int>(text.size());
    const bool spaced = letters != 0 || words != 0;
    const auto plain = [&] {
        // Preserve surrogate pairs and combining marks in the GDI fallback.
        if(spaced && length > 0 && length <= 4096) {
            SIZE extent{};
            std::vector<int> advances(length);
            std::vector<WORD> classes(length);
            if(GetTextExtentExPointW(dc, text.data(), length, 0, nullptr, advances.data(), &extent) &&
               GetStringTypeW(CT_CTYPE3, text.data(), length, classes.data())) {
                int previous = 0, adjustment = 0;
                float extra = 0;
                for(int i = 0; i < length; ++i) {
                    const int end = advances[i];
                    const bool continues = i + 1 < length && (IS_LOW_SURROGATE(text[i+1]) ||
                        (classes[i+1] & (C3_NONSPACING | C3_DIACRITIC | C3_VOWELMARK)) != 0);
                    if(!continues) extra += letters;
                    if(text[i] == L' ' || text[i] == 0xa0) extra += words;
                    const int delta = std::lround(extra);
                    advances[i] = end - previous + delta - adjustment;
                    adjustment = delta;
                    previous = end;
                }
                if(paint) ExtTextOutW(dc, x, y, 0, nullptr, text.data(), length, advances.data());
                return std::max(0, previous + adjustment);
            }
        }
        if(paint) TextOutW(dc, x, y, text.data(), length);
        if(!need_width) return 0;
        SIZE size{};
        GetTextExtentPoint32W(dc, text.data(), length, &size);
        return static_cast<int>(size.cx);
    };
    // litehtml passes individual word runs. Keep the native fallback for
    // mixed scripts and unusually long runs without unbounded glyph buffers.
    const bool color = (color_font || emoji != Emoji::normal) && GetFontData(dc,font_tag("COLR"),0,nullptr,0) != GDI_ERROR;
    if((features.empty() && !language && !spaced && !color) || length > 2048 || !length) return plain();
    SCRIPT_ITEM items[3]{};
    OPENTYPE_TAG script[3]{};
    int runs = 0;
    if(FAILED(ScriptItemizeOpenType(text.data(), length, 3, nullptr, nullptr, items, script, &runs)) || runs != 1) return plain();
    TEXTRANGE_PROPERTIES range{features.data(), static_cast<int>(features.size())};
    TEXTRANGE_PROPERTIES* properties = &range;
    int chars = length, glyph_count = 0;
    const int capacity = length * 2 + 16;
    std::vector<WORD> clusters(length), glyphs(capacity);
    std::vector<SCRIPT_CHARPROP> characters(length);
    std::vector<SCRIPT_GLYPHPROP> attributes(capacity);
    const auto selected = static_cast<HFONT>(GetCurrentObject(dc, OBJ_FONT));
    if(selected != shaping_font) {
        if(shaping_cache) ScriptFreeCache(&shaping_cache);
        shaping_font = selected;
    }
    if(FAILED(ScriptShapeOpenType(dc, &shaping_cache, &items[0].a, script[0], language, &chars, &properties, 1,
        text.data(), length, capacity, clusters.data(), characters.data(), glyphs.data(), attributes.data(), &glyph_count)) ||
        !glyph_count || items[0].a.fNoGlyphIndex) return plain();
    std::vector<int> advance(glyph_count);
    std::vector<GOFFSET> positions(glyph_count);
    if(FAILED(ScriptPlaceOpenType(dc, &shaping_cache, &items[0].a, script[0], language, &chars, &properties, 1,
        text.data(), clusters.data(), characters.data(), length, glyphs.data(), attributes.data(), glyph_count,
        advance.data(), positions.data(), nullptr))) return plain();
    if(spaced) {
        // Use the same cumulative rounding for measurement and painting. Each
        // shaped cluster gets one adjustment, regardless of its glyph count.
        float extra = 0;
        int previous = 0;
        for(int i = 0; i < length; ++i) {
            if(i + 1 < length && clusters[i] == clusters[i+1]) continue;
            extra += letters;
            if(text[i] == L' ' || text[i] == 0xa0) extra += words;
            const int delta = std::lround(extra);
            if(clusters[i] < glyph_count) advance[clusters[i]] += delta - previous;
            previous = delta;
        }
    }
    const bool colored = color && mode == Mode::paint && draw_color_glyphs(dc,palette.get(),x,y,
        glyphs.data(),glyph_count,advance.data(),positions.data());
    if(paint && !colored && FAILED(ScriptTextOut(dc, &shaping_cache, x, y, 0, nullptr, &items[0].a, nullptr, 0,
        glyphs.data(), glyph_count, advance.data(), nullptr, positions.data()))) return plain();
    return need_width ? std::max(0, std::accumulate(advance.begin(), advance.end(), 0)) : 0;
}
}
