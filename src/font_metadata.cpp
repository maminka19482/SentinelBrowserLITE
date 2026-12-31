#include "font_layout.h"
#include <algorithm>
#include <bit>
#include <set>

namespace sbl {
namespace {
using litehtml::font_tag;
using Fields = std::vector<std::string>;

// Query only the selected, installed face. GetFontData can read a range of
// an OpenType table, so even a very large GSUB table needs only its index.
struct FontDC {
    HDC dc = CreateCompatibleDC(nullptr);
    HFONT font = nullptr;
    HGDIOBJ previous = nullptr;
    explicit FontDC(const std::wstring& name) {
        if(!dc || name.empty() || name.size() >= LF_FACESIZE) return;
        LOGFONTW query{};
        query.lfCharSet = DEFAULT_CHARSET;
        query.lfHeight = -16;
        std::copy(name.begin(),name.end(),query.lfFaceName);
        font = CreateFontIndirectW(&query);
        if(font) previous = SelectObject(dc,font);
    }
    ~FontDC() {
        if(previous) SelectObject(dc,previous);
        if(font) DeleteObject(font);
        if(dc) DeleteDC(dc);
    }
};

struct Table {
    std::vector<unsigned char> bytes;
    bool read(HDC dc, DWORD tag, size_t offset = 0, DWORD count = 0) {
        constexpr DWORD limit = 512 * 1024;
        const auto length = GetFontData(dc,tag,0,nullptr,0);
        if(length == GDI_ERROR || offset >= length) return false;
        if(!count) count = DWORD(length-offset);
        if(count > limit || count > length-offset) return false;
        bytes.resize(count);
        return GetFontData(dc,tag,DWORD(offset),bytes.data(),count) == count;
    }
    bool contains(size_t start, size_t length) const { return start <= bytes.size() && length <= bytes.size()-start; }
    unsigned u16(size_t pos) const { return (unsigned(bytes[pos]) << 8) | bytes[pos+1]; }
    unsigned u32(size_t pos) const { return (u16(pos) << 16) | u16(pos+2); }
    std::string fixed(size_t pos) const { return std::to_string(std::bit_cast<int>(u32(pos))/65536.0); }
    std::string tag(size_t pos) const { return {reinterpret_cast<const char*>(bytes.data()+pos),4}; }
};

Fields features(HDC dc) {
    std::set<std::string> unique;
    for(const auto tag : {font_tag("GSUB"),font_tag("GPOS")}) {
        Table data;
        if(!data.read(dc,tag,0,10) || data.u16(0) != 1) continue;
        const auto offset = data.u16(6);
        if(!offset || !data.read(dc,tag,offset,2)) continue;
        const auto count = data.u16(0);
        if(!count || count > 2048 || !data.read(dc,tag,offset+2,count*6)) continue;
        for(unsigned i = 0; i < count; ++i) unique.insert(data.tag(i*6));
    }
    return {unique.begin(),unique.end()};
}

std::string label(const Table& names, unsigned id) {
    if(id == 0xffff || !names.contains(0,6)) return {};
    const auto count = names.u16(2), strings = names.u16(4);
    if(!names.contains(6,12*count)) return {};
    std::string result;
    for(size_t i = 0; i < count; ++i) {
        const auto p = 6+12*i;
        if(names.u16(p+6) != id || (names.u16(p) != 3 && names.u16(p) != 0)) continue;
        const auto len = names.u16(p+8), pos = strings+names.u16(p+10);
        if(!len || len > 512 || len%2 || !names.contains(pos,len)) continue;
        std::wstring value;
        for(size_t k = 0; k < len; k += 2) value += wchar_t(names.u16(pos+k));
        char utf8[1024];
        const auto n = WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,value.data(),int(value.size()),utf8,sizeof utf8,nullptr,nullptr);
        if(!n) continue;
        const bool english = names.u16(p+4) == 0x0409;
        if(result.empty() || english) result.assign(utf8,n);
        if(english) break;
    }
    return result;
}

Fields axes(HDC dc) {
    Table data, names;
    if(!data.read(dc,font_tag("fvar")) || !data.contains(0,16) || data.u16(0) != 1) return {};
    const auto offset = data.u16(4), count = data.u16(8), size = data.u16(10);
    if(count > 128 || size < 20 || !data.contains(offset,count*size)) return {};
    names.read(dc,font_tag("name"));
    Fields out;
    for(unsigned i = 0; i < count; ++i) {
        const auto p = offset + size*i;
        out.push_back(data.tag(p));
        out.push_back(label(names,data.u16(p+18)));
        for(unsigned j : {4,8,12}) out.push_back(data.fixed(p+j));
    }
    return out;
}

Fields palettes(HDC dc) {
    Table data, names;
    if(!data.read(dc,font_tag("CPAL")) || !data.contains(0,12) || data.u16(0) > 1) return {};
    const auto length = data.u16(2), count = data.u16(4), records = data.u16(6), offset = data.u32(8);
    if(!length || !count || count > 128 || !data.contains(12,count*2) || !data.contains(offset,records*4)) return {};
    const auto extra = 12+count*2;
    unsigned flags = 0, labels = 0;
    if(data.u16(0) && data.contains(extra,12)) {
        flags = data.u32(extra);
        labels = data.u32(extra+4);
        if(!data.contains(flags,count*4)) flags = 0;
        if(!data.contains(labels,count*2)) labels = 0;
        if(labels) names.read(dc,font_tag("name"));
    }
    // Multiple palettes may reference overlapping ranges. Share one packed
    // string of colors and materialize CSS colors only on indexed access.
    constexpr char hex[] = "0123456789abcdef";
    std::string colors;
    colors.reserve(records*8);
    for(unsigned i = 0; i < records; ++i) for(unsigned j : {2,1,0,3}) {
        const auto ch = data.bytes[offset+4*i+j];
        colors += hex[ch >> 4];
        colors += hex[ch & 15];
    }
    Fields out;
    out.push_back(std::move(colors));
    out.push_back(std::to_string(length));
    for(unsigned i = 0; i < count; ++i) {
        const auto first = data.u16(12+i*2);
        if(first+length > records) return {};
        out.push_back(std::to_string(first));
        out.push_back(labels ? label(names,data.u16(labels+2*i)) : "");
        out.push_back(std::to_string(flags ? data.u32(flags+4*i) : 0));
    }
    return out;
}

// Read only the records used by this run. A single installed color font
// can have tens of thousands of colors and several megabytes of outlines.
struct ColorTables {
    static constexpr auto colr = font_tag("COLR"), cpal = font_tag("CPAL");
    size_t bases, layers, colors;
    unsigned base_count, layer_count, color_count;
    Table data;

