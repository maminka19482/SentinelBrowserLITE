// sbl::Reader — native litehtml reader view.
//
// The document is laid out by litehtml at the client width and painted through a
// reusable top-down 32-bit DIB strip of at most 1 MiB: paint() walks the dirty
// rows in strips, draws the document into the strip at the right y-scroll with
// litehtml's own clipping chain, then blits the requested columns to the target
// HDC. A 4K window therefore never allocates a full-window bitmap.

#include "reader.h"

#include <litehtml.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cwchar>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>

namespace
{

// Pixel storage ceiling for the reader raster, in bytes.
constexpr int kMaxRasterBytes = 1048576;

std::wstring to_wide(const std::string& text)
{
    if(text.empty())
    {
        return {};
    }
    const int length = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    if(length <= 0)
    {
        return {};
    }
    std::wstring wide(static_cast<std::size_t>(length), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), wide.data(), length);
    return wide;
}

COLORREF to_colorref(const litehtml::web_color& color)
{
    return RGB(color.red, color.green, color.blue);
}

// First family of a CSS font list, mapped to a font that a reader has.
std::string first_family(const std::string& family)
{
    std::string name = family.substr(0, family.find(','));
    while(!name.empty() && (name.front() == ' ' || name.front() == '"' || name.front() == '\''))
    {
        name.erase(name.begin());
    }
    while(!name.empty() && (name.back() == ' ' || name.back() == '"' || name.back() == '\''))
    {
        name.pop_back();
    }
    if(name == "sans-serif" || name == "system-ui" || name == "-webkit-body")
    {
        return "Segoe UI";
    }
    if(name == "serif")
    {
        return "Georgia";
    }
    if(name == "monospace")
    {
        return "Consolas";
    }
    if(name == "cursive" || name == "fantasy")
    {
        return "Georgia";
    }
    return name.empty() ? "Georgia" : name;
}

void replace_all(std::string& text, const std::string& token, const std::string& value)
{
    if(token.empty())
    {
        return;
    }
    std::size_t at = 0;
    while((at = text.find(token, at)) != std::string::npos)
    {
        text.replace(at, token.size(), value);
        at += value.size();
    }
}

std::string roman(int number)
{
    static const struct
    {
        int         value;
        const char* text;
    } table[] = {{1000, "m"}, {900, "cm"}, {500, "d"}, {400, "cd"}, {100, "c"}, {90, "xc"}, {50, "l"},
                 {40, "xl"},  {10, "x"},   {9, "ix"},  {5, "v"},   {4, "iv"},  {1, "i"}};
    std::string out;
    for(const auto& row : table)
    {
        while(number >= row.value)
        {
            out += row.text;
            number -= row.value;
        }
    }
    return out;
}

// GDI implementation of litehtml::document_container: fonts, text, list markers,
// borders and backgrounds. No images, gradients, compositing or external input.
class ReaderContainer final : public litehtml::document_container
{
  public:
    ReaderContainer() = default;
    ReaderContainer(const ReaderContainer&)            = delete;
    ReaderContainer& operator=(const ReaderContainer&) = delete;
    ~ReaderContainer() override
    {
        if(m_measure)
        {
            ReleaseDC(nullptr, m_measure);
            m_measure = nullptr;
        }
    }

    void font_size(int px)
    {
        m_font_px = px > 0 ? px : 16;
    }
    void viewport(int width, int height)
    {
        m_viewport = litehtml::position(0, 0, std::max(0, width), std::max(0, height));
    }
    std::string take_link()
    {
        std::string link = std::move(m_link);
        m_link.clear();
        return link;
    }
    void clear_link()
    {
        m_link.clear();
    }

