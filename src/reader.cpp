// sbl::Reader — native litehtml reader view.
//
// The document is laid out by litehtml at the client width and painted through a
// reusable top-down 32-bit DIB strip of at most 1 MiB: paint() walks the dirty
// rows in strips, draws the document into the strip at the right y-scroll with
// litehtml's own clipping chain, then blits the requested columns to the target
// HDC. A 4K window therefore never allocates a full-window bitmap.
//
// load_page() feeds the reader the live host page: author markup and CSS, the
// host image rasters (premultiplied BGRA) and the host action resources. Images
// are composited straight from the host rasters into the strip; no Bitmap or
// copy of the pixels is retained.

#include "reader.h"
#include "page_names.h"
#include "navigation.h"

#include <litehtml.h>
#include <litehtml/el_form.h>
#include <litehtml/el_input.h>
#include <litehtml/el_select.h>
#include <litehtml/render_item.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <functional>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>

namespace
{

constexpr int kMaxRasterBytes = 1 << 20;
// A print job shares the page's images while its display strip is still live.
constexpr int kMaxPrintBytes = 512 << 10;
static_assert(sbl::image_budget + kMaxRasterBytes + kMaxPrintBytes < 10'000'000);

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

std::string to_utf8(const std::wstring& text)
{
    if(text.empty())
    {
        return {};
    }
    const int length = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr,
                                           nullptr);
    if(length <= 0)
    {
        return {};
    }
    std::string utf8(static_cast<std::size_t>(length), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), utf8.data(), length, nullptr, nullptr);
    return utf8;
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

// UTF-8 offset helpers. The text control state keeps byte offsets that are always on a
// codepoint boundary; these move an offset to the previous or next such boundary.
bool is_continuation(unsigned char value)
{
    return (value & 0xC0u) == 0x80u;
}

std::size_t boundary_offset(const std::string& text, std::size_t offset)
{
    if(offset > text.size())
    {
        offset = text.size();
    }
    while(offset > 0 && offset < text.size() && is_continuation(static_cast<unsigned char>(text[offset])))
    {
        --offset;
    }
    return offset;
}

std::size_t prev_offset(const std::string& text, std::size_t offset)
{
    if(offset == 0 || text.empty())
    {
        return 0;
    }
    if(offset > text.size())
    {
        offset = text.size();
    }
    --offset;
    while(offset > 0 && is_continuation(static_cast<unsigned char>(text[offset])))
    {
        --offset;
    }
    return offset;
}

std::size_t next_offset(const std::string& text, std::size_t offset)
{
    if(offset >= text.size())
    {
        return text.size();
    }
    ++offset;
    while(offset < text.size() && is_continuation(static_cast<unsigned char>(text[offset])))
    {
        ++offset;
    }
    return offset;
}

// application/x-www-form-urlencoded
std::string form_encode(const std::string& value)
{
    static const char* hex = "0123456789ABCDEF";
    std::string        out;
    out.reserve(value.size());
    for(const unsigned char ch : value)
    {
        if((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '-' || ch == '.' ||
           ch == '_' || ch == '~')
        {
            out.push_back(static_cast<char>(ch));
        } else if(ch == ' ')
        {
            out.push_back('+');
        } else
        {
            out.push_back('%');
            out.push_back(hex[ch >> 4]);
            out.push_back(hex[ch & 0x0Fu]);
        }
    }
    return out;
}

std::string encode_form_body(const std::vector<litehtml::form_field>& fields)
{
    std::string body;
    for(const auto& field : fields)
    {
        if(!body.empty())
        {
            body.push_back('&');
        }
        body += form_encode(field.name);
        body.push_back('=');
        body += form_encode(field.value);
    }
    return body;
}

bool parse_node(const char* value, unsigned& node)
{
    if(!value || !*value)
    {
        return false;
    }
    char*               end    = nullptr;
    const unsigned long parsed = std::strtoul(value, &end, 10);
    if(end == value)
    {
        return false;
    }
    node = static_cast<unsigned>(parsed);
    return true;
}

// The script node of an element: its own data-sbl, else the nearest ancestor's.
void node_of(const litehtml::element::ptr& el, sbl::Action& action)
{
    if(!el)
    {
        return;
    }
    if(parse_node(el->get_attr("data-sbl"), action.node))
    {
        return;
    }
    for(auto ancestor = el->parent(); ancestor; ancestor = ancestor->parent())
    {
        if(parse_node(ancestor->get_attr("data-sbl"), action.node))
        {
            return;
        }
    }
}

// A click action unless a submission was recorded: the native submit is the whole action.
bool holds_form(const sbl::Action& action)
{
    return !action.method.empty();
}

bool append_field(sbl::Action& action, const std::string& name, const std::string& value)
{
    if(name.empty())
    {
        return false;
    }
    if(!holds_form(action))
    {
        return true; // nothing to submit: the field was not asked for
    }
    if(!action.body.empty())
    {
        action.body.push_back('&');
    }
    action.body += form_encode(name);
    action.body.push_back('=');
    action.body += form_encode(value);
    return true;
}

void append_image_field(sbl::Action& action, const litehtml::element::ptr& el)
{
    if(action.image_x < 0 || !el || el->get_control_type() != litehtml::control_type::image || el->is_disabled())
    {
        return;
    }
    const char* name = el->get_attr("name");
    if(!name || !*name)
    {
        return;
    }
    append_field(action, std::string(name) + ".x", std::to_string(action.image_x));
    append_field(action, std::string(name) + ".y", std::to_string(action.image_y));
}

bool clipboard_write(const std::string& utf8)
{
    const std::wstring wide = to_wide(utf8);
    if(!OpenClipboard(nullptr))
    {
        return false;
    }
    bool ok = false;
    if(EmptyClipboard())
    {
        const std::size_t bytes = (wide.size() + 1) * sizeof(wchar_t);
        if(HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes))
        {
            if(void* target = GlobalLock(memory))
            {
                std::memcpy(target, wide.c_str(), bytes);
                GlobalUnlock(memory);
                ok = SetClipboardData(CF_UNICODETEXT, memory) != nullptr;
            }
            if(!ok)
            {
                GlobalFree(memory);
            }
        }
    }
    CloseClipboard();
    return ok;
}

bool clipboard_read(std::wstring& text)
{
    text.clear();
    if(!IsClipboardFormatAvailable(CF_UNICODETEXT) || !OpenClipboard(nullptr))
    {
        return false;
    }
    if(HANDLE handle = GetClipboardData(CF_UNICODETEXT))
    {
        if(const auto* source = static_cast<const wchar_t*>(GlobalLock(handle)))
        {
            text = source;
            GlobalUnlock(handle);
        }
    }
    CloseClipboard();
    return !text.empty();
}