    bool open(HDC dc, int palette) {
        // COLR 1 retains the version 0 header for its compatible glyphs.
        if(!data.read(dc,colr,0,14) || data.u16(0) > 1) return false;
        base_count = data.u16(2);
        bases = data.u32(4);
        layers = data.u32(8);
        layer_count = data.u16(12);
        if(!base_count || !layer_count || !data.read(dc,cpal,0,12) || data.u16(0) > 1) return false;
        const auto version = data.u16(0), count = data.u16(4), records = data.u16(6);
        color_count = data.u16(2);
        colors = data.u32(8);
        if(!count || !color_count) return false;
        unsigned index = palette >= 0 && unsigned(palette) < count ? unsigned(palette) : 0;
        if(version && palette < 0 && data.read(dc,cpal,12+2*count,4)) {
            const unsigned flag = palette == FontPalette::light ? 1u : 2u;
            const auto flags = data.u32(0);
            if(flags && data.read(dc,cpal,flags,4*count)) {
                for(unsigned i = 0; i < count; ++i) if(data.u32(4*i) & flag) { index = i; break; }
            }
        }
        if(!data.read(dc,cpal,12+2*index,2)) return false;
        const auto first = data.u16(0);
        colors += 4*first;
        return first + color_count <= records;
    }

    bool lookup(HDC dc, WORD glyph, Table& records) {
        unsigned lo = 0, hi = base_count;
        while(lo < hi) {
            const auto mid = (lo+hi)/2;
            if(!data.read(dc,colr,bases+6*mid,6)) break;
            if(data.u16(0) < glyph) lo = mid+1;
            else if(data.u16(0) > glyph) hi = mid;
            else {
                const auto first = data.u16(2), count = data.u16(4);
                return count && count <= 256 && first+count <= layer_count &&
                    records.read(dc,colr,layers+4*first,4*count);
            }
        }
        return false;
    }