    // fonts ---------------------------------------------------------------
    litehtml::uint_ptr create_font(const litehtml::font_description& descr, const litehtml::document*,
                                   litehtml::font_metrics* fm) override
    {
        LOGFONTW lf{};
        const int height = std::max(1, static_cast<int>(std::lround(descr.size.value())));
        lf.lfHeight      = -height;
        lf.lfWidth       = 0;
        lf.lfWeight      = descr.weight >= 100 ? std::min(descr.weight, 1000)
                                               : (descr.weight == litehtml::font_weight_bold ? FW_BOLD : FW_NORMAL);
        lf.lfItalic      = descr.style == litehtml::font_style_italic ? TRUE : FALSE;
        lf.lfUnderline   = (descr.decoration_line & litehtml::text_decoration_line_underline) ? TRUE : FALSE;
        lf.lfStrikeOut   = (descr.decoration_line & litehtml::text_decoration_line_line_through) ? TRUE : FALSE;
        lf.lfCharSet     = DEFAULT_CHARSET;
        lf.lfOutPrecision   = OUT_TT_PRECIS;
        lf.lfClipPrecision  = CLIP_DEFAULT_PRECIS;
        lf.lfQuality        = CLEARTYPE_QUALITY;
        lf.lfPitchAndFamily = DEFAULT_PITCH | FF_DONTCARE;

        std::wstring face = to_wide(first_family(descr.family));
        if(face.empty())
        {
            face = L"Georgia";
        }
        const std::size_t copied = std::min<std::size_t>(face.size(), LF_FACESIZE - 1);
        std::wmemcpy(lf.lfFaceName, face.c_str(), copied);
        lf.lfFaceName[copied] = L'\0';

        HFONT font = CreateFontIndirectW(&lf);
        if(!font)
        {
            face = L"Segoe UI";
            const std::size_t fallback = std::min<std::size_t>(face.size(), LF_FACESIZE - 1);
            std::wmemcpy(lf.lfFaceName, face.c_str(), fallback);
            lf.lfFaceName[fallback] = L'\0';
            font                    = CreateFontIndirectW(&lf);
        }

        if(fm)
        {
            fm->font_size   = descr.size;
            fm->height      = height;
            fm->ascent      = height;
            fm->descent     = std::max(1, height / 4);
            fm->x_height    = static_cast<float>(height) * 0.5f;
            fm->ch_width    = static_cast<float>(std::max(1, height / 2));
            fm->line_height = height + fm->descent;
            fm->draw_spaces = true;
            fm->sub_shift   = fm->descent * 0.3f;
            fm->super_shift = -fm->ascent * 0.3f;

            if(HDC dc = measure_dc(); dc && font)
            {
                const HGDIOBJ old = SelectObject(dc, font);
                TEXTMETRICW   tm{};
                if(GetTextMetricsW(dc, &tm))
                {
                    SIZE zero{};
                    GetTextExtentPoint32W(dc, L"0", 1, &zero);
                    fm->height      = static_cast<int>(tm.tmHeight);
                    fm->ascent      = static_cast<int>(tm.tmAscent);
                    fm->descent     = static_cast<int>(tm.tmDescent);
                    fm->x_height    = static_cast<float>(tm.tmHeight) * 0.5f;
                    fm->ch_width    = static_cast<float>(zero.cx);
                    fm->line_height = static_cast<int>(tm.tmHeight + tm.tmExternalLeading);
                    fm->sub_shift   = static_cast<float>(tm.tmDescent) * 0.3f;
                    fm->super_shift = -static_cast<float>(tm.tmAscent) * 0.3f;
                }
                SelectObject(dc, old);
            }
        }
        return reinterpret_cast<litehtml::uint_ptr>(font);
    }

    void delete_font(litehtml::uint_ptr hfont) override
    {
        if(hfont)
        {
            DeleteObject(reinterpret_cast<HFONT>(hfont));
        }
    }

    const char* get_default_font_name() const override
    {
        return "Georgia";
    }
    litehtml::pixel_t get_default_font_size() const override
    {
        return m_font_px;
    }

    litehtml::pixel_t text_width(const char* text, litehtml::uint_ptr hfont) override
    {
        if(!text || !*text)
        {
            return 0;
        }
        const std::wstring wide = to_wide(text);
        if(wide.empty())
        {
            return 0;
        }
        HDC dc = measure_dc();
        if(!dc)
        {
            return static_cast<float>(wide.size()) * static_cast<float>(m_font_px) * 0.5f;
        }
        HGDIOBJ old = nullptr;
        if(hfont)
        {
            old = SelectObject(dc, reinterpret_cast<HFONT>(hfont));
        }
        SIZE size{};
        GetTextExtentPoint32W(dc, wide.c_str(), static_cast<int>(wide.size()), &size);
        if(old)
        {
            SelectObject(dc, old);
        }
        return static_cast<int>(size.cx);
    }

    litehtml::pixel_t pt_to_px(float pt) const override
    {
        int dpi = 96;
        HDC dc  = GetDC(nullptr);
        if(dc)
        {
            const int value = GetDeviceCaps(dc, LOGPIXELSY);
            ReleaseDC(nullptr, dc);
            if(value > 0)
            {
                dpi = value;
            }
        }
        return pt * static_cast<float>(dpi) / 72.0f;
    }

    void transform_text(std::string& text, litehtml::text_transform transform) override
    {
        if(transform == litehtml::text_transform_none)
        {
            return;
        }
        bool capitalize_next = true;
        for(char& ch : text)
        {
            const unsigned char value = static_cast<unsigned char>(ch);
            switch(transform)
            {
            case litehtml::text_transform_uppercase: ch = static_cast<char>(std::toupper(value)); break;
            case litehtml::text_transform_lowercase: ch = static_cast<char>(std::tolower(value)); break;
            case litehtml::text_transform_capitalize:
                if(std::isspace(value))
                {
                    capitalize_next = true;
                }
                else
                {
                    if(capitalize_next && std::isalpha(value))
                    {
                        ch = static_cast<char>(std::toupper(value));
                    }
                    capitalize_next = false;
                }
                break;
            default: break;
            }
        }
    }