std::string decode_fragment(std::string text)
{
    const auto hex = [](char c) {
        if(c >= '0' && c <= '9') return c - '0';
        if(c >= 'a' && c <= 'f') return c - 'a' + 10;
        if(c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    std::size_t written = 0;
    for(std::size_t i = 0; i < text.size(); ++i)
    {
        if(text[i] == '%' && i + 2 < text.size())
        {
            const int hi = hex(text[i + 1]), lo = hex(text[i + 2]);
            if(hi >= 0 && lo >= 0)
            {
                text[written++] = static_cast<char>((hi << 4) | lo);
                i += 2;
                continue;
            }
        }
        text[written++] = text[i];
    }
    text.resize(written);
    return text;
}

litehtml::element::ptr find_element_by_id(const litehtml::element::ptr& root, const std::string& id)
{
    if(!root)
    {
        return nullptr;
    }
    if(const char* value = root->get_attr("id"); value && id == value)
    {
        return root;
    }
    for(const auto& child : root->children())
    {
        if(litehtml::element::ptr found = find_element_by_id(child, id))
        {
            return found;
        }
    }
    return nullptr;
}

// Only the markers survive a layout rebuild between activation and submission.
struct Submission {
    unsigned form = 0, button = 0;
};

class LiveForm final : public litehtml::el_form
{
public:
    LiveForm(const litehtml::document::ptr& doc, Submission& submitting) : el_form(doc), current(submitting) {}
    bool submit_form(const litehtml::element::ptr& submitter) override
    {
        auto button = submitter ? submitter : find_default_submit_button();
        parse_node(get_attr("data-sbl"), current.form);
        if(button) parse_node(button->get_attr("data-sbl"), current.button);
        const bool result = el_form::submit_form(button);
        current = {};
        return result;
    }
private:
    Submission& current;
};

// An explicitly cleared dropdown differs from one awaiting its default first option.
class EmptySelect final : public litehtml::el_select
{
public:
    using el_select::el_select;
    void parse_attributes() override
    {
        el_select::parse_attributes();
        for(const auto& child : children())
        {
            if(child->tag() == litehtml::_option_) child->set_selected(false);
            if(child->tag() == litehtml::_optgroup_)
                for(const auto& option : child->children()) option->set_selected(false);
        }
    }
};

// Only the painted fallback changes. litehtml still owns the submitter and its value.
class DefaultSubmit final : public litehtml::el_input
{
public:
    using el_input::el_input;
    void draw(litehtml::uint_ptr hdc, litehtml::pixel_t x, litehtml::pixel_t y, const litehtml::position* clip,
              const litehtml::clipping* chain, const std::shared_ptr<litehtml::render_item>& item) override
    {
        auto pos = item->pos();
        pos.x += x;
        pos.y += y;
        pos.round();
        auto* container = get_document()->container();
        const auto font = css().get_font();
        if(pos.width >= container->text_width("Submit", font))
        {
            el_input::draw(hdc, x, y, clip, chain, item);
            return;
        }
        const auto& layers = css().get_bg().m_image;
        const bool icon = std::any_of(layers.begin(), layers.end(), [](const auto& image) {
            return image.image_id.value_or(0) != 0;
        });
        html_tag::draw(hdc, x, y, clip, chain, item);
        if(icon || !pos.does_intersect(clip)) return;
        const float width = container->text_width("Go", font).value();
        const float height = css().get_font_metrics().height.value();
        if(width > pos.width.value())
        {
            pos.x -= item->padding_left();
            pos.width += item->padding_left() + item->padding_right();
        }
        if(width > pos.width.value()) return;
        const litehtml::clipping bounds(pos, {}, chain);
        const litehtml::position label(pos.x + (pos.width.value() - width) / 2,
                                       pos.y + std::max(0.0f, (pos.height.value() - height) / 2), width, height);
        container->draw_text(hdc, "Go", font, css().get_color(), label, &bounds);
    }
};

// GDI implementation of litehtml::document_container: fonts, text, list markers,
// borders, backgrounds and host-supplied images. No external input, no network.
class ReaderContainer final : public litehtml::document_container
{
  public:
    struct Surface
    {
        unsigned char* bits   = nullptr;
        int            width  = 0;
        int            height = 0;
    };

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
    void attach(const sbl::PageData* data)
    {
        m_data = data;
        m_sources.clear();
        m_requests.clear();
        m_stylesheet_urls.clear();
        m_action = sbl::Action{};
        m_events.clear();
        m_popup = false;
        edited.clear();
    }
    void surface(unsigned char* bits, int width, int height)
    {
        m_surface.bits   = bits;
        m_surface.width  = width;
        m_surface.height = height;
    }
    sbl::Action take_action()
    {
        sbl::Action action = std::move(m_action);
        m_action           = sbl::Action{};
        return action;
    }
    std::vector<std::pair<unsigned, std::string>> take_events()
    {
        std::vector<std::pair<unsigned, std::string>> events = std::move(m_events);
        m_events.clear();
        return events;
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

    std::vector<std::string> take_image_requests() { return std::exchange(m_requests, {}); }

    // A matched style or a new DOM node can introduce images after HTML discovery.
    // Only the browser submits requests, after litehtml has finished running.
    litehtml::uint_ptr load_image(const std::string& src, const std::string& base, bool) override
    {
        if(!m_data || src.empty()) return 0;
        auto key = m_data->resource_key(src, base);
        if(key.empty()) return 0;
        const auto found = m_data->images.find(key);
        if(found == m_data->images.end())
        {
            if(m_requests.size() < m_data->image_slots && m_data->pixel_bytes < sbl::image_budget &&
               std::find(m_requests.begin(), m_requests.end(), key) == m_requests.end())
                m_requests.push_back(std::move(key));
            return 0;
        }
        if(found->second.pixels.empty()) return 0;
        for(std::size_t index = 0; index < m_sources.size(); ++index)
        {
            if(m_sources[index] == &found->second)
            {
                return static_cast<litehtml::uint_ptr>(index + 1);
            }
        }
        m_sources.push_back(&found->second);
        return static_cast<litehtml::uint_ptr>(m_sources.size());
    }

    void get_image_size(litehtml::uint_ptr image_id, litehtml::size& size) override
    {
        const sbl::Raster* raster = raster_for(image_id);
        if(!raster || raster->width == 0 || raster->height == 0)
        {
            size = litehtml::size();
            return;
        }
        const unsigned width  = raster->original_width != 0 ? raster->original_width : raster->width;
        const unsigned height = raster->original_height != 0 ? raster->original_height : raster->height;
        size = litehtml::size(static_cast<litehtml::pixel_t>(static_cast<int>(width)),
                              static_cast<litehtml::pixel_t>(static_cast<int>(height)));
    }

    void draw_image(litehtml::uint_ptr hdc, const litehtml::background_layer& layer, litehtml::uint_ptr image_id,
                    const litehtml::clipping* clip) override
    {
        HDC                dc     = reinterpret_cast<HDC>(hdc);
        const sbl::Raster* raster = raster_for(image_id);
        if(!dc || !raster || raster->width == 0 || raster->height == 0)
        {
            return;
        }
        litehtml::position area = layer.border_box;
        if(layer.clip_box.width.value() > 0.0f && layer.clip_box.height.value() > 0.0f)
        {
            area = area.intersect(layer.clip_box);
        }
        if(area.width.value() <= 0.0f || area.height.value() <= 0.0f)
        {
            return;
        }
        litehtml::position origin = layer.origin_box;
        if(origin.width.value() <= 0.0f || origin.height.value() <= 0.0f)
        {
            origin = area;
        }

        const int bound_l = static_cast<int>(std::floor(area.x.value()));
        const int bound_t = static_cast<int>(std::floor(area.y.value()));
        const int bound_r = static_cast<int>(std::ceil(area.right().value()));
        const int bound_b = static_cast<int>(std::ceil(area.bottom().value()));
        const int x0      = static_cast<int>(std::floor(origin.x.value()));
        const int y0      = static_cast<int>(std::floor(origin.y.value()));
        const int x1      = static_cast<int>(std::ceil(origin.right().value()));
        const int y1      = static_cast<int>(std::ceil(origin.bottom().value()));
        const int width   = x1 - x0;
        const int height  = y1 - y0;
        if(width <= 0 || height <= 0)
        {
            return;
        }

        const auto repeat_x = layer.repeat == litehtml::background_repeat_repeat ||
                              layer.repeat == litehtml::background_repeat_repeat_x;
        const auto repeat_y = layer.repeat == litehtml::background_repeat_repeat ||
                              layer.repeat == litehtml::background_repeat_repeat_y;

        const int saved = push_clip(dc, clip);
        if(m_surface.bits && m_surface.width > 0 && m_surface.height > 0)
        {
            composite(dc, *raster, x0, y0, width, height, repeat_x, repeat_y, bound_l, bound_t, bound_r, bound_b);
        } else
        {
            draw_raster_gdi(dc, *raster, x0, y0, width, height, bound_l, bound_t, bound_r, bound_b);
        }
        RestoreDC(dc, saved);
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

    void on_anchor_click(const char* url, const litehtml::element::ptr& el) override
    {
        if(!url)
        {
            return;
        }
        m_link = url;
        if(!m_data)
        {
            return;
        }
        sbl::Action action;
        action.href = url;
        if(el)
        {
            if(const char* target = el->get_attr("target"))
            {
                action.target = target;
            }
            node_of(el, action);
        }
        if(action.node) m_events.emplace_back(action.node, "click");
        m_action     = std::move(action);
    }

    // Native controls act inside litehtml first (submit, reset, toggle, selection); this hook turns
    // the element's [data-sbl] into the script node of its click event and lets it bubble unless the
    // click was captured. A submission is never replaced by the click action.
    bool on_element_click(const litehtml::element::ptr& el) override
    {
        if(!m_data || !el)
        {
            return false;
        }
        // Let litehtml reach the native button before dispatching its click.
        if(el->get_control_type() == litehtml::control_type::none)
        {
            for(auto parent = el->parent(); parent; parent = parent->parent())
                if(parent->tag() == litehtml::_button_) return false;
        }
        if(holds_form(m_action) && el->get_control_type() == litehtml::control_type::image)
        {
            const auto box = el->get_placement();
            m_action.image_x = std::max(0, static_cast<int>(m_press_x - box.x.value()));
            m_action.image_y = std::max(0, static_cast<int>(m_press_y - box.y.value()));
            append_image_field(m_action, el);
        }
        sbl::Action action;
        node_of(el, action);
        if(action.node == 0)
        {
            return false;
        }
        if(!holds_form(m_action) && !m_action.input)
        {
            // A control that holds text reports it as typed; the document already updated the text
            // before the click reached this hook.
            const litehtml::control_data state = el->get_control_data();
            if(const auto* text = std::get_if<litehtml::text_control_data>(&state))
            {
                action.input = true;
                action.value = text->text;
            }
            // Dispatch at the hit node, but take the default navigation from its enclosing link.
            for(auto parent = el; parent; parent = parent->parent())
            {
                if(parent->tag() != litehtml::_a_) continue;
                action.href = parent->get_attr("href", "");
                action.target = parent->get_attr("target", "");
                break;
            }
            m_action = std::move(action);
        }
        m_events.emplace_back(action.node, "click");
        return true;
    }

    void on_submit(const litehtml::form_data& data) override
    {
        if(!m_data)
        {
            return;
        }
        sbl::Action action;
        action.node   = m_form.form;
        action.submitter = m_form.button;
        action.href   = data.action;
        action.method = data.method == "post" ? "post" : "get";
        action.target = data.target;
        action.body   = encode_form_body(data.fields);
        m_action      = std::move(action);
    }

    static bool control_value(const litehtml::control_data& data, std::string& value)
    {
        if(const auto* text = std::get_if<litehtml::text_control_data>(&data)) value = text->text;
        else if(const auto* checked = std::get_if<bool>(&data)) value = *checked ? "1" : "0";
        else if(const auto* select = std::get_if<litehtml::select_control_data>(&data))
        {
            for(const auto& group : select->groups) for(const auto& option : group.options)
            {
                if(!option.selected) continue;
                if(!value.empty()) value += ',';
                value += std::to_string(option.index);
            }
        }
        else return false;
        return true;
    }

    void on_change(const litehtml::element::ptr& el, const char*, const litehtml::control_data& data) override
    {
        if(!m_data || !el || restoring || holds_form(m_action)) return;
        sbl::Action action;
        action.input = true;
        if(!control_value(data, action.value)) return;
        node_of(el, action);
        if(action.node != 0)
        {
            edited.insert(action.node);
            m_events.emplace_back(action.node, "input");
            if(!std::holds_alternative<litehtml::text_control_data>(data)) m_events.emplace_back(action.node, "change");
        }
        m_action = std::move(action);
    }

    std::unordered_set<unsigned> edited;
    bool restoring = false;

    bool show_select_popup(const litehtml::element::ptr&, const char*, const litehtml::select_control_data&) override
    {
        m_popup = m_data != nullptr;
        return m_popup;
    }
    bool take_popup() { return std::exchange(m_popup, false); }

    void on_mouse_event(const litehtml::element::ptr&, litehtml::mouse_event) override {}

    // Records the point of a mouse-down so an image button reports it.
    void press(litehtml::pixel_t x, litehtml::pixel_t y)
    {
        m_press_x = x;
        m_press_y = y;
    }

    // litehtml reports the CSS cursor of the element under the pointer (anchors report "pointer",
    // text reports "text"). The shell keeps the class arrow cursor, and DefWindowProc restores it on
    // every WM_SETCURSOR, which arrives just before each WM_MOUSEMOVE, so the cursor is re-applied
    // here instead of only when the keyword changes.
    void set_cursor(const char* cursor) override
    {
        m_cursor = cursor_id(cursor);
        apply_cursor();
    }
    // Called when the pointer leaves the page: back to the arrow the shell expects.
    void reset_cursor()
    {
        if(m_cursor == IDC_ARROW)
        {
            return;
        }
        m_cursor = IDC_ARROW;
        apply_cursor();
    }

    // Use the response URL as the base of the sheet, including after redirects.
    // Serve only downloaded sheets, once each, to terminate recursive imports.
    void import_css(std::string& text, const std::string& url, std::string& baseurl) override
    {
        text.clear();
        if(!m_data || url.empty()) return;
        auto key = m_data->resource_key(url, baseurl);
        if(const auto found = m_data->styles.find(key); found != m_data->styles.end() &&
           m_stylesheet_urls.insert(key).second)
        {
            text = found->second.text;
            baseurl = found->second.final_url.empty() ? key : found->second.final_url;
        }
    }

    void get_viewport(litehtml::position& viewport) const override
    {
        viewport = m_viewport;
    }

    litehtml::element::ptr create_element(const char* tag, const litehtml::string_map& attrs,
                                          const std::shared_ptr<litehtml::document>& doc) override
    {
        if(m_data && !std::strcmp(tag, "form")) return std::make_shared<LiveForm>(doc, m_form);
        if(m_data && !std::strcmp(tag, "input"))
        {
            const auto type = attrs.find("type"), value = attrs.find("value");
            if(type != attrs.end() && !_stricmp(type->second.c_str(), "submit") &&
               (value == attrs.end() || value->second.empty())) return std::make_shared<DefaultSubmit>(doc);
        }
        if(m_data && !std::strcmp(tag, "select") && attrs.contains("data-sbl-empty"))
            return std::make_shared<EmptySelect>(doc);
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
    const sbl::Raster* raster_for(litehtml::uint_ptr image_id) const
    {
        if(!m_data || image_id == 0 || image_id > m_sources.size())
        {
            return nullptr;
        }
        return m_sources[static_cast<std::size_t>(image_id) - 1];
    }

    static void blend(unsigned char* dest, const unsigned char* source)
    {
        const unsigned alpha = source[3];
        if(alpha == 0)
        {
            return;
        }
        if(alpha == 255)
        {
            dest[0] = source[0];
            dest[1] = source[1];
            dest[2] = source[2];
        }
        else
        {
            const unsigned inverse = 255u - alpha;
            dest[0] = static_cast<unsigned char>(source[0] + (dest[0] * inverse) / 255u);
            dest[1] = static_cast<unsigned char>(source[1] + (dest[1] * inverse) / 255u);
            dest[2] = static_cast<unsigned char>(source[2] + (dest[2] * inverse) / 255u);
        }
        dest[3] = 255;
    }

    // Premultiplied source-over of the host raster into the strip, scaled to the origin box and
    // tiled according to the layer repeat. Reads the host pixels in place: no copy is made.
    void composite(HDC dc, const sbl::Raster& raster, int x0, int y0, int tile_w, int tile_h, bool repeat_x, bool repeat_y,
                   int bound_l, int bound_t, int bound_r, int bound_b)
    {
        if(!m_surface.bits || !dc || tile_w <= 0 || tile_h <= 0)
        {
            return;
        }
        const std::size_t needed = static_cast<std::size_t>(raster.width) * raster.height * 4u;
        if(raster.pixels.size() < needed)
        {
            return;
        }
        int clip_l = 0;
        int clip_t = 0;
        int clip_r = m_surface.width;
        int clip_b = m_surface.height;
        RECT dc_clip{};
        if(GetClipBox(dc, &dc_clip) != ERROR)
        {
            if(dc_clip.right <= dc_clip.left || dc_clip.bottom <= dc_clip.top)
            {
                return;
            }
            clip_l = std::max(clip_l, static_cast<int>(dc_clip.left));
            clip_t = std::max(clip_t, static_cast<int>(dc_clip.top));
            clip_r = std::min(clip_r, static_cast<int>(dc_clip.right));
            clip_b = std::min(clip_b, static_cast<int>(dc_clip.bottom));
        }
        clip_l = std::max(clip_l, bound_l);
        clip_t = std::max(clip_t, bound_t);
        clip_r = std::min(clip_r, bound_r);
        clip_b = std::min(clip_b, bound_b);
        if(clip_r <= clip_l || clip_b <= clip_t)
        {
            return;
        }

        GdiFlush();
        const int            stride   = m_surface.width * 4;
        const int            image_w  = static_cast<int>(raster.width);
        const int            image_h  = static_cast<int>(raster.height);
        const unsigned char* src      = raster.pixels.data();
        for(int y = clip_t; y < clip_b; ++y)
        {
            int local_y = y - y0;
            if(repeat_y)
            {
                local_y %= tile_h;
                if(local_y < 0)
                {
                    local_y += tile_h;
                }
            }
            else if(local_y < 0 || local_y >= tile_h)
            {
                continue;
            }
            const int source_y = std::min(image_h - 1, static_cast<int>(static_cast<long long>(local_y) * image_h / tile_h));
            unsigned char* dest_row = m_surface.bits + static_cast<std::size_t>(y) * static_cast<std::size_t>(stride);
            for(int x = clip_l; x < clip_r; ++x)
            {
                int local_x = x - x0;
                if(repeat_x)
                {
                    local_x %= tile_w;
                    if(local_x < 0)
                    {
                        local_x += tile_w;
                    }
                }
                else if(local_x < 0 || local_x >= tile_w)
                {
                    continue;
                }
                const int source_x = std::min(image_w - 1, static_cast<int>(static_cast<long long>(local_x) * image_w / tile_w));
                blend(dest_row + static_cast<std::size_t>(x) * 4u,
                      src + (static_cast<std::size_t>(source_y) * raster.width + static_cast<std::size_t>(source_x)) * 4u);
            }
        }
    }

    // Fallback without a surface raster: GDI paints the pixels into the target, clipped to the box.
    static void draw_raster_gdi(HDC dc, const sbl::Raster& raster, int x0, int y0, int width, int height, int bound_l,
                                int bound_t, int bound_r, int bound_b)
    {
        if(!dc || raster.width == 0 || raster.height == 0 ||
           raster.pixels.size() < static_cast<std::size_t>(raster.width) * raster.height * 4u)
        {
            return;
        }
        BITMAPINFO info{};
        info.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth       = static_cast<LONG>(raster.width);
        info.bmiHeader.biHeight      = -static_cast<LONG>(raster.height); // top-down
        info.bmiHeader.biPlanes      = 1;
        info.bmiHeader.biBitCount    = 32;
        info.bmiHeader.biCompression = BI_RGB;
        IntersectClipRect(dc, bound_l, bound_t, bound_r, bound_b);
        StretchDIBits(dc, x0, y0, width, height, 0, 0, static_cast<int>(raster.width), static_cast<int>(raster.height),
                      raster.pixels.data(), &info, DIB_RGB_COLORS, SRCCOPY);
    }

    // Maps a CSS cursor keyword to a system cursor. Unknown keywords fall back to an arrow.
    static const wchar_t* cursor_id(const char* cursor)
    {
        if(!cursor || !*cursor)
        {
            return IDC_ARROW;
        }
        const auto is = [cursor](const char* name) { return std::strcmp(cursor, name) == 0; };
        if(is("pointer") || is("hand"))
        {
            return IDC_HAND;
        }
        if(is("text") || is("vertical-text"))
        {
            return IDC_IBEAM;
        }
        if(is("crosshair"))
        {
            return IDC_CROSS;
        }
        if(is("wait") || is("progress"))
        {
            return IDC_WAIT;
        }
        if(is("help"))
        {
            return IDC_HELP;
        }
        if(is("not-allowed") || is("no-drop"))
        {
            return IDC_NO;
        }
        if(is("move") || is("all-scroll") || is("grab") || is("grabbing") || is("ew-resize") || is("ns-resize"))
        {
            return IDC_SIZEALL;
        }
        return IDC_ARROW;
    }

    void apply_cursor() const
    {
        if(const HCURSOR handle = LoadCursorW(nullptr, m_cursor))
        {
            ::SetCursor(handle);
        }
    }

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
    const wchar_t*     m_cursor = IDC_ARROW;
    const sbl::PageData*     m_data = nullptr;
    // PageData outlives the document. Inserting more images preserves element addresses.
    std::vector<const sbl::Raster*> m_sources;
    std::vector<std::string> m_requests;
    std::unordered_set<std::string> m_stylesheet_urls;
    Surface                  m_surface;
    sbl::Action              m_action;
    Submission               m_form;
    bool                     m_popup = false;
    litehtml::pixel_t        m_press_x = 0;
    litehtml::pixel_t        m_press_y = 0;
    std::vector<std::pair<unsigned, std::string>> m_events;
};

} // namespace

namespace sbl
{

std::string PageData::resource_key(const std::string& ref, const std::string& sheet) const
{
    if(ref.empty() || ref.size() > 8192) return {};
    auto first = ref.find_first_not_of(" \t\n\r\f");
    if(first == ref.npos || ref[first] == '#') return {};
    if(base.empty() && !sheet.starts_with("http://") && !sheet.starts_with("https://")) return ref;
    auto url = resolve_link(sheet.empty() ? std::wstring_view(base) : std::wstring_view(wide(sheet)), wide(ref));
    if(auto hash = url.find(L'#'); hash != url.npos) url.resize(hash);
    return url.size() <= 8192 ? utf8(url) : std::string{};
}

struct Reader::Impl
{
    PageNames               names;
    ReaderContainer         container;
    litehtml::document::ptr doc;
    litehtml::pixel_t press_x = 0; // document coordinates of the last mouse-down
    litehtml::pixel_t press_y = 0;

    int         width      = 0;
    int         height     = 0;
    int         offset     = 0;
    int         font_px    = 16;
    bool        dark_mode  = false;
    bool        live       = false;
    std::size_t peak_bytes = 0;
    wchar_t     pending_high = 0;

    COLORREF paper       = RGB(0xFA, 0xF9, 0xF5);
    HBRUSH   paper_brush = nullptr;

    struct Strip
    {
        HDC            dc      = nullptr;
        HBITMAP        bitmap  = nullptr;
        HGDIOBJ        restore = nullptr;
        unsigned char* bits    = nullptr;
        int            width   = 0;
        int            height  = 0;
    } strip;

    ~Impl()
    {
        PageNames::Scope scope(names);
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
        container.surface(nullptr, 0, 0);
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
        strip.bits    = static_cast<unsigned char*>(bits);
        strip.restore = SelectObject(dc, bitmap);
        if(!strip.restore || strip.restore == HGDI_ERROR)
        {
            strip.restore = nullptr;
            free_strip();
            return false;
        }
        strip.width  = strip_width;
        strip.height = strip_height;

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

    void defaults(int size)
    {
        offset      = 0;
        font_px     = size > 0 ? size : 16;
        pending_high = 0;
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
    }

    bool load(const std::string& markup, bool dark, int size)
    {
        doc.reset();
        names.reset();
        live       = false;
        dark_mode  = dark;
        paper      = dark ? RGB(0x18, 0x23, 0x27) : RGB(0xFA, 0xF9, 0xF5);
        container.attach(nullptr);
        defaults(size);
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

    struct Control
    {
        litehtml::control_type type;
        litehtml::control_data state;
        bool edited;
    };

    static unsigned marker(const litehtml::element::ptr& el)
    {
        unsigned node = 0;
        if(el) parse_node(el->get_attr("data-sbl"), node);
        return node;
    }

    template<class Visit>
    static void visit_nodes(const litehtml::element::ptr& el, const Visit& visit)
    {
        if(!el) return;
        if(const auto id = marker(el)) visit(el, id);
        for(const auto& child : el->children()) visit_nodes(child, visit);
    }

    bool refresh_submission(Action& action)
    {
        if(!doc || !action.node) return false;
        litehtml::element::ptr form, button;
        visit_nodes(doc->root(), [&](const auto& el, unsigned id) {
            if(id == action.node && el->tag() == litehtml::_form_) form = el;
            if(id == action.submitter && el->is_submit_control()) button = el;
        });
        if(!form || (action.submitter && !button)) return false;
        if(button)
        {
            auto parent = button->parent();
            while(parent && parent->tag() != litehtml::_form_) parent = parent->parent();
            if(parent != form) return false;
        }
        // Collect fields through litehtml without firing another click or submit event.
        if(!doc->submit_form(form, button)) return false;
        auto fresh = container.take_action();
        if(!holds_form(fresh) || fresh.node != action.node) return false;
        fresh.image_x = action.image_x;
        fresh.image_y = action.image_y;
        append_image_field(fresh, button);
        action = std::move(fresh);
        return true;
    }

    bool load_page(const std::string& markup, const PageData& data, int size, bool preserve)
    {
        std::unordered_map<unsigned, Control> saved;
        const auto focus = preserve && live && doc ? marker(doc->get_focused_element()) : 0;
        const auto surrogate = pending_high;
        if(preserve && live && doc && (focus || !container.edited.empty()))
        {
            visit_nodes(doc->root(), [&](const auto& el, unsigned id) {
                const bool edited = container.edited.contains(id);
                if(id == focus || edited)
                    saved.emplace(id, Control{el->get_control_type(), el->get_control_data(), edited});
            });
        }
        doc.reset();
        names.reset();
        live      = true;
        dark_mode = false;
        paper     = RGB(0xFF, 0xFF, 0xFF); // a live page starts on a plain white page
        container.attach(&data);
        defaults(size);
        // The author supplies its own styling through <style> and the host styles map.
        doc = litehtml::document::createFromString(litehtml::estring(markup), &container, litehtml::master_css,
                                                   std::string());
        if(!doc)
        {
            container.attach(nullptr);
            live = false;
            return false;
        }
        litehtml::element::ptr refocus;
        if(!saved.empty())
        {
            container.restoring = true;
            visit_nodes(doc->root(), [&](const auto& el, unsigned id) {
                auto it = saved.find(id);
                if(it == saved.end() || it->second.type != el->get_control_type()) return;
                const auto& old = it->second;
                if(id == focus) refocus = el;
                // Matching text can keep its caret, even if the value came from a script.
                bool restore = old.edited;
                if(!restore && std::holds_alternative<litehtml::text_control_data>(old.state))
                    restore = std::get<litehtml::text_control_data>(el->get_control_data()).text ==
                              std::get<litehtml::text_control_data>(old.state).text;
                if(restore && !std::holds_alternative<std::monostate>(old.state))
                {
                    el->update_focused(old.state);
                    if(old.edited) container.edited.insert(id);
                }
            });
            container.restoring = false;
        }
        doc->render(static_cast<litehtml::pixel_t>(width));
        if(refocus && focus_candidate(refocus))
        {
            doc->set_focus(refocus, true, no_redraw());
            pending_high = surrogate;
        }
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
            if(live)
            {
                doc->media_changed(); // width/height media queries follow the resize
            }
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
    bool draw_strip(int top, int rows, HBRUSH fill)
    {
        if(!ensure_strip(width, rows)) return false;
        RECT raster{0, 0, width, rows};
        FillRect(strip.dc, &raster, fill);
        // litehtml tests translated bounds in the destination DC.
        litehtml::position clip(0, 0, width, rows);
        container.surface(strip.bits, strip.width, rows);
        doc->draw(reinterpret_cast<litehtml::uint_ptr>(strip.dc), 0, -static_cast<litehtml::pixel_t>(top), &clip);
        container.surface(nullptr, 0, 0);
        return true;
    }

    bool print_sheet(HDC target, int first_row, int output_width, int output_height)
    {
        if(!target || !doc || width <= 0 || width > kMaxPrintBytes / 4 || height <= 0 ||
           first_row < 0 || first_row >= document_height() || output_width <= 0 || output_height <= 0) return false;
        const int visible = std::min(height, document_height() - first_row);
        const int max_rows = kMaxPrintBytes / (width * 4);
        BITMAPINFO info{};
        info.bmiHeader = {sizeof(BITMAPINFOHEADER), width, 0, 1, 32, BI_RGB};
        for(int y = 0; y < visible; y += max_rows)
        {
            const int rows = std::min(max_rows, visible - y);
            // Round shared boundaries once so adjacent strips neither overlap nor leave gaps.
            const int top = MulDiv(y, output_height, height);
            const int bottom = std::max(1, MulDiv(y + rows, output_height, height));
            if(bottom <= top) continue;
            if(!draw_strip(first_row + y, rows, static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH)))) return false;
            GdiFlush();
            info.bmiHeader.biHeight = -rows;
            if(StretchDIBits(target, 0, top, output_width, bottom - top, 0, 0, width, rows,
                             strip.bits, &info, DIB_RGB_COLORS, SRCCOPY) <= 0) return false;
        }
        return true;
    }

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
            if(!draw_strip(y + offset, rows, fill))
            {
                paint_direct(target, area, fill);
                return;
            }
            BitBlt(target, area.left, y, area.right - area.left, rows, strip.dc, area.left, 0, SRCCOPY);
            y += rows;
        }
    }

    // Fallback used when no strip raster can be allocated: draw straight into the
    // target, clipped to the dirty rectangle.
    void paint_direct(HDC target, const RECT& area, HBRUSH fill)
    {
        container.surface(nullptr, 0, 0);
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

    bool mouse(UINT message, int x, int y)
    {
        if(!doc)
        {
            return false;
        }
        // The document reports repaint areas through the redraw callback; the returned flag is the
        // union of those callbacks and litehtml's own "state changed" result.
        bool       repaint = false;
        const auto redraw  = [&repaint](const litehtml::position&) { repaint = true; };

        const litehtml::pixel_t document_y = y + offset;
        switch(message)
        {
        case WM_MOUSEMOVE:
            if(doc->on_mouse_over(x, document_y, x, y, redraw))
            {
                repaint = true;
            }
            break;
        case WM_LBUTTONDOWN:
            // Keep the hovered element current so a click without a preceding move works.
            if(doc->on_mouse_over(x, document_y, x, y, redraw))
            {
                repaint = true;
            }
            if(doc->on_lbutton_down(x, document_y, x, y, redraw))
            {
                repaint = true;
            }
            press_x = x; // an image button submits the point it was pressed on
            press_y = document_y;
            break;
        case WM_LBUTTONUP:
            if(doc->on_mouse_over(x, document_y, x, y, redraw))
            {
                repaint = true;
            }
            container.press(press_x, press_y);
            if(doc->on_lbutton_up(x, document_y, x, y, redraw))
            {
                repaint = true;
            }
            break;
        case WM_LBUTTONDBLCLK:
            if(doc->on_lbutton_double_click(x, document_y, x, y, litehtml::mouse_modifier_none, redraw))
            {
                repaint = true;
            }
            break;
        case WM_MOUSELEAVE:
        case WM_NCMOUSELEAVE:
            if(doc->on_mouse_leave(redraw))
            {
                repaint = true;
            }
            container.reset_cursor();
            break;
        default: break;
        }
        return repaint;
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

    // The reader's own tab order: the reader view focuses only anchors with an href; the live
    // page also reaches the enabled form controls, exactly the set litehtml walks.
    bool focus_candidate(const litehtml::element::ptr& el) const
    {
        if(!el || !el->can_be_focused())
        {
            return false;
        }
        if(!live && !el->get_attr("href"))
        {
            return false;
        }
        const std::optional<int> tab_index = el->tab_index();
        if(tab_index && *tab_index < 0)
        {
            return false;
        }
        const auto& css = el->css();
        if(css.get_display() == litehtml::display_none || css.get_display() == litehtml::display_contents ||
           css.get_visibility() != litehtml::visibility_visible)
        {
            return false;
        }
        // Links inside a display:none subtree are not rendered; litehtml skips those as well.
        for(auto ancestor = el->parent(); ancestor; ancestor = ancestor->parent())
        {
            if(ancestor->css().get_display() == litehtml::display_none)
            {
                return false;
            }
        }
        return true;
    }

    void collect_focusables(const litehtml::element::ptr& el, litehtml::elements_list& out) const
    {
        if(!el || el->css().get_display() == litehtml::display_none)
        {
            return;
        }
        if(focus_candidate(el))
        {
            out.push_back(el);
        }
        for(const auto& child : el->children())
        {
            collect_focusables(child, out);
        }
    }

    static int focus_order(const litehtml::element::ptr& el)
    {
        const std::optional<int> tab_index = el->tab_index();
        return tab_index && *tab_index > 0 ? *tab_index : 0;
    }

    // Drops the document focus so the next focus_step in the shell can leave the reader.
    void clear_focus()
    {
        if(doc && doc->get_focused_element())
        {
            doc->set_focus(nullptr, false, no_redraw());
        }
    }

    bool focus_next(bool reverse)
    {
        if(!doc || !doc->root())
        {
            clear_focus();
            return false;
        }
        litehtml::elements_list links;
        collect_focusables(doc->root(), links);
        if(links.empty())
        {
            clear_focus();
            return false;
        }
        links.sort([](const litehtml::element::ptr& a, const litehtml::element::ptr& b) {
            const int a_index = focus_order(a);
            const int b_index = focus_order(b);
            if(a_index == 0 || b_index == 0)
            {
                // Positive tabindex values come first; zero/absent keep document order.
                return a_index != 0;
            }
            return a_index < b_index;
        });

        auto target = reverse ? std::prev(links.end()) : links.begin();
        if(const litehtml::element::ptr focused = doc->get_focused_element())
        {
            const auto at = std::find(links.begin(), links.end(), focused);
            if(at == links.end())
            {
                clear_focus(); // the focus sits outside the link order: the shell owns it again
                return false;
            }
            if(reverse)
            {
                if(at == links.begin())
                {
                    clear_focus(); // stepping back would wrap past the first link
                    return false;
                }
                target = std::prev(at);
            } else
            {
                const auto after = std::next(at);
                if(after == links.end())
                {
                    clear_focus(); // stepping on would wrap past the last link
                    return false;
                }
                target = after;
            }
        }

        // Let litehtml perform the step so :focus-visible styles and the scroll box stay theirs.
        const std::optional<litehtml::position> box =
            reverse ? doc->focus_prev(no_redraw()) : doc->focus_next(no_redraw());
        if(!box || doc->get_focused_element() != *target)
        {
            clear_focus(); // the document order disagreed with ours: hand the focus back to the shell
            return false;
        }
        scroll_into_view(*box);
        return true;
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

    bool scroll_anchor(const std::string& name)
    {
        if(!doc || name.empty())
        {
            return false;
        }
        // Literal IDs take precedence over a single percent-decoding pass. A '+' stays literal.
        auto element = find_element_by_id(doc->root(), name);
        if(!element && name.find('%') != name.npos)
        {
            const auto decoded = decode_fragment(name);
            if(decoded != name) element = find_element_by_id(doc->root(), decoded);
        }
        if(!element)
        {
            return false;
        }
        doc->ensure_layout();
        const litehtml::position box = element->get_placement();
        scroll_to(static_cast<int>(std::floor(box.y.value())));
        return true;
    }

    // text editing --------------------------------------------------------
    bool editing() const
    {
        if(!live || !doc)
        {
            return false;
        }
        const litehtml::element::ptr element = doc->get_focused_element();
        if(!element)
        {
            return false;
        }
        switch(element->get_control_type())
        {
        case litehtml::control_type::text:
        case litehtml::control_type::number:
        case litehtml::control_type::password:
        case litehtml::control_type::search:
        case litehtml::control_type::textarea: return true;
        default: return false;
        }
    }

    // Typing reaches the focused control natively; the text stays litehtml's state.
    bool fetch_text(litehtml::text_control_data& data, litehtml::control_type& type)
    {
        if(!live || !doc)
        {
            return false;
        }
        const litehtml::element::ptr element = doc->get_focused_element();
        if(!element)
        {
            return false;
        }
        type = element->get_control_type();
        switch(type)
        {
        case litehtml::control_type::text:
        case litehtml::control_type::number:
        case litehtml::control_type::password:
        case litehtml::control_type::search:
        case litehtml::control_type::textarea: break;
        default: return false;
        }
        const litehtml::control_data state = element->get_control_data();
        const auto*                 text  = std::get_if<litehtml::text_control_data>(&state);
        if(!text)
        {
            return false;
        }
        data                  = *text;
        data.caret            = boundary_offset(data.text, data.caret);
        data.selection_start  = boundary_offset(data.text, data.selection_start);
        data.selection_end    = boundary_offset(data.text, data.selection_end);
        return true;
    }

    // Editing is native litehtml state: the caret, the selection and the control stay litehtml's.
    bool commit(const litehtml::text_control_data& data)    {
        return doc && doc->update_focused(data, no_redraw());
    }

    bool character(wchar_t ch)
    {
        if(!live || !doc)
        {
            pending_high = 0;
            return false;
        }
        litehtml::text_control_data data;
        litehtml::control_type      type = litehtml::control_type::none;
        if(!fetch_text(data, type))
        {
            pending_high = 0;
            return false;
        }

        wchar_t buffer[2] = {0, 0};
        int     count     = 0;
        if(ch >= 0xD800 && ch <= 0xDBFF)
        {
            pending_high = ch; // wait for the low surrogate
            return true;
        }
        if(ch >= 0xDC00 && ch <= 0xDFFF)
        {
            if(pending_high == 0)
            {
                return false;
            }
            buffer[0]    = pending_high;
            buffer[1]    = ch;
            count        = 2;
            pending_high = 0;
        } else
        {
            pending_high = 0;
            if(ch < 0x20 && ch != L'\t' && ch != L'\n')
            {
                return false;
            }
            buffer[0] = ch;
            count     = 1;
        }

        const bool multiline = type == litehtml::control_type::textarea;
        if(!multiline && (ch == L'\n' || ch == L'\t'))
        {
            return false;
        }
        const std::string encoded = to_utf8(std::wstring(buffer, static_cast<std::size_t>(count)));
        if(encoded.empty())
        {
            return false;
        }

        std::size_t start = std::min(data.selection_start, data.selection_end);
        std::size_t end   = std::max(data.selection_start, data.selection_end);
        start             = boundary_offset(data.text, start);
        end               = boundary_offset(data.text, end);
        if(start < end)
        {
            data.text.erase(start, end - start);
            data.caret = start;
        }
        data.text.insert(data.caret, encoded);
        data.caret += encoded.size();
        data.selection_start = data.caret;
        data.selection_end   = data.caret;
        data.caret_visible   = true;
        return commit(data);
    }

    bool choose(unsigned node, int index, int direction = 0)
    {
        const auto el = doc ? doc->get_focused_element() : nullptr;
        if(!node || marker(el) != node || el->get_control_type() != litehtml::control_type::select) return false;
        auto state = std::get<litehtml::select_control_data>(el->get_control_data());
        int selected = -1, next = -1;
        for(const auto& group : state.groups) for(const auto& item : group.options)
            if(item.selected) selected = item.index;
        for(const auto& group : state.groups) for(const auto& item : group.options)
        {
            if(group.disabled || item.disabled) continue;
            if(!direction && item.index == index) next = index;
            if(direction > 0 && item.index > selected && next < 0) next = item.index;
            if(direction < 0 && (selected < 0 || item.index < selected)) next = item.index;
        }
        if(next < 0) return direction != 0;
        for(auto& group : state.groups) for(auto& item : group.options) item.selected = item.index == next;
        return doc->update_focused(state, no_redraw());
    }

    HMENU take_select_menu(POINT& origin, unsigned& node)
    {
        if(!container.take_popup() || !doc) return nullptr;
        const auto el = doc->get_focused_element();
        node = marker(el);
        if(!node || el->get_control_type() != litehtml::control_type::select) return nullptr;
        const auto box = el->get_placement();
        origin = {static_cast<int>(box.x), static_cast<int>(box.bottom()) - offset};
        const auto state = std::get<litehtml::select_control_data>(el->get_control_data());
        auto menu = CreatePopupMenu();
        if(!menu) return nullptr;
        for(const auto& group : state.groups) for(const auto& option : group.options)
        {
            if(option.index >= 1024) break;
            const UINT flags = MF_STRING | (option.selected ? MF_CHECKED : 0) |
                               (group.disabled || option.disabled ? MF_GRAYED : 0);
            auto label = to_wide(option.label.substr(0, 512));
            for(std::size_t i = 0; i < label.size(); ++i)
            {
                if(label[i] == '&') label.insert(i++, 1, '&');
                else if(label[i] < 32) label[i] = ' ';
            }
            AppendMenuW(menu, flags, option.index + 1, label.c_str());
        }
        if(GetMenuItemCount(menu) > 0) return menu;
        DestroyMenu(menu);
        return nullptr;
    }

    bool key(UINT vk, bool shift, bool ctrl)
    {
        pending_high = 0;
        if(!live || !doc)
        {
            return false;
        }
        litehtml::text_control_data data;
        litehtml::control_type      type = litehtml::control_type::none;
        if(!fetch_text(data, type))
        {
            if(type == litehtml::control_type::select && (vk == VK_DOWN || vk == VK_UP))
                return choose(marker(doc->get_focused_element()), -1, vk == VK_DOWN ? 1 : -1);
            if(vk == VK_SPACE && type != litehtml::control_type::none)
            {
                activate();
                return true;
            }
            return false;
        }
        const litehtml::text_control_data before = data;
        const bool                        multiline = type == litehtml::control_type::textarea;
        std::size_t                       sel_a     = boundary_offset(data.text, std::min(data.selection_start, data.selection_end));
        std::size_t                       sel_b     = boundary_offset(data.text, std::max(data.selection_start, data.selection_end));
        bool                              has_sel   = sel_a != sel_b;

        const auto collapse = [&data](std::size_t position) {
            data.caret           = position;
            data.selection_start = position;
            data.selection_end   = position;
            data.caret_visible   = true;
        };
        const auto extend = [&data, has_sel, sel_a, sel_b](std::size_t position) {
            std::size_t anchor = data.caret;
            if(has_sel)
            {
                if(data.caret >= sel_b)
                {
                    anchor = sel_a;
                } else if(data.caret <= sel_a)
                {
                    anchor = sel_b;
                } else
                {
                    anchor = sel_a;
                }
            }
            data.caret           = position;
            data.selection_start = std::min(anchor, position);
            data.selection_end   = std::max(anchor, position);
            data.caret_visible   = true;
        };
        const auto finish = [&]() -> bool {
            const bool changed = before.text != data.text || before.caret != data.caret ||
                                 before.selection_start != data.selection_start ||
                                 before.selection_end != data.selection_end;
            if(!changed)
            {
                return false;
            }
            data.caret_visible = true;
            return commit(data);
        };
        const auto erase_selection = [&]() {
            data.text.erase(sel_a, sel_b - sel_a);
            collapse(sel_a);
            has_sel = false;
        };

        if(ctrl)
        {
            switch(vk)
            {
            case 'A':
                data.selection_start = 0;
                data.selection_end   = data.text.size();
                data.caret           = data.text.size();
                return finish();
            case 'C':
                if(!has_sel)
                {
                    return false;
                }
                return clipboard_write(data.text.substr(sel_a, sel_b - sel_a));
            case 'X':
                if(!has_sel || !clipboard_write(data.text.substr(sel_a, sel_b - sel_a)))
                {
                    return false;
                }
                erase_selection();
                return finish();
            case 'V':
                {
                    std::wstring clipboard;
                    if(!clipboard_read(clipboard))
                    {
                        return false;
                    }
                    const std::string pasted = to_utf8(clipboard);
                    std::string       clean;
                    clean.reserve(pasted.size());
                    for(const char value : pasted)
                    {
                        const unsigned char byte = static_cast<unsigned char>(value);
                        if(byte == '\r')
                        {
                            continue;
                        }
                        if(byte == '\n' || byte == '\t')
                        {
                            clean.push_back(multiline ? value : ' ');
                        } else if(byte >= 0x20)
                        {
                            clean.push_back(value);
                        }
                    }
                    if(clean.empty())
                    {
                        return false;
                    }
                    if(has_sel)
                    {
                        erase_selection();
                    }
                    data.text.insert(data.caret, clean);
                    data.caret += clean.size();
                    collapse(data.caret);
                    return finish();
                }
            default: return false;
            }
        }

        switch(vk)
        {
        case VK_BACK:
            if(has_sel)
            {
                erase_selection();
            } else if(data.caret > 0)
            {
                const std::size_t from = prev_offset(data.text, data.caret);
                data.text.erase(from, data.caret - from);
                collapse(from);
            } else
            {
                return false;
            }
            return finish();
        case VK_DELETE:
            if(has_sel)
            {
                erase_selection();
            } else if(data.caret < data.text.size())
            {
                const std::size_t to = next_offset(data.text, data.caret);
                data.text.erase(data.caret, to - data.caret);
                collapse(data.caret);
            } else
            {
                return false;
            }
            return finish();
        case VK_LEFT:
            if(shift)
            {
                extend(prev_offset(data.text, data.caret));
            }
            else
            {
                collapse(has_sel ? sel_a : prev_offset(data.text, data.caret));
            }
            return finish();
        case VK_RIGHT:
            if(shift)
            {
                extend(next_offset(data.text, data.caret));
            }
            else
            {
                collapse(has_sel ? sel_b : next_offset(data.text, data.caret));
            }
            return finish();
        case VK_HOME:
            if(shift)
            {
                extend(0);
            }
            else
            {
                collapse(0);
            }
            return finish();
        case VK_END:
            if(shift)
            {
                extend(data.text.size());
            }
            else
            {
                collapse(data.text.size());
            }
            return finish();
        case VK_UP:
            if(multiline)
            {
                return false;
            }
            if(shift)
            {
                extend(0);
            }
            else
            {
                collapse(0);
            }
            return finish();
        case VK_DOWN:
            if(multiline)
            {
                return false;
            }
            if(shift)
            {
                extend(data.text.size());
            }
            else
            {
                collapse(data.text.size());
            }
            return finish();
        case VK_RETURN:
            if(multiline)
            {
                if(has_sel)
                {
                    erase_selection();
                }
                data.text.insert(data.caret, 1, '\n');
                ++data.caret;
                collapse(data.caret);
                return finish();
            }
            return doc->submit_focused_form(no_redraw());
        default: return false;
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
    PageNames::Scope scope(impl_->names);
    return impl_->load(markup, dark, font_px);
}

bool Reader::load_page(const std::string& markup, const PageData& data, int font_px, bool preserve)
{
    PageNames::Scope scope(impl_->names);
    return impl_->load_page(markup, data, font_px, preserve);
}

void Reader::accept_script_snapshot() { impl_->container.edited.clear(); }

std::vector<std::pair<unsigned, std::string>> Reader::edited_controls() const
{
    PageNames::Scope scope(impl_->names);
    std::vector<std::pair<unsigned, std::string>> edits;
    if(!impl_->doc || impl_->container.edited.empty()) return edits;
    Impl::visit_nodes(impl_->doc->root(), [&](const auto& el, unsigned id) {
        if(!impl_->container.edited.contains(id)) return;
        std::string value;
        if(ReaderContainer::control_value(el->get_control_data(), value)) edits.emplace_back(id, std::move(value));
    });
    return edits;
}

std::vector<std::string> Reader::take_image_requests() { return impl_->container.take_image_requests(); }
HMENU Reader::take_select_menu(POINT& origin, unsigned& node)
{
    PageNames::Scope scope(impl_->names);
    return impl_->take_select_menu(origin, node);
}
bool Reader::select_option(unsigned node, int index)
{
    PageNames::Scope scope(impl_->names);
    return impl_->choose(node, index);
}

Action Reader::take_action()
{
    return impl_ ? impl_->container.take_action() : Action{};
}

bool Reader::refresh_submission(Action& action)
{
    PageNames::Scope scope(impl_->names);
    return impl_->refresh_submission(action);
}

std::vector<std::pair<unsigned, std::string>> Reader::take_events()
{
    return impl_ ? impl_->container.take_events() : std::vector<std::pair<unsigned, std::string>>{};
}

bool Reader::key(UINT key, bool shift, bool ctrl)
{
    PageNames::Scope scope(impl_->names);
    return impl_->key(key, shift, ctrl);
}

bool Reader::character(wchar_t ch)
{
    PageNames::Scope scope(impl_->names);
    return impl_->character(ch);
}

bool Reader::editing() const
{
    PageNames::Scope scope(impl_->names);
    return impl_->editing();
}

bool Reader::scroll_anchor(const std::string& name)
{
    PageNames::Scope scope(impl_->names);
    return impl_->scroll_anchor(name);
}

void Reader::discard_surface()
{
    if(impl_)
    {
        impl_->free_strip();
    }
}

void Reader::resize(int width, int height)
{
    PageNames::Scope scope(impl_->names);
    impl_->resize(width, height);
}

void Reader::paint(HDC target, RECT dirty)
{
    PageNames::Scope scope(impl_->names);
    impl_->paint(target, dirty);
}

bool Reader::print_sheet(HDC target, int first_row, int output_width, int output_height)
{
    PageNames::Scope scope(impl_->names);
    return impl_->print_sheet(target, first_row, output_width, output_height);
}

int Reader::height() const
{
    PageNames::Scope scope(impl_->names);
    return impl_->document_height();
}

int Reader::scroll() const
{
    return impl_ ? impl_->offset : 0;
}

void Reader::scroll_to(int y)
{
    PageNames::Scope scope(impl_->names);
    impl_->scroll_to(y);
}

bool Reader::mouse(UINT message, int x, int y)
{
    PageNames::Scope scope(impl_->names);
    return impl_->mouse(message, x, y);
}

bool Reader::focus_next(bool reverse)
{
    PageNames::Scope scope(impl_->names);
    return impl_->focus_next(reverse);
}

void Reader::activate()
{
    PageNames::Scope scope(impl_->names);
    impl_->activate();
}

std::string Reader::take_link()
{
    return impl_ ? impl_->container.take_link() : std::string();
}

std::string Reader::selection() const
{
    PageNames::Scope scope(impl_->names);
    return impl_->doc ? impl_->doc->get_selection() : std::string();
}

void Reader::select_all()
{
    PageNames::Scope scope(impl_->names);
    if(impl_->doc)
    {
        impl_->doc->select_all_text(nullptr);
    }
}

std::size_t Reader::peak_pixels_bytes() const
{
    return impl_ ? impl_->peak_bytes : 0;
}

} // namespace sbl