    COLORREF color(HDC dc, const FontPalette* palette, unsigned entry, COLORREF foreground, BYTE& alpha) {
        if(entry >= color_count) return foreground; // 0xffff requests the current text color.
        if(palette) {
            const auto found = palette->colors.find(entry);
            if(found != palette->colors.end()) {
                const auto& c = found->second;
                alpha = c.alpha;
                return RGB(c.red,c.green,c.blue);
            }
        }
        if(!data.read(dc,cpal,colors+4*entry,4)) return foreground;
        alpha = data.bytes[3];
        return RGB(data.bytes[2],data.bytes[1],data.bytes[0]);
    }
};

void draw_layer(HDC dc, int x, int y, WORD glyph, COLORREF color, BYTE alpha) {
    if(!alpha) return;
    const auto paint = [&](HDC target, int left, int top) {
        SetTextColor(target,color);
        ExtTextOutW(target,left,top,ETO_GLYPH_INDEX,nullptr,reinterpret_cast<const wchar_t*>(&glyph),1,nullptr);
    };
    if(alpha == 255) { paint(dc,x,y); return; }
    // Blend a copy of the glyph's bounding box back into the destination.
    // Use fixed-size tiles even for extremely large font sizes.
    GLYPHMETRICS gm{};
    TEXTMETRICW tm{};
    const MAT2 identity{{0,1},{0,0},{0,0},{0,1}};
    if(GetGlyphOutlineW(dc,glyph,GGO_GLYPH_INDEX|GGO_METRICS,&gm,0,nullptr,&identity) == GDI_ERROR ||
       !GetTextMetricsW(dc,&tm)) { paint(dc,x,y); return; }
    const int left = x+gm.gmptGlyphOrigin.x-1, top = y+tm.tmAscent-gm.gmptGlyphOrigin.y-1;
    RECT bounds{left,top,left+int(gm.gmBlackBoxX)+2,top+int(gm.gmBlackBoxY)+2}, clip{};
    if(!GetClipBox(dc,&clip) || !IntersectRect(&bounds,&bounds,&clip)) return;
    const int width = std::min(256L,bounds.right-bounds.left), height = std::min(256L,bounds.bottom-bounds.top);
    HDC temp = CreateCompatibleDC(dc);
    HBITMAP bitmap = CreateCompatibleBitmap(dc,width,height);
    if(temp && bitmap && SelectObject(temp,bitmap)) {
        SelectObject(temp,GetCurrentObject(dc,OBJ_FONT));
        SetBkMode(temp,TRANSPARENT);
        for(int row = bounds.top; row < bounds.bottom; row += height) {
            for(int col = bounds.left; col < bounds.right; col += width) {
                const int w = std::min<LONG>(width,bounds.right-col), h = std::min<LONG>(height,bounds.bottom-row);
                BitBlt(temp,0,0,w,h,dc,col,row,SRCCOPY);
                paint(temp,x-col,y-row);
                AlphaBlend(dc,col,row,w,h,temp,0,0,w,h,{AC_SRC_OVER,0,alpha,0});
            }
        }
    } else paint(dc,x,y);
    if(temp) DeleteDC(temp);
    if(bitmap) DeleteObject(bitmap);
}
}

bool draw_color_glyphs(HDC dc, const FontPalette* palette, int x, int y, const WORD* glyphs,
                       int count, const int* advances, const GOFFSET* offsets) {
    ColorTables tables;
    if(!tables.open(dc,palette ? palette->base : 0)) return false;
    const auto foreground = GetTextColor(dc);
    Table records;
    for(int i = 0; i < count; x += advances[i++]) {
        const int left = x+offsets[i].du, top = y-offsets[i].dv;
        if(!tables.lookup(dc,glyphs[i],records)) {
            draw_layer(dc,left,top,glyphs[i],foreground,255);
            continue;
        }
        for(size_t p = 0; p < records.bytes.size(); p += 4) {
            BYTE alpha = 255;
            const auto color = tables.color(dc,palette,records.u16(p+2),foreground,alpha);
            draw_layer(dc,left,top,WORD(records.u16(p)),color,alpha);
        }
    }
    SetTextColor(dc,foreground);
    return true;
}

Fields font_metadata(const std::wstring& face, std::string_view kind) {
    if(face.empty()) return {};
    FontDC font(face);
    if(!font.previous) return {};
    if(kind == "features") return features(font.dc);
    if(kind == "variations") return axes(font.dc);
    if(kind == "palettes") return palettes(font.dc);
    return {};
}
}