    // painting ------------------------------------------------------------
    void draw_text(litehtml::uint_ptr hdc, const char* text, litehtml::uint_ptr hfont, litehtml::web_color color,
                   const litehtml::position& pos, const litehtml::clipping* clip) override
    {
        HDC dc = reinterpret_cast<HDC>(hdc);
        if(!dc || !text || !*text || color.alpha == 0)
        {
            return;
        }
        const std::wstring wide = to_wide(text);
        if(wide.empty())
        {
            return;
        }
        const int saved = push_clip(dc, clip);
        HGDIOBJ   old   = nullptr;
        if(hfont)
        {
            old = SelectObject(dc, reinterpret_cast<HFONT>(hfont));
        }
        SetBkMode(dc, TRANSPARENT);
        SetTextAlign(dc, TA_LEFT | TA_TOP);
        SetTextColor(dc, to_colorref(color));
        TextOutW(dc, static_cast<int>(pos.x), static_cast<int>(pos.y), wide.c_str(), static_cast<int>(wide.size()));
        if(old)
        {
            SelectObject(dc, old);
        }
        RestoreDC(dc, saved);
    }

    void draw_list_marker(litehtml::uint_ptr hdc, const litehtml::list_marker& marker,
                          const litehtml::clipping* clip) override
    {
        HDC dc = reinterpret_cast<HDC>(hdc);
        if(!dc || marker.marker_type == litehtml::list_style_type_none)
        {
            return;
        }
        const litehtml::position& box = marker.pos;
        if(marker.marker_type == litehtml::list_style_type_disc || marker.marker_type == litehtml::list_style_type_circle ||
           marker.marker_type == litehtml::list_style_type_square)
        {
            const bool               solid = marker.marker_type != litehtml::list_style_type_circle;
            const int                saved = push_clip(dc, clip);
            HBRUSH                   brush = solid ? CreateSolidBrush(to_colorref(marker.color)) : nullptr;
            const bool               owned = brush != nullptr;
            if(!brush)
            {
                brush = static_cast<HBRUSH>(GetStockObject(solid ? BLACK_BRUSH : NULL_BRUSH));
            }
            HPEN    pen  = CreatePen(PS_SOLID, 1, to_colorref(marker.color));
            HGDIOBJ oldb = SelectObject(dc, brush);
            HGDIOBJ oldp = pen ? SelectObject(dc, pen) : nullptr;
            const int x1 = static_cast<int>(box.x);
            const int y1 = static_cast<int>(box.y);
            const int x2 = static_cast<int>(box.right());
            const int y2 = static_cast<int>(box.bottom());
            if(marker.marker_type == litehtml::list_style_type_square)
            {
                Rectangle(dc, x1, y1, x2, y2);
            }
            else if(x2 > x1 && y2 > y1)
            {
                Ellipse(dc, x1, y1, x2, y2);
            }
            if(oldp)
            {
                SelectObject(dc, oldp);
            }
            SelectObject(dc, oldb);
            if(pen)
            {
                DeleteObject(pen);
            }
            if(owned)
            {
                DeleteObject(brush);
            }
            RestoreDC(dc, saved);
            return;
        }

        std::string label;
        switch(marker.marker_type)
        {
        case litehtml::list_style_type_lower_alpha:
        case litehtml::list_style_type_lower_latin:
            label = std::string(1, static_cast<char>('a' + (std::max(marker.index, 1) - 1) % 26)) + ".";
            break;
        case litehtml::list_style_type_upper_alpha:
        case litehtml::list_style_type_upper_latin:
            label = std::string(1, static_cast<char>('A' + (std::max(marker.index, 1) - 1) % 26)) + ".";
            break;
        case litehtml::list_style_type_lower_roman: label = roman(std::max(marker.index, 1)) + "."; break;
        case litehtml::list_style_type_upper_roman:
            label = roman(std::max(marker.index, 1));
            for(char& ch : label)
            {
                ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
            }
            label += ".";
            break;
        default: label = std::to_string(marker.index) + "."; break;
        }
        if(marker.font)
        {
            draw_text(hdc, label.c_str(), marker.font, marker.color, box, clip);
        }
    }

    // The reader loads no images: <img> and background images paint nothing.
    litehtml::uint_ptr load_image(const std::string&, const std::string&, bool) override
    {
        return 0;
    }
    void get_image_size(litehtml::uint_ptr, litehtml::size& size) override
    {
        size = litehtml::size();
    }
    void draw_image(litehtml::uint_ptr, const litehtml::background_layer&, litehtml::uint_ptr,
                    const litehtml::clipping*) override
    {
    }

    // Gradients, masks, opacity and blending are not composited by this container.
    void draw_linear_gradient(litehtml::uint_ptr, const litehtml::background_layer&,
                              const litehtml::background_layer::linear_gradient&, const litehtml::clipping*) override
    {
    }
    void draw_radial_gradient(litehtml::uint_ptr, const litehtml::background_layer&,
                              const litehtml::background_layer::radial_gradient&, const litehtml::clipping*) override
    {
    }
    void draw_conic_gradient(litehtml::uint_ptr, const litehtml::background_layer&,
                             const litehtml::background_layer::conic_gradient&, const litehtml::clipping*) override
    {
    }

