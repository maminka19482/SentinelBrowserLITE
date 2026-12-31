#pragma once
#include "font_layout.h"
#include <litehtml/font_description.h>
#include <algorithm>
#include <array>
#include <cmath>

namespace sbl::paint {
// White-on-black ink mask shared by decoration skips, filtered text and
// text-clipped backgrounds. Both axes are tiled to cap the DIB at 16 KiB.
class InkStrip {
    static constexpr int width = 256, height = 16;
    HDC dc = nullptr;
    HBITMAP bitmap = nullptr;
    const unsigned char* pixels = nullptr;
    bool prepare() {
        if(dc) return pixels != nullptr;
        dc = CreateCompatibleDC(nullptr);
        if(!dc) return false;
        BITMAPINFO info{};
        info.bmiHeader = {sizeof(BITMAPINFOHEADER),width,-height,1,32,BI_RGB};
        void* bits = nullptr;
        bitmap = CreateDIBSection(dc,&info,DIB_RGB_COLORS,&bits,nullptr,0);
        if(!bitmap || !bits || !SelectObject(dc,bitmap)) return false;
        pixels = static_cast<unsigned char*>(bits);
        SetBkMode(dc,TRANSPARENT);
        SetTextAlign(dc,TA_LEFT | TA_TOP);
        SetTextColor(dc,RGB(255,255,255));
        return true;
    }
public:
    static constexpr int columns = width - 2, rows = height;
    static constexpr int bytes = width * height * 4;
    int allocated() const { return bitmap ? bytes : 0; }
    using Intersections = std::array<bool,columns>;
    InkStrip() = default;
    InkStrip(const InkStrip&) = delete;
    InkStrip& operator=(const InkStrip&) = delete;
    ~InkStrip() {
        if(dc) DeleteDC(dc);
        if(bitmap) DeleteObject(bitmap);
    }
    bool tile(HFONT font, FontLayout* layout, std::wstring_view text, int x, int y, int count, int lines) {
        if(!font || text.empty() || count <= 0 || count > width || lines <= 0 || lines > height || !prepare()) return false;
        const auto old = SelectObject(dc,font);
        if(!old) return false;
        PatBlt(dc,0,0,count,lines,BLACKNESS);
        if(layout) layout->draw(dc,text,x,y,true);
        else TextOutW(dc,x,y,text.data(),static_cast<int>(text.size()));
        GdiFlush();
        SelectObject(dc,old);
        return true;
    }
    unsigned char coverage(int x, int y) const {
        const auto* pixel = pixels + (y * width + x) * 4;
        // Reduce ClearType's three samples to a single alpha value so
        // recoloring the glyph cannot introduce subpixel color fringes.
        return static_cast<unsigned char>((pixel[0] + 2*pixel[1] + pixel[2] + 2) / 4);
    }
    void intersections(Intersections& out, HFONT font, FontLayout* layout, std::wstring_view text,
                       int x, int y, int count, int lines) {
        for(int row = 0; row < lines; row += height) {
            const int n = std::min(height,lines - row);
            if(!tile(font,layout,text,x+1,y-row,count+2,n)) return;
            for(int iy = 0; iy < n; ++iy) {
                for(int ix = 0; ix < count + 2; ++ix) if(coverage(ix,iy) >= 128) {
                    // Leave one additional pixel on either side of the ink.
                    for(int j = std::max(0,ix-2); j <= std::min(count-1,ix); ++j) out[j] = true;
                }
            }
        }
    }
};

struct DecorationMetrics {
    int thickness, underline, overline, strike;
    DecorationMetrics(HDC dc, const litehtml::font_description& font, const litehtml::DecorationOptions& d) {
        using namespace litehtml;
        TEXTMETRICW tm{};
        GetTextMetricsW(dc,&tm);
        const float size = std::clamp(font.size.value(),1.f,16384.f);
        int stroke = std::max(1,int(std::lround(size / 16)));
        int gap = std::max(1,int(std::lround(size / 12)));
        const auto& width = font.decoration_thickness;
        const bool measured = width.is_predefined() && width.predef() == text_decoration_thickness_from_font;
        strike = tm.tmAscent - int(std::lround(size * 0.3f));
        if(measured || (d.position & DecorationOptions::from_font)) {
            const UINT length = GetOutlineTextMetricsW(dc,0,nullptr);
            if(length >= sizeof(OUTLINETEXTMETRICW) && length <= 8192) {
                std::vector<unsigned char> storage(length);
                auto* metrics = reinterpret_cast<OUTLINETEXTMETRICW*>(storage.data());
                if(GetOutlineTextMetricsW(dc,length,metrics)) {
                    if(measured) stroke = std::max(1,int(metrics->otmsUnderscoreSize));
                    if(d.position & DecorationOptions::from_font) gap = -metrics->otmsUnderscorePosition;
                    strike = tm.tmAscent - metrics->otmsStrikeoutPosition;
                }
            }
        }
        if(!width.is_predefined()) stroke = int(std::lround(width.calc_percent(font.size).value()));
        thickness = std::clamp(stroke,1,16384);
        const bool under = (d.position & DecorationOptions::under) != 0;
        if(!d.offset_auto) gap = int(std::lround(std::clamp(d.offset_percent ? d.offset * size / 100 : d.offset,-16384.f,16384.f)));
        else if(under) gap = 1;
        underline = (under ? tm.tmHeight : tm.tmAscent) + gap;
        overline = tm.tmInternalLeading - thickness;
        strike -= thickness / 2;
    }
};

struct DecorationStroke {
    litehtml::text_decoration_style style;
    int x, y, thickness;
    int extent() const {
        return style == litehtml::text_decoration_style_wavy || style == litehtml::text_decoration_style_double ?
               3 * thickness : thickness;
    }
    bool contains(float px, float py) const {
        using namespace litehtml;
        const float dx = px - x, dy = py - y, t = float(thickness);
        switch(style) {
        case text_decoration_style_double: return dy < t || dy >= 2*t;
        case text_decoration_style_dashed: return std::fmod(dx,5*t) < 3*t;
        case text_decoration_style_dotted: {
            const float a = std::fmod(dx,2*t) - t/2, b = dy - t/2;
            return a*a + b*b <= t*t/4;
        }
        case text_decoration_style_wavy: {
            const float wave = t * (1 + std::sin(dx * 1.04719755f / t));
            return dy >= wave && dy < wave + t;
        }
        default: return true;
        }
    }
};
}