    void draw_solid_fill(litehtml::uint_ptr hdc, const litehtml::background_layer& layer,
                         const litehtml::web_color& color, const litehtml::clipping* clip) override
    {
        HDC dc = reinterpret_cast<HDC>(hdc);
        if(!dc || color.alpha == 0)
        {
            return;
        }
        litehtml::position box = layer.border_box;
        if(layer.clip_box.width.value() > 0.0f && layer.clip_box.height.value() > 0.0f)
        {
            box = box.intersect(layer.clip_box);
        }
        if(box.width.value() <= 0.0f || box.height.value() <= 0.0f)
        {
            return;
        }
        const int  saved = push_clip(dc, clip);
        HBRUSH     brush = CreateSolidBrush(to_colorref(color));
        const bool owned = brush != nullptr;
        if(!brush)
        {
            brush = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
        }
        const int x1 = static_cast<int>(box.x);
        const int y1 = static_cast<int>(box.y);
        const int x2 = static_cast<int>(box.right());
        const int y2 = static_cast<int>(box.bottom());
        const float rx = std::max(layer.border_radius.top_left_x.value(), 0.0f);
        const float ry = std::max(layer.border_radius.top_left_y.value(), 0.0f);
        if(rx > 0.0f && ry > 0.0f && x2 > x1 && y2 > y1)
        {
            HRGN region = CreateRoundRectRgn(x1, y1, x2 + 1, y2 + 1, static_cast<int>(rx * 2.0f),
                                             static_cast<int>(ry * 2.0f));
            if(region)
            {
                FillRgn(dc, region, brush);
                DeleteObject(region);
            }
        }
        else
        {
            RECT rectangle{x1, y1, x2, y2};
            FillRect(dc, &rectangle, brush);
        }
        if(owned)
        {
            DeleteObject(brush);
        }
        RestoreDC(dc, saved);
    }

    void draw_borders(litehtml::uint_ptr hdc, const litehtml::borders& borders, const litehtml::position& draw_pos,
                      bool, const litehtml::clipping* clip) override
    {
        HDC dc = reinterpret_cast<HDC>(hdc);
        if(!dc || !borders.is_visible())
        {
            return;
        }
        const int x1 = static_cast<int>(draw_pos.x);
        const int y1 = static_cast<int>(draw_pos.y);
        const int x2 = static_cast<int>(draw_pos.right());
        const int y2 = static_cast<int>(draw_pos.bottom());
        if(x2 <= x1 || y2 <= y1)
        {
            return;
        }
        const int saved = push_clip(dc, clip);
        const auto side = [&](const litehtml::border& border, int sx1, int sy1, int sx2, int sy2) {
            if(border.width.value() <= 0.0f || border.style == litehtml::border_style_none ||
               border.style == litehtml::border_style_hidden || border.color.alpha == 0)
            {
                return;
            }
            int         width = std::max(1, static_cast<int>(std::lround(border.width.value())));
            DWORD       style = PS_SOLID;
            if(border.style == litehtml::border_style_dotted)
            {
                style = PS_DOT;
            }
            else if(border.style == litehtml::border_style_dashed)
            {
                style = PS_DASH;
            }
            if(style != PS_SOLID && width > 1)
            {
                style = PS_SOLID; // cosmetic dashed/dotted pens only
            }
            HPEN pen = CreatePen(style, width, to_colorref(border.color));
            if(!pen)
            {
                return;
            }
            HGDIOBJ old = SelectObject(dc, pen);
            MoveToEx(dc, sx1, sy1, nullptr);
            LineTo(dc, sx2, sy2);
            SelectObject(dc, old);
            DeleteObject(pen);
        };
        const int top    = static_cast<int>(borders.top.width.value());
        const int bottom = static_cast<int>(borders.bottom.width.value());
        const int left   = static_cast<int>(borders.left.width.value());
        const int right  = static_cast<int>(borders.right.width.value());
        side(borders.top, x1, y1 + top / 2, x2, y1 + top / 2);
        side(borders.bottom, x1, y2 - bottom / 2 - 1, x2, y2 - bottom / 2 - 1);
        side(borders.left, x1 + left / 2, y1, x1 + left / 2, y2);
        side(borders.right, x2 - right / 2 - 1, y1, x2 - right / 2 - 1, y2);
        RestoreDC(dc, saved);
    }

    void draw_combobox_marker(litehtml::uint_ptr hdc, const litehtml::position& pos, const litehtml::web_color& color,
                              const litehtml::clipping* clip) override
    {
        HDC dc = reinterpret_cast<HDC>(hdc);
        if(!dc || color.alpha == 0)
        {
            return;
        }
        const int  saved = push_clip(dc, clip);
        HBRUSH     brush = CreateSolidBrush(to_colorref(color));
        const bool owned = brush != nullptr;
        if(!brush)
        {
            brush = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
        }
        HGDIOBJ old       = SelectObject(dc, brush);
        POINT   points[3] = {{static_cast<int>(pos.x), static_cast<int>(pos.y)},
                             {static_cast<int>(pos.right()), static_cast<int>(pos.y)},
                             {static_cast<int>((pos.x + pos.right()) / 2), static_cast<int>(pos.bottom())}};
        Polygon(dc, points, 3);
        SelectObject(dc, old);
        if(owned)
        {
            DeleteObject(brush);
        }
        RestoreDC(dc, saved);
    }

    void draw_checkbox_marker(litehtml::uint_ptr hdc, const litehtml::position& pos, const litehtml::web_color& color,
                              const litehtml::clipping* clip) override
    {
        HDC dc = reinterpret_cast<HDC>(hdc);
        if(!dc || color.alpha == 0)
        {
            return;
        }
        const int saved = push_clip(dc, clip);
        HPEN      pen   = CreatePen(PS_SOLID, 2, to_colorref(color));
        if(!pen)
        {
            RestoreDC(dc, saved);
            return;
        }
        HGDIOBJ old = SelectObject(dc, pen);
        MoveToEx(dc, static_cast<int>(pos.x), static_cast<int>((pos.y + pos.bottom()) / 2), nullptr);
        LineTo(dc, static_cast<int>(pos.right() - pos.width * 0.45f), static_cast<int>(pos.bottom() - 1));
        LineTo(dc, static_cast<int>(pos.right()), static_cast<int>(pos.y + 1));
        SelectObject(dc, old);
        DeleteObject(pen);
        RestoreDC(dc, saved);
    }

    // document / environment callbacks ------------------------------------
    void set_caption(const char*) override {}
    void set_base_url(const char*) override {}
    void link(const std::shared_ptr<litehtml::document>&, const litehtml::element::ptr&) override {}

    void on_anchor_click(const char* url, const litehtml::element::ptr&) override
    {
        if(url)
        {
            m_link = url;
        }
    }

    void on_mouse_event(const litehtml::element::ptr&, litehtml::mouse_event) override {}
    void set_cursor(const char*) override {}

    // The reader never pulls external stylesheets in.
    void import_css(std::string&, const std::string&, std::string&) override {}

    void get_viewport(litehtml::position& viewport) const override
    {
        viewport = m_viewport;
    }

    litehtml::element::ptr create_element(const char*, const litehtml::string_map&,
                                          const std::shared_ptr<litehtml::document>&) override
    {
        return nullptr;
    }

    void get_media_features(litehtml::media_features& media) const override
    {
        media.type          = litehtml::media_type_screen;
        media.width         = m_viewport.width;
        media.height        = m_viewport.height;
        media.device_width  = static_cast<litehtml::pixel_t>(std::max(1, GetSystemMetrics(SM_CXSCREEN)));
        media.device_height = static_cast<litehtml::pixel_t>(std::max(1, GetSystemMetrics(SM_CYSCREEN)));
        media.color         = 32;
        media.resolution    = 96;
        media.hover = media.any_hover = litehtml::media_hover_hover;
        media.pointer = media.any_pointer = litehtml::media_pointer_fine;
    }

    void get_language(std::string& language, std::string& culture) const override
    {
        language = "en";
        culture  = "US";
    }

  private:
    HDC measure_dc()
    {
        if(!m_measure)
        {
            m_measure = GetDC(nullptr);
        }
        return m_measure;
    }

    // Intersects the current clip of dc with the litehtml clipping chain.
    // The caller must RestoreDC(dc, returned_value) when done.
    static int push_clip(HDC dc, const litehtml::clipping* clip)
    {
        const int saved = SaveDC(dc);
        if(!clip)
        {
            return saved;
        }
        RECT bounds{};
        HRGN region = nullptr;
        if(GetClipBox(dc, &bounds) != ERROR && bounds.right > bounds.left && bounds.bottom > bounds.top)
        {
            region = CreateRectRgn(bounds.left, bounds.top, bounds.right, bounds.bottom);
        }
        if(!region)
        {
            return saved;
        }
        litehtml::clipping::apply(clip, [&](const litehtml::clipping& node) {
            const litehtml::position& box = node.pos();
            const float               rx  = std::max(node.radius().top_left_x.value(), 0.0f);
            const float               ry  = std::max(node.radius().top_left_y.value(), 0.0f);
            const int                 x1  = static_cast<int>(box.x);
            const int                 y1  = static_cast<int>(box.y);
            const int                 x2  = static_cast<int>(box.right());
            const int                 y2  = static_cast<int>(box.bottom());
            if(x2 <= x1 || y2 <= y1)
            {
                DeleteObject(region);
                region = CreateRectRgn(0, 0, 0, 0);
                return;
            }
            HRGN part = (rx > 0.0f && ry > 0.0f)
                            ? CreateRoundRectRgn(x1, y1, x2, y2, static_cast<int>(rx * 2.0f), static_cast<int>(ry * 2.0f))
                            : CreateRectRgn(x1, y1, x2, y2);
            if(!part)
            {
                return;
            }
            HRGN next = CreateRectRgn(0, 0, 0, 0);
            if(next)
            {
                CombineRgn(next, region, part, RGN_AND);
                DeleteObject(region);
                region = next;
            }
            DeleteObject(part);
        });
        SelectClipRgn(dc, region);
        DeleteObject(region);
        return saved;
    }

    HDC                m_measure = nullptr;
    litehtml::position m_viewport;
    int                m_font_px = 16;
    std::string        m_link;
};

} // namespace

namespace sbl
{

struct Reader::Impl
{
    ReaderContainer         container;
    litehtml::document::ptr doc;

    int         width      = 0;
    int         height     = 0;
    int         offset     = 0;
    int         font_px    = 16;
    bool        dark_mode  = false;
    std::size_t peak_bytes = 0;

    COLORREF paper       = RGB(0xFA, 0xF9, 0xF5);
    HBRUSH   paper_brush = nullptr;

    struct Strip
    {
        HDC     dc      = nullptr;
        HBITMAP bitmap  = nullptr;
        HGDIOBJ restore = nullptr;
        int     width   = 0;
        int     height  = 0;
    } strip;

    ~Impl()
    {
        doc.reset(); // deletes the fonts through container.delete_font()
        free_strip();
        if(paper_brush)
        {
            DeleteObject(paper_brush);
            paper_brush = nullptr;
        }
    }

    // budget --------------------------------------------------------------
    void free_strip()
    {
        if(strip.dc)
        {
            if(strip.restore)
            {
                SelectObject(strip.dc, strip.restore);
            }
            if(strip.bitmap)
            {
                DeleteObject(strip.bitmap);
            }
            DeleteDC(strip.dc);
        }
        strip = Strip{};
    }

    bool ensure_strip(int strip_width, int strip_height)
    {
        if(strip_width <= 0 || strip_height <= 0)
        {
            return false;
        }
        if(strip.dc && strip.width == strip_width && strip.height >= strip_height)
        {
            return true;
        }
        free_strip(); // free the superseded raster before allocating the new one

        HDC dc = CreateCompatibleDC(nullptr);
        if(!dc)
        {
            return false;
        }
        BITMAPINFO info{};
        info.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth       = strip_width;
        info.bmiHeader.biHeight      = -strip_height; // top-down
        info.bmiHeader.biPlanes      = 1;
        info.bmiHeader.biBitCount    = 32;
        info.bmiHeader.biCompression = BI_RGB;

        void*   bits   = nullptr;
        HBITMAP bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
        if(!bitmap || !bits)
        {
            if(bitmap)
            {
                DeleteObject(bitmap);
            }
            DeleteDC(dc);
            return false;
        }
        strip.dc      = dc;
        strip.bitmap  = bitmap;
        strip.restore = SelectObject(dc, bitmap);
        strip.width   = strip_width;
        strip.height  = strip_height;

        const std::size_t bytes = static_cast<std::size_t>(strip_width) * static_cast<std::size_t>(strip_height) * 4u;
        peak_bytes              = std::max(peak_bytes, bytes);
        return true;
    }

    // document ------------------------------------------------------------
    static std::string stylesheet(bool dark, int font_px)
    {
        const char* paper    = dark ? "#182327" : "#FAF9F5";
        const char* ink      = dark ? "#F2F5F4" : "#202A30";
        const char* teal     = dark ? "#76DDCD" : "#00645F";
        const char* teal_hi  = dark ? "#9BF0E3" : "#004D49";
        const char* soft     = dark ? "#A2B3B4" : "#5C6D71";
        const char* rule     = dark ? "#2E3E43" : "#E3DFD4";
        const char* code_bg  = dark ? "#1F2C30" : "#F0ECE2";
        const char* select_b = dark ? "#1D5049" : "#BEE4DE";
        const char* select_f = dark ? "#F2F5F4" : "#10201F";

        std::string css = R"CSS(
html, body { background-color: @paper; }
body {
    margin: 0 auto;
    padding: 24px 22px 80px 22px;
    max-width: 34em;
    font-family: Georgia, "Times New Roman", serif;
    font-size: @fontpx;
    line-height: 162%;
    color: @ink;
}
h1, h2, h3, h4, h5, h6 {
    font-family: "Segoe UI", Arial, sans-serif;
    font-weight: 600;
    line-height: 124%;
    color: @ink;
    margin: 1.1em 0 0.4em 0;
}
h1 { font-size: 185%; margin-top: 0; }
h2 { font-size: 145%; }
h3 { font-size: 120%; }
h4, h5, h6 { font-size: 104%; }
p { margin: 0 0 1.05em 0; }
a, a:link, a:visited { color: @teal; text-decoration: underline; }
a:hover { color: @tealhi; }
a:focus-visible { color: @paper; background-color: @teal; }
small, figcaption { color: @soft; }
ul, ol { margin: 0 0 1.1em 0; padding-left: 1.4em; }
li { margin: 0 0 0.3em 0; }
dd { margin-left: 1.6em; }
blockquote {
    margin: 1.3em 0;
    padding: 0.1em 0 0.1em 1.1em;
    border-left: 3px solid @teal;
    color: @soft;
    font-style: italic;
}
pre {
    font-family: Consolas, "Courier New", monospace;
    font-size: 88%;
    line-height: 150%;
    background-color: @codebg;
    padding: 0.85em 1em;
    margin: 1.2em 0;
    white-space: pre-wrap;
}
code, kbd, samp {
    font-family: Consolas, "Courier New", monospace;
    font-size: 90%;
    background-color: @codebg;
}
pre code { background-color: transparent; font-size: 100%; padding: 0; }
hr { border: 0; border-top: 1px solid @rule; margin: 1.8em 0; }
table { border-collapse: collapse; margin: 1.2em 0; }
th, td { border: 1px solid @rule; padding: 0.35em 0.7em; text-align: left; }
th { background-color: @codebg; font-family: "Segoe UI", Arial, sans-serif; font-size: 94%; }
img { max-width: 100%; }
::selection { background-color: @selbg; color: @selfg; }
)CSS";

        replace_all(css, "@fontpx", std::to_string(std::max(1, font_px)) + "px");
        replace_all(css, "@paper", paper);
        replace_all(css, "@ink", ink);
        replace_all(css, "@tealhi", teal_hi);
        replace_all(css, "@teal", teal);
        replace_all(css, "@soft", soft);
        replace_all(css, "@rule", rule);
        replace_all(css, "@codebg", code_bg);
        replace_all(css, "@selbg", select_b);
        replace_all(css, "@selfg", select_f);
        return css;
    }

    bool load(const std::string& markup, bool dark, int size)
    {
        doc.reset();
        offset     = 0;
        dark_mode  = dark;
        font_px    = size > 0 ? size : 16;
        paper      = dark ? RGB(0x18, 0x23, 0x27) : RGB(0xFA, 0xF9, 0xF5);
        if(paper_brush)
        {
            DeleteObject(paper_brush);
            paper_brush = nullptr;
        }
        if(width <= 0)
        {
            width = 640;
        }
        if(height <= 0)
        {
            height = 480;
        }
        container.clear_link();
        container.font_size(font_px);
        container.viewport(width, height);
        doc = litehtml::document::createFromString(litehtml::estring(markup), &container, litehtml::master_css,
                                                   stylesheet(dark, font_px));
        if(!doc)
        {
            return false;
        }
        doc->render(static_cast<litehtml::pixel_t>(width));
        clamp_offset();
        return true;
    }

    void resize(int new_width, int new_height)
    {
        if(width == new_width && height == new_height) return;
        width  = std::max(1, new_width);
        height = std::max(1, new_height);
        container.viewport(width, height);
        if(doc)
        {
            doc->render(static_cast<litehtml::pixel_t>(width));
        }
        clamp_offset();
    }

    int document_height() const
    {
        return doc ? static_cast<int>(std::ceil(doc->height().value())) : 0;
    }

    int max_offset() const
    {
        return std::max(0, document_height() - height);
    }

    void clamp_offset()
    {
        offset = std::min(std::max(offset, 0), max_offset());
    }

    void scroll_to(int y)
    {
        offset = std::min(std::max(y, 0), max_offset());
    }

    // painting ------------------------------------------------------------
    void paint(HDC target, RECT dirty)
    {
        if(!target)
        {
            return;
        }
        const RECT surface{0, 0, width, height};
        RECT       area{};
        if(!IntersectRect(&area, &dirty, &surface))
        {
            return;
        }
        if(!paper_brush)
        {
            paper_brush = CreateSolidBrush(paper);
        }
        HBRUSH fill = paper_brush ? paper_brush : static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH));
        if(!doc || width <= 0)
        {
            FillRect(target, &area, fill);
            return;
        }

        const std::size_t row_bytes = static_cast<std::size_t>(width) * 4u;
        if(row_bytes == 0 || row_bytes > static_cast<std::size_t>(kMaxRasterBytes))
        {
            paint_direct(target, area, fill);
            return;
        }
        const int max_rows = static_cast<int>(static_cast<std::size_t>(kMaxRasterBytes) / row_bytes);
        if(max_rows < 1)
        {
            paint_direct(target, area, fill);
            return;
        }

        int y = area.top;
        while(y < area.bottom)
        {
            const int rows = std::min(max_rows, static_cast<int>(area.bottom) - y);
            if(!ensure_strip(width, rows))
            {
                paint_direct(target, area, fill);
                return;
            }
            RECT raster{0, 0, width, rows};
            FillRect(strip.dc, &raster, fill);

            const int           top  = y + offset;
            // This litehtml revision tests translated bounds in the destination DC.
            litehtml::position  clip(0, 0, width, rows);
            doc->draw(reinterpret_cast<litehtml::uint_ptr>(strip.dc), 0, -static_cast<litehtml::pixel_t>(top), &clip);

            BitBlt(target, area.left, y, area.right - area.left, rows, strip.dc, area.left, 0, SRCCOPY);
            y += rows;
        }
    }

    // Fallback used when no strip raster can be allocated: draw straight into the
    // target, clipped to the dirty rectangle.
    void paint_direct(HDC target, const RECT& area, HBRUSH fill)
    {
        const int saved = SaveDC(target);
        IntersectClipRect(target, area.left, area.top, area.right, area.bottom);
        FillRect(target, &area, fill);
        if(doc)
        {
            const litehtml::position clip(static_cast<int>(area.left), static_cast<int>(area.top),
                                          static_cast<int>(area.right - area.left), static_cast<int>(area.bottom - area.top));
            doc->draw(reinterpret_cast<litehtml::uint_ptr>(target), 0, -static_cast<litehtml::pixel_t>(offset), &clip);
        }
        RestoreDC(target, saved);
    }

    // interaction ---------------------------------------------------------
    static const std::function<void(const litehtml::position&)>& no_redraw()
    {
        static const std::function<void(const litehtml::position&)> empty = [](const litehtml::position&) {};
        return empty;
    }

    void mouse(UINT message, int x, int y)
    {
        if(!doc)
        {
            return;
        }
        const litehtml::pixel_t document_y = y + offset;
        switch(message)
        {
        case WM_MOUSEMOVE: doc->on_mouse_over(x, document_y, x, y, no_redraw()); break;
        case WM_LBUTTONDOWN:
            // Keep the hovered element current so a click without a preceding move works.
            doc->on_mouse_over(x, document_y, x, y, no_redraw());
            doc->on_lbutton_down(x, document_y, x, y, no_redraw());
            break;
        case WM_LBUTTONUP:
            doc->on_mouse_over(x, document_y, x, y, no_redraw());
            doc->on_lbutton_up(x, document_y, x, y, no_redraw());
            break;
        case WM_LBUTTONDBLCLK:
            doc->on_lbutton_double_click(x, document_y, x, y, litehtml::mouse_modifier_none, no_redraw());
            break;
        case WM_MOUSELEAVE:
        case WM_NCMOUSELEAVE: doc->on_mouse_leave(no_redraw()); break;
        default: break;
        }
    }

    void scroll_into_view(const litehtml::position& box)
    {
        constexpr int margin = 24;
        const int     top    = static_cast<int>(box.y) - margin;
        const int     bottom = static_cast<int>(box.bottom()) + margin;
        if(top < offset)
        {
            scroll_to(top);
        }
        else if(bottom > offset + height)
        {
            scroll_to(bottom - height);
        }
    }

    void focus_next(bool reverse)
    {
        if(!doc)
        {
            return;
        }
        const std::optional<litehtml::position> box =
            reverse ? doc->focus_prev(no_redraw()) : doc->focus_next(no_redraw());
        if(box)
        {
            scroll_into_view(*box);
        }
    }

    void activate()
    {
        if(!doc)
        {
            return;
        }
        if(const litehtml::element::ptr element = doc->get_focused_element())
        {
            element->on_click();
        }
    }
};

Reader::Reader() :
    impl_(std::make_unique<Impl>())
{
}

Reader::~Reader() = default;

bool Reader::load(const std::string& markup, bool dark, int font_px)
{
    return impl_ && impl_->load(markup, dark, font_px);
}

void Reader::resize(int width, int height)
{
    if(impl_)
    {
        impl_->resize(width, height);
    }
}

void Reader::paint(HDC target, RECT dirty)
{
    if(impl_)
    {
        impl_->paint(target, dirty);
    }
}

int Reader::height() const
{
    return impl_ ? impl_->document_height() : 0;
}

int Reader::scroll() const
{
    return impl_ ? impl_->offset : 0;
}

void Reader::scroll_to(int y)
{
    if(impl_)
    {
        impl_->scroll_to(y);
    }
}

void Reader::mouse(UINT message, int x, int y)
{
    if(impl_)
    {
        impl_->mouse(message, x, y);
    }
}

void Reader::focus_next(bool reverse)
{
    if(impl_)
    {
        impl_->focus_next(reverse);
    }
}

void Reader::activate()
{
    if(impl_)
    {
        impl_->activate();
    }
}

std::string Reader::take_link()
{
    return impl_ ? impl_->container.take_link() : std::string();
}

std::string Reader::selection() const
{
    return impl_ && impl_->doc ? impl_->doc->get_selection() : std::string();
}

void Reader::select_all()
{
    if(impl_ && impl_->doc)
    {
        impl_->doc->select_all_text(nullptr);
    }
}

std::size_t Reader::peak_pixels_bytes() const
{
    return impl_ ? impl_->peak_bytes : 0;
}

} // namespace sbl
