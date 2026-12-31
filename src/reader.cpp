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
#include "load_profile.h"
#include "css_support.h"
#include "css_selectors.h"
#include "css_interaction.h"
#include "css_transform.h"
#include "css_filters.h"
#include "css_background_clip.h"
#include "css_color_scheme.h"
#include "css_shapes.h"
#include "font_layout.h"
#include "text_decoration.h"
#include "local_fonts.h"
#include "page_names.h"
#include "navigation.h"

#include <litehtml.h>
#include <litehtml/el_form.h>
#include <litehtml/el_input.h>
#include <litehtml/el_select.h>
#include <litehtml/el_text.h>
#include <litehtml/render_item.h>
#include <litehtml/render_text.h>
#include "css_pseudos.h"
#include "css_paint.h"
#include "css_borders.h"
#include "image_sampling.h"
#include "mask_paint.h"
#include "svg_paint.h"
#include "svg.h"

#include <algorithm>
#include <cctype>
#include <charconv>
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
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>

namespace
{

constexpr int kInkBytes = sbl::paint::InkStrip::bytes;
constexpr int kMaxRasterBytes = (1 << 20) - kInkBytes;
// A print job shares the page's images while its display strip is still live.
constexpr int kMaxPrintBytes = (512 << 10) - kInkBytes;
constexpr int kEffectBytes = 384 << 10;
constexpr int kEffectDepth = 4;
static_assert(sbl::image_budget + kMaxRasterBytes + kMaxPrintBytes + 2 * kInkBytes <= 9'572'864);

// A rounded clip or a path can turn every pixel into a GDI call. Read the
// disjoint device rectangles once and walk their intersections with the strip.
// Callers have reset any world transform and work in viewport coordinates.
template<class Visit>
void clipped_spans(HDC dc, int region, int left, int top, int right, int bottom, Visit visit)
{
    if(right <= left || bottom <= top || region == NULLREGION) return;
    GdiFlush();
    if(region != COMPLEXREGION) {
        for(int y=top; y<bottom; ++y) visit(y,left,right);
        return;
    }

    POINT origin{};
    if(HRGN clip = CreateRectRgn(0,0,0,0)) {
        alignas(RGNDATA) unsigned char storage[sizeof(RGNDATAHEADER) + 512*sizeof(RECT)];
        auto* data = reinterpret_cast<RGNDATA*>(storage);
        DWORD bytes = 0;
        if(GetViewportOrgEx(dc,&origin) && GetClipRgn(dc,clip) == 1)
            bytes = GetRegionData(clip,sizeof(storage),data);
        DeleteObject(clip);
        if(bytes >= sizeof(RGNDATAHEADER) && data->rdh.iType == RDH_RECTANGLES &&
           data->rdh.nCount <= (bytes-sizeof(RGNDATAHEADER))/sizeof(RECT)) {
            for(DWORD i=0; i<data->rdh.nCount; ++i) {
                RECT r;
                std::memcpy(&r,storage+sizeof(RGNDATAHEADER)+i*sizeof(RECT),sizeof(r));
                OffsetRect(&r,-origin.x,-origin.y);
                const int start = std::max(left,int(r.left)), end = std::min(right,int(r.right));
                if(start >= end) continue;
                for(int y=std::max(top,int(r.top)); y<std::min(bottom,int(r.bottom)); ++y)
                    visit(y,start,end);
            }
            return;
        }
    }
    // Unusually complex paths can exceed the fixed scratch space.
    for(int y=top; y<bottom; ++y) {
        int start = left;
        for(int x=left; x<right; ++x) if(!PtVisible(dc,x,y)) {
            if(start < x) visit(y,start,x);
            start = x+1;
        }
        if(start < right) visit(y,start,right);
    }
}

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

litehtml::element::ptr fragment_element(const litehtml::element::ptr& root, const std::string& name)
{
    if(!root || name.empty()) return {};
    // A literal ID wins over a legacy named anchor, then try a single
    // percent-decoding pass. Remember fallbacks during the same walk.
    const auto decoded = name.find('%') == name.npos ? std::string{} : decode_fragment(name);
    litehtml::element::ptr anchor, decoded_id, decoded_anchor;
    const auto find_id = [&](auto&& visit, const litehtml::element::ptr& node) -> litehtml::element::ptr {
        if(const char* id = node->get_attr("id"))
        {
            if(name == id) return node;
            if(!decoded_id && !decoded.empty() && decoded == id) decoded_id = node;
        }
        if(node->tag() == litehtml::_a_)
        {
            if(const char* value = node->get_attr("name"))
            {
                if(!anchor && name == value) anchor = node;
                if(!decoded_anchor && !decoded.empty() && decoded == value) decoded_anchor = node;
            }
        }
        for(const auto& child : node->children())
            if(auto found = visit(visit, child)) return found;
        return {};
    };
    if(auto id = find_id(find_id, root)) return id;
    if(anchor) return anchor;
    return decoded_id ? decoded_id : decoded_anchor;
}

// Only the markers survive a layout rebuild between activation and submission.
struct Submission {
    unsigned form = 0, button = 0;
};

class VideoControl final : public litehtml::html_tag
{
public:
    using html_tag::html_tag;
    std::string source;

    bool appendChild(const litehtml::element::ptr& child) override
    {
        // Suppress fallback content, including its form and link defaults, in the live view.
        const auto* name = child->get_tagName();
        if(source.empty() && name && std::strcmp(name,"source")==0) {
            std::string_view type = child->get_attr("type", "");
            type = type.substr(0,type.find(';'));
            if(type.empty() || (type.size()==9 && !_strnicmp(type.data(),"video/mp4",9)))
                candidate(child->get_attr("src", ""));
        }
        return true;
    }
    void parse_attributes() override
    {
        candidate(get_attr("src", ""));
        html_tag::appendChild(std::make_shared<litehtml::el_text>(source.empty() ? "Video unavailable" : "Play video",get_document()));
        html_tag::parse_attributes();
    }
    bool can_be_focused() const override { return !source.empty() && !is_inert() && !get_attr("hidden"); }
    void snapshot(sbl::Action& action) const {
        action.video = true;
        action.href = source;
        action.muted = get_attr("muted") != nullptr;
        action.loop = get_attr("loop") != nullptr;
    }
    litehtml::control_type get_control_type() const override { return litehtml::control_type::button; }
private:
    void candidate(std::string_view value)
    {
        const auto first = value.find_first_not_of(" \t\n\r\f");
        if(first == value.npos || value.size()>8192 || value[first]=='#') return;
        source = value.substr(first,value.find_last_not_of(" \t\n\r\f")-first+1);
    }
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
        container->draw_text(hdc, "Go", font, css().get_text_fill_color(), label, &bounds);
    }
};

// GDI implementation of litehtml::document_container: fonts, text, list markers,
// borders, backgrounds and host-supplied images. No external input, no network.
class ReaderContainer final : public litehtml::document_container, public litehtml::view_transition_state,
                              public litehtml::location_state, public litehtml::scroll_style_state,
                              public litehtml::transform_host, public litehtml::shapes::Host, public litehtml::filter_host,
                              public litehtml::background_clip_host, public sbl::SelectorSnapshot
{
  public:
    struct Surface
    {
        unsigned char* bits   = nullptr;
        int            width  = 0;
        int            height = 0;
        int            top    = 0;
        int            left   = 0;
        int            right  = 0;

        unsigned char* row(int y) const { return bits + (y - top) * width * 4; }
    };

    ReaderContainer() = default;
    bool printing = false;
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
    const sbl::PageData* page_data() const { return m_data; }
    bool large_stylesheet() const { return m_css_bytes > 128 * 1024; }
    void attach(const sbl::PageData* data)
    {
        m_data = data;
        svg_tags = svg_classes = svg_ids = 0;
        if(data) for(const auto& [key, raster] : data->images)
        {
            if(!raster.inline_svg) continue;
            svg_tags |= raster.inline_svg->tags;
            svg_classes |= raster.inline_svg->classes;
            svg_ids |= raster.inline_svg->ids;
        }
        fragment_target.reset();
        watches_control_values = false;
        initial_targets = snap_ports = false;
        m_effect_depth = 0;
        m_sources.clear();
        m_pending_images.clear();
        m_svg_paints.clear();
        m_local_fonts = {};
        m_palettes.clear();
        m_feature_values.clear();
        m_svg_bytes = 0;
        m_requests.clear();
        m_style_requests.clear();
        m_requested_styles.clear();
        m_sheets.clear();
        m_css_bytes = 0;
        m_action = sbl::Action{};
        m_events.clear();
        m_popup = false;
        edited.clear();
        pending_change = 0;
    }
    bool is_local_link(const char* href) const override
    {
        if(!m_data) return false;
        if(m_data->base.empty()) return !*href || *href == '#';
        const auto& address = m_data->document_url.empty() ? m_data->base : m_data->document_url;
        const auto resolved = sbl::resolve_link(m_data->base, sbl::wide(href));
        if(resolved.empty()) return false;
        const auto without_hash = [](std::wstring_view url) { return url.substr(0, url.find(L'#')); };
        return without_hash(resolved) == without_hash(sbl::resolve_link(address, {}));
    }
    void surface(unsigned char* bits, int width, int height, int top = 0, int allocated = 0, int budget = 0,
                 int left = 0, int right = 0)
    {
        m_surface = {bits, width, height, top, left, right};
        m_strip_bytes = allocated;
        m_snapshot_budget = std::min(kEffectBytes, budget - allocated);
        m_peak_bytes = std::max(m_peak_bytes, m_transition_bytes + allocated);
    }
    int peak_bytes() const { return m_peak_bytes + m_ink.allocated(); }
    void snapshot_bytes(int bytes) { m_transition_bytes = bytes; }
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
    void add_font_face(const litehtml::css_token_vector& tokens, const litehtml::media_query_list_list::ptr& media) override
    {
        if(m_local_fonts.entries.size() >= 128) return;
        sbl::LocalFont entry;
        if(!entry.parse(tokens)) return;
        entry.media = media;
        m_local_fonts.entries.push_back(std::move(entry));
    }

    bool has_conditional_fonts() const override {
        const auto conditional = [](const auto& rules) {
            return std::any_of(rules.begin(),rules.end(),[](const auto& rule) { return bool(rule.media); });
        };
        return conditional(m_local_fonts.entries) || conditional(m_feature_values) || conditional(m_palettes);
    }

    void add_palette_values(const litehtml::css_token_vector& prelude, const litehtml::css_token_vector& body,
                            const litehtml::media_query_list_list::ptr& media) override {
        if(m_palettes.size() >= 128) return;
        sbl::PaletteValues entry;
        if(!entry.parse(prelude,body)) return;
        entry.media = media;
        m_palettes.push_back(std::move(entry));
    }

    void add_feature_values(const litehtml::css_token_vector& prelude, const litehtml::css_token_vector& body,
                            const litehtml::media_query_list_list::ptr& media) override
    {
        if(m_feature_values.size() >= 128) return;
        sbl::FontFeatureValues entry;
        if(!entry.parse(prelude,body)) return;
        entry.media = media;
        m_feature_values.push_back(std::move(entry));
    }

    litehtml::uint_ptr create_font(const litehtml::font_description& descr, const litehtml::document*,
                                   litehtml::font_metrics* fm) override
    {
        LOGFONTW lf{};
        const int height = std::max(1, static_cast<int>(std::lround(descr.size.value())));
        lf.lfHeight      = -height;
        lf.lfWidth       = 0;
        lf.lfWeight      = std::clamp(descr.weight, 1, 1000);
        lf.lfItalic      = descr.style != litehtml::font_style_normal ? TRUE : FALSE;
        lf.lfCharSet     = DEFAULT_CHARSET;
        lf.lfOutPrecision   = OUT_TT_PRECIS;
        lf.lfClipPrecision  = CLIP_DEFAULT_PRECIS;
        lf.lfQuality        = CLEARTYPE_QUALITY;
        lf.lfPitchAndFamily = DEFAULT_PITCH | FF_DONTCARE;

        const auto faces = m_local_fonts.select(descr.family,lf.lfWeight,lf.lfItalic,
                                                descr.options ? descr.options->stretch : 1.f);
        std::optional<float> first_aspect;
        const auto configure = [&](const sbl::SelectedFace& choice, LOGFONTW& native) {
            const auto* local = choice.local;
            std::copy_n(choice.face.c_str(), std::min<size_t>(choice.face.size(),LF_FACESIZE-1),native.lfFaceName);
            if(local) native.lfHeight = -std::lround(std::clamp(height*local->size,1.f,32767.f));
            std::unique_ptr<sbl::FontLayout> layout;
            if(_wcsicmp(native.lfFaceName,L"Segoe UI Emoji") == 0 ||
               (descr.options && descr.options->palette != litehtml::empty_id)) {
                layout = std::make_unique<sbl::FontLayout>();
                layout->enable_color(sbl::PaletteValues::resolve(m_palettes,choice.family,
                    descr.options ? descr.options->palette : litehtml::empty_id));
            }
            if(!descr.options && !(local && (local->options || !local->size))) return layout;
            if(!layout) layout = std::make_unique<sbl::FontLayout>();
            const auto* defaults = local ? local->options.get() : nullptr;
            const auto* selected = descr.options ? descr.options.get() : defaults;
            std::optional<litehtml::FontOptions> merged;
            if(defaults && descr.options) {
                merged.emplace(*selected);
                if(!merged->groups.count(litehtml::FontOption::alternates)) merged->alternates = defaults->alternates;
                for(const auto& [key,features] : defaults->groups) merged->groups.try_emplace(key,features);
                for(const auto& [key,value] : defaults->axes) merged->axes.try_emplace(key,value);
                selected = &*merged;
            }
            if(selected && !selected->alternates.empty() && !m_feature_values.empty()) {
                if(!merged) merged.emplace(*selected);
                sbl::FontFeatureValues::resolve(m_feature_values,choice.family,*merged);
                selected = &*merged;
            }
            if(local && !local->size) {
                if(!merged) merged.emplace(selected ? *selected : litehtml::FontOptions{});
                merged->adjust = 0;
                selected = &*merged;
            }
            layout->select(measure_dc(),native,*selected,descr.style == litehtml::font_style_oblique,local,first_aspect);
            return layout;
        };
        const auto* local = faces.front().local;
        const auto base = lf;
        auto layout = configure(faces.front(),lf);
        if(faces.size() > 1) {
            if(!layout) layout = std::make_unique<sbl::FontLayout>();
            layout->add_face(lf,local ? local->coverage : nullptr);
            for(size_t i = 1; i < faces.size(); ++i) {
                auto fallback = base;
                auto options = configure(faces[i],fallback);
                layout->add_face(fallback,faces[i].local ? faces[i].local->coverage : nullptr,std::move(options));
            }
        }
        HFONT font = CreateFontIndirectW(&lf);
        if(!font)
        {
            wcscpy_s(lf.lfFaceName, L"Segoe UI");
            font = CreateFontIndirectW(&lf);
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
            fm->super_shift = fm->ascent * 0.3f;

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
                    // Measure ex, cap and ic once per cached font. For a missing
                    // ideograph the renderer falls back to one em.
                    const MAT2 identity{{0, 1}, {0, 0}, {0, 0}, {0, 1}};
                    const auto glyph_height = [&](wchar_t code, float fallback) {
                        GLYPHMETRICS gm{};
                        if(GetGlyphOutlineW(dc, code, GGO_METRICS, &gm, 0, nullptr, &identity) == GDI_ERROR || !gm.gmBlackBoxY)
                            return fallback;
                        return static_cast<float>(gm.gmBlackBoxY);
                    };
                    // Read the two script scale factors once per cached font. Both
                    // the MATH header and the MathConstants table are big-endian.
                    constexpr DWORD math = 'M' | ('A' << 8) | ('T' << 16) | ('H' << 24);
                    unsigned char bytes[6];
                    const auto word = [&](int at) { return bytes[at] * 256 + bytes[at + 1]; };
                    if(GetFontData(dc, math, 0, bytes, 6) == 6 && word(0) == 1 && word(4) >= 10 &&
                       GetFontData(dc, math, word(4), bytes, 4) == 4 &&
                       word(0) > 0 && word(0) <= 100 && word(2) > 0 && word(2) <= 100) {
                        fm->math_script = static_cast<unsigned char>(word(0));
                        fm->math_script_script = static_cast<unsigned char>(word(2));
                    }
                    fm->x_height    = glyph_height(L'x', descr.size.value() * 0.5f);
                    fm->cap_height  = glyph_height(L'H', static_cast<float>(tm.tmAscent));
                    fm->ch_width    = static_cast<float>(zero.cx);
                    WORD ideograph = 0;
                    SIZE advance{};
                    if(GetGlyphIndicesW(dc, L"\u6C34", 1, &ideograph, GGI_MARK_NONEXISTING_GLYPHS) != GDI_ERROR &&
                       ideograph != 0xffff && GetTextExtentPoint32W(dc, L"\u6C34", 1, &advance) && advance.cx > 0)
                        fm->ic_width = static_cast<float>(advance.cx);
                    fm->line_height = static_cast<int>(tm.tmHeight + tm.tmExternalLeading);
                    if(local && (local->ascent >= 0 || local->descent >= 0 || local->gap >= 0)) {
                        const auto metric = [&](float ratio, LONG original) {
                            return ratio < 0 ? int(original) : std::clamp(int(std::lround(-lf.lfHeight * ratio)),0,32767);
                        };
                        fm->ascent = metric(local->ascent,tm.tmAscent);
                        fm->descent = metric(local->descent,tm.tmDescent);
                        fm->height = fm->ascent + fm->descent;
                        fm->line_height = fm->height + metric(local->gap,tm.tmExternalLeading);
                    }
                    fm->sub_shift   = static_cast<float>(tm.tmDescent) * 0.3f;
                    fm->super_shift = static_cast<float>(tm.tmAscent) * 0.3f;
                    if(local) {
                        const float em = static_cast<float>(-lf.lfHeight);
                        fm->sub_shift = em * sbl::script_metric(dc,local->subscript.position,true,false,fm->sub_shift.value()/em);
                        fm->super_shift = em * sbl::script_metric(dc,local->superscript.position,false,false,fm->super_shift.value()/em);
                    }
                }
                SelectObject(dc, old);
            }
        }
        if(layout && font) m_font_layouts.emplace(font, std::move(layout));
        return reinterpret_cast<litehtml::uint_ptr>(font);
    }

    void delete_font(litehtml::uint_ptr hfont) override
    {
        if(hfont)
        {
            m_font_layouts.erase(reinterpret_cast<HFONT>(hfont));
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

    sbl::FontLayout* text_layout(HFONT font, std::wstring_view run)
    {
        if(auto it = m_font_layouts.find(font); it != m_font_layouts.end()) return it->second.get();
        if(!font || !sbl::FontLayout::needs_symbol_check(run)) return nullptr;
        // Only allocate for a face that actually encounters a symbol. Share
        // the same fallback between measuring, drawing and ink masks.
        return m_font_layouts.emplace(font, std::make_unique<sbl::FontLayout>()).first->second.get();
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
        if(auto* layout = text_layout(reinterpret_cast<HFONT>(hfont), wide))
            size.cx = layout->measure(dc, wide);
        else GetTextExtentPoint32W(dc, wide.c_str(), static_cast<int>(wide.size()), &size);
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
        auto wide = to_wide(text);
        if(wide.empty()) return;
        switch(transform & litehtml::text_transform_case_mask)
        {
        case litehtml::text_transform_uppercase: CharUpperBuffW(wide.data(), static_cast<DWORD>(wide.size())); break;
        case litehtml::text_transform_lowercase: CharLowerBuffW(wide.data(), static_cast<DWORD>(wide.size())); break;
        case litehtml::text_transform_capitalize:
        {
            bool initial = true;
            for(auto& ch : wide)
            {
                if(ch == L'\u00ad') continue;
                const bool word = IsCharAlphaNumericW(ch) != FALSE;
                if(initial && word) CharUpperBuffW(&ch, 1);
                initial = !word && ch != L'\'' && ch != 0x2019;
            }
            break;
        }
        default: break;
        }
        if(transform & litehtml::text_transform_full_width)
        {
            const int length = static_cast<int>(wide.size());
            const int count = LCMapStringEx(L"ja-JP", LCMAP_FULLWIDTH, wide.data(), length, nullptr, 0, nullptr, nullptr, 0);
            if(count > 0)
            {
                std::wstring result(count, L'\0');
                if(LCMapStringEx(L"ja-JP", LCMAP_FULLWIDTH, wide.data(), length, result.data(), count, nullptr, nullptr, 0))
                    wide = std::move(result);
            }
        }
        if(transform & litehtml::text_transform_full_size_kana)
        {
            constexpr std::wstring_view small = L"ぁぃぅぇぉっゃゅょゎゕゖァィゥェォッャュョヮヵヶｧｨｩｪｫｬｭｮｯㇰㇱㇲㇳㇴㇵㇶㇷㇸㇹㇺㇻㇼㇽㇾㇿ";
            constexpr std::wstring_view full = L"あいうえおつやゆよわかけアイウエオツヤユヨワカケｱｲｳｴｵﾔﾕﾖﾂクシストヌハヒフヘホムラリルレロ";
            static_assert(small.size() == full.size());
            for(auto& ch : wide) if(auto at = small.find(ch); at != small.npos) ch = full[at];
        }
        text = to_utf8(wide);
    }

    // painting ------------------------------------------------------------
    // Check the final ink box before creating a GDI region or capturing a
    // backdrop. The strip may cover only a few columns of a much wider DIB.
    // A translation preserves the size of the ink. Other projections and
    // direct-to-device painting still use the native clip.
    bool outside_strip(const litehtml::position& box, float pad = 1) const
    {
        if(!m_surface.bits) return false;
        double dx = 0, dy = 0;
        if(!m_transforms.empty()) {
            const auto& m = m_transforms.back().plane.m;
            if(m[0] != 1 || m[4] != 1 || m[8] != 1 || m[1] || m[3] || m[6] || m[7]) return false;
            dx = m[2];
            dy = m[5];
            pad += 1;
        }
        return box.top().value() + dy > m_surface.top + m_surface.height + pad ||
               box.bottom().value() + dy < m_surface.top - pad ||
               box.left().value() + dx > m_surface.right + pad || box.right().value() + dx < m_surface.left - pad;
    }

    // During a background clip the surface contains the unmasked layer.
    // Reveal its premultiplied channels in the saved backdrop only where
    // the glyphs, decorations, or border cover the pixel. Repeated coverage
    // accumulates as a union, including partially covered glyph edges.
    template<class Sample>
    void paint_ink(litehtml::uint_ptr hdc, const litehtml::position& area, const litehtml::clipping* clip,
                   Sample sample)
    {
        visit_pixels(hdc,area,clip,[&](unsigned char* pixel,float x,float y) {
            const auto ink = sample(x,y);
            if(!m_clip_output) return sbl::paint::over(pixel,ink);
            const unsigned a = ink.alpha;
            if(!a) return;
            auto* out = m_clip_output + (pixel - m_surface.bits);
            for(int i=0; i<4; ++i)
                out[i] = static_cast<unsigned char>((pixel[i]*a + out[i]*(255-a) + 127)/255);
        });
    }

    void draw_clipped_background(litehtml::uint_ptr hdc, const litehtml::clipped_background& bg) override
    {
        if(!m_surface.bits || m_effects.size() >= kEffectDepth) return;
        const bool text = bg.layer.clip_mode != litehtml::background_box_border_area && !bg.item.children().empty();
        const bool border_area = bg.layer.clip_mode != litehtml::background_box_text && bg.border.is_visible();
        if(!text && !border_area) return;
        // One regular snapshot, sized and retried by the strip allocator.
        // The source can be an image, gradient or color, with any blend mode.
        push_opacity(hdc,1.f);
        bg.source.draw_layer(hdc,bg.index,bg.layer,this,bg.chain);
        auto& before = m_effects.back().before;
        if(!before.empty()) {
            GdiFlush();
            m_clip_output = before.data();
            if(border_area) {
                litehtml::borders edges = bg.border;
                edges.radius = bg.layer.border_radius;
                edges.left.color.alpha = edges.right.color.alpha = edges.top.color.alpha = edges.bottom.color.alpha = 255;
                const sbl::paint::BorderPaint border(edges,bg.border_box);
                paint_ink(hdc,bg.border_box,bg.chain,[&](float x,float y) { return border(x,y); });
            }
            if(text)
                bg.item.draw_background_text(hdc,bg.x,bg.y,bg.dirty,bg.chain);
            m_clip_output = nullptr;
            std::memcpy(m_surface.bits,before.data(),before.size());
        }
        m_effects.pop_back();
    }

    void draw_decoration(litehtml::uint_ptr hdc, const char* text, litehtml::uint_ptr hfont,
                         const litehtml::font_description& font, litehtml::web_color current,
                         const litehtml::position& pos, const litehtml::clipping* clip,
                         unsigned edges, bool above) override
    {
        using namespace litehtml;
        using Options = DecorationOptions;
        const auto color = m_clip_output ? web_color::white :
            font.decoration_color.is_current_color ? current : font.decoration_color;
        const auto lines = font.decoration_line & (above ? text_decoration_line_line_through :
            text_decoration_line_underline | text_decoration_line_overline);
        if(!lines || !color.alpha || !hdc || !hfont || (edges & (Options::leading | Options::trailing | Options::space))) return;
        const Options defaults{};
        const auto& d = font.options ? font.options->decoration : defaults;
        HDC dc = reinterpret_cast<HDC>(hdc);
        const int saved = push_clip(dc,clip);
        if(!saved) return;
        const auto handle = reinterpret_cast<HFONT>(hfont);
        SelectObject(dc,handle);
        const sbl::paint::DecorationMetrics metrics(dc,font,d);
        int left = int(pos.left()), right = int(pos.right());
        const int inset = d.skip & Options::edges ? metrics.thickness : 0;
        if(edges & Options::start) left += inset + int(std::lround(d.trim_start));
        if(edges & Options::end) right -= inset + int(std::lround(d.trim_end));
        RECT bounds{};
        GetClipBox(dc,&bounds);
        const int from = std::max(left,int(bounds.left)), to = std::min(right,int(bounds.right));
        std::wstring glyphs;
        if(text && !above && d.skip_ink && from < to) glyphs = to_wide(text);
        auto* layout = text_layout(handle,glyphs);
        const auto draw = [&](int offset, bool over = false) {
            sbl::paint::DecorationStroke stroke{font.decoration_style,left,int(pos.y)+offset,metrics.thickness};
            const int height = stroke.extent();
            if(over) stroke.y -= height - metrics.thickness;
            if(stroke.y >= bounds.bottom || stroke.y + height <= bounds.top) return;
            using Ink = sbl::paint::InkStrip;
            for(int x = from; x < to; ) {
                const int width = std::min(to-x,Ink::columns);
                Ink::Intersections covered{};
                const int top = std::max(stroke.y,int(pos.top()));
                const int bottom = std::min(stroke.y+height,int(pos.bottom()));
                if(bottom > top && !glyphs.empty())
                    m_ink.intersections(covered,handle,layout,glyphs,int(pos.x)-x,int(pos.y)-top,width,bottom-top);
                const auto visible = [&](float px,float py) {
                    const int index = int(std::floor(px)) - x;
                    return index >= 0 && index < width && !covered[index] && stroke.contains(px,py);
                };
                if(m_surface.bits) {
                    paint_ink(hdc,position(x,stroke.y,width,height),nullptr,[&](float px,float py) {
                        return visible(px,py) ? color : web_color::transparent;
                    });
                } else {
                    for(int y = std::max(stroke.y,int(bounds.top)); y < std::min(stroke.y+height,int(bounds.bottom)); ++y)
                        for(int ix = x; ix < x + width; ++ix) if(visible(ix+.5f,y+.5f)) SetPixelV(dc,ix,y,to_colorref(color));
                }
                x += width;
            }
        };
        if(lines & text_decoration_line_underline) draw(metrics.underline);
        if(lines & text_decoration_line_overline) draw(metrics.overline,true);
        if(lines & text_decoration_line_line_through) draw(metrics.strike);
        RestoreDC(dc,saved);
    }

    struct TextFade {
        float left, right, fade_left, fade_right;
        unsigned alpha(double x) const {
            double factor = 1;
            if(fade_left > 0) factor = std::min(factor,(x-left)/fade_left);
            if(fade_right > 0) factor = std::min(factor,(right-x)/fade_right);
            return static_cast<unsigned>(std::lround(std::max(0.,factor)*255));
        }
    };
    void draw_text(litehtml::uint_ptr hdc, const char* text, litehtml::uint_ptr hfont, litehtml::web_color color,
                   const litehtml::position& pos, const litehtml::clipping* clip) override
    {
        paint_text(hdc,text,hfont,color,pos,clip,nullptr);
    }
    void paint_text(litehtml::uint_ptr hdc, const char* text, litehtml::uint_ptr hfont, litehtml::web_color color,
                    const litehtml::position& pos, const litehtml::clipping* clip, const TextFade* fade)
    {
        HDC dc = reinterpret_cast<HDC>(hdc);
        if(m_clip_output) {
            if(!hfont) return;
            color = litehtml::web_color::white;
        }
        if(!dc || !text || !*text || color.alpha == 0)
        {
            return;
        }
        // Selection backgrounds, decorations and advances are handled by
        // litehtml separately. A plain space has no glyph ink to rasterize.
        if(text[0] == ' ' && !text[1]) return;
        if(outside_strip(pos, std::max(4.f, pos.height.value() * 2))) return;
        const std::wstring wide = to_wide(text);
        if(wide.empty()) return;
        // The strip already owns a saved DC. Ordinary words can share its
        // text state until the final RestoreDC, even across nested clips
        // (which save and restore their own state).
        const bool direct = m_surface.bits && hfont && !clip && m_effects.empty() && color.alpha == 255;
        const int saved = direct ? 0 : push_clip(dc, clip);
        if(!direct && !saved) return;
        if((m_isolated_depth || m_clip_output || (m_surface.bits && color.alpha < 255)) && hfont) {
            // GDI text does not provide a portable alpha channel. Recover
            // coverage from the same glyph layout drawn into a bounded tile.
            using Ink = sbl::paint::InkStrip;
            const auto handle = reinterpret_cast<HFONT>(hfont);
            auto* layout = text_layout(handle,wide);
            RECT bounds{};
            if(GetClipBox(dc,&bounds) > NULLREGION) {
                const int pad = std::clamp(int(pos.height)/2,2,128);
                const int right = std::min(int(bounds.right),int(pos.right())+pad);
                const int bottom = std::min(int(bounds.bottom),int(pos.bottom())+pad);
                for(int y=std::max(int(bounds.top),int(pos.y)-pad); y<bottom; y+=Ink::rows) {
                    const int h = std::min(Ink::rows,bottom-y);
                    for(int x=std::max(int(bounds.left),int(pos.x)-pad); x<right; x+=Ink::columns) {
                        const int w = std::min(Ink::columns,right-x);
                        if(!m_ink.tile(handle,layout,wide,int(pos.x)-x,int(pos.y)-y,w,h)) continue;
                        paint_ink(hdc,{x,y,w,h},nullptr,[&](float u,float v) {
                            auto ink = color;
                            const auto coverage = m_ink.coverage(int(std::floor(u))-x,int(std::floor(v))-y);
                            const auto alpha = fade ? fade->alpha(u) : ink.alpha;
                            ink.alpha = static_cast<unsigned char>((alpha*coverage+127)/255);
                            return ink;
                        });
                    }
                }
            }
            RestoreDC(dc,saved);
            return;
        }
        if(hfont) SelectObject(dc, reinterpret_cast<HFONT>(hfont));
        if(!m_surface.bits) {
            SetBkMode(dc, TRANSPARENT);
            SetTextAlign(dc, TA_LEFT | TA_TOP);
        }
        SetTextColor(dc, to_colorref(color));
        if(auto* layout = text_layout(reinterpret_cast<HFONT>(hfont), wide))
            layout->draw(dc, wide, static_cast<int>(pos.x), static_cast<int>(pos.y));
        else TextOutW(dc, static_cast<int>(pos.x), static_cast<int>(pos.y), wide.c_str(), static_cast<int>(wide.size()));
        if(saved) RestoreDC(dc, saved);
    }

    void draw_faded_text(litehtml::uint_ptr hdc, const char* text, litehtml::uint_ptr font, litehtml::web_color color,
                         const litehtml::position& pos, const litehtml::clipping* clip, float left, float right,
                         float fade_left, float fade_right) override
    {
        if(!m_surface.bits) return draw_text(hdc, text, font, color, pos, clip);
        const TextFade fade{left,right,fade_left,fade_right};
        if(m_clip_output) return paint_text(hdc,text,font,color,pos,clip,&fade);
        // Use the same bounded strip snapshots and retry logic as layer opacity.
        // Blend against the actual backdrop, including images and gradients.
        push_opacity(hdc, 1.f);
        draw_text(hdc, text, font, color, pos, clip);
        const auto& before = m_effects.back().before;
        if(!before.empty()) {
            GdiFlush();
            const auto bounds = m_transforms.empty() ? pos : m_transforms.back().plane.bounds(pos);
            const int x0 = std::max(0, static_cast<int>(bounds.left()) - 1);
            const int y0 = std::max(m_surface.top, static_cast<int>(bounds.top()) - 1);
            const int x1 = std::min(m_surface.width, static_cast<int>(bounds.right()) + 1);
            const int y1 = std::min(m_surface.top + m_surface.height, static_cast<int>(bounds.bottom()) + 1);
            for(int y = y0; y < y1; ++y) for(int x = x0; x < x1; ++x) {
                double u = x + .5, v = y + .5;
                if(!m_transforms.empty() && !m_transforms.back().inverse.map(u, v)) continue;
                const auto a = fade.alpha(u);
                if(a == 255) continue;
                auto* pixel = m_surface.row(y) + 4 * x;
                const auto* old = before.data() + (pixel - m_surface.bits);
                for(int c = 0; c < 4; ++c)
                    pixel[c] = static_cast<unsigned char>((pixel[c] * a + old[c] * (255 - a) + 127) / 255);
            }
        }
        m_effects.pop_back();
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
            if(outside_strip(box)) return;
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
    std::vector<std::string> take_style_requests() { return std::exchange(m_style_requests, {}); }
    const sbl::Stylesheet* loaded_stylesheet(std::string& url) const
    {
        if(!m_data) return nullptr;
        url = m_data->resource_key(url);
        const auto it = m_data->styles.find(url);
        return it == m_data->styles.end() ? nullptr : &it->second;
    }

    // A matched style or a new DOM node can introduce images after HTML discovery.
    // Only the browser submits requests, after litehtml has finished running.
    using ImageUpdate = sbl::Reader::ImageUpdate;

    litehtml::uint_ptr load_image(const std::string& src, const std::string& base, bool) override
    {
        // A mask, border image, SVG paint or image() fallback can change the
        // computed style itself. Keep its normal missing-image behavior.
        return image_source(src, base, ImageUpdate::Rebuild);
    }

    litehtml::uint_ptr load_deferred_image(const std::string& src, const std::string& base, bool redraw) override
    {
        return image_source(src, base, redraw ? ImageUpdate::Paint : ImageUpdate::Layout);
    }

    ImageUpdate image_ready(const std::string& key)
    {
        const auto it = m_pending_images.find(key);
        if(!m_data || it == m_pending_images.end()) return ImageUpdate::None;
        const auto found = m_data->images.find(key);
        if(found == m_data->images.end() || found->second.pixels.empty()) return ImageUpdate::None;
        const auto pending = it->second;
        if(pending.handle) m_sources[pending.handle - 1] = &found->second;
        m_pending_images.erase(it);
        return pending.update;
    }

    litehtml::uint_ptr image_source(const std::string& src, const std::string& base, ImageUpdate update)
    {
        if(!m_data || src.empty()) return 0;
        auto key = m_data->resource_key(src, sheet_base(base));
        if(key.empty()) return 0;
        const auto found = m_data->images.find(key);
        if(found == m_data->images.end() || found->second.pixels.empty())
        {
            if(found == m_data->images.end() && !m_pending_images.contains(key))
            {
                if(m_requests.size() >= m_data->resource_slots || m_data->pixel_bytes >= sbl::image_budget) return 0;
                m_requests.push_back(key);
            }
            auto& pending = m_pending_images[key];
            pending.update = std::max(pending.update, update);
            if(update == ImageUpdate::Rebuild) return 0;
            if(!pending.handle)
            {
                m_sources.push_back(nullptr);
                pending.handle = m_sources.size();
            }
            return pending.handle;
        }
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

    litehtml::uint_ptr svg_load(const char* markup) override
    {
        if(!markup || !m_data) return 0;
        const std::string_view source(markup);
        constexpr std::string_view marker = "data-vector=\"";
        const auto pos = source.find(marker);
        if(pos == source.npos) return 0;
        auto key = source.substr(pos + marker.size());
        key = key.substr(0,key.find('"'));
        if(!key.starts_with("sbl-svg:") || key.size() > 32) return 0;
        return load_image(std::string(key), {}, false);
    }

    litehtml::uint_ptr svg_prepare(litehtml::uint_ptr id, const litehtml::html_tag& element) override
    {
        const auto* original = raster_for(id);
        if(!original || !original->inline_svg) return id;
        auto found = m_svg_paints.find(&element);
        if(found != m_svg_paints.end()) {
            m_svg_bytes -= found->second.raster.pixels.size();
            found->second.raster = {};
        }
        const auto free = sbl::image_budget - std::min(sbl::image_budget,m_data->pixel_bytes);
        const auto limit = std::min<std::size_t>(free,1u << 20);
        if(m_svg_bytes >= limit) return id;
        auto styled = sbl::paint_inline_svg(*original,element,limit - m_svg_bytes,
            [&](litehtml::uint_ptr image) { return raster_for(image); });
        if(styled.pixels.empty()) return id;
        if(found == m_svg_paints.end()) {
            found = m_svg_paints.try_emplace(&element).first;
            m_sources.push_back(&found->second.raster);
            found->second.id = m_sources.size();
        }
        m_svg_bytes += styled.pixels.size();
        found->second.raster = std::move(styled);
        return found->second.id;
    }

    litehtml::size svg_size(litehtml::uint_ptr id) override
    {
        litehtml::size size;
        get_image_size(id,size);
        return size;
    }

    void svg_draw(litehtml::uint_ptr hdc, litehtml::uint_ptr id, const litehtml::position& pos,
                  const litehtml::web_color&, const litehtml::svg_paint&, const litehtml::clipping* clip) override
    {
        litehtml::background_layer layer;
        layer.border_box = layer.clip_box = layer.origin_box = pos;
        layer.repeat = litehtml::background_repeat_no_repeat;
        draw_image(hdc,layer,id,clip);
    }

    void svg_draw_layer(litehtml::uint_ptr dc, litehtml::uint_ptr id, const litehtml::background_layer& layer,
                        const litehtml::web_color&, const litehtml::svg_paint&, const litehtml::clipping* clip) override
    {
        draw_image(dc, layer, id, clip);
    }

    litehtml::image_metadata get_image_metadata(litehtml::uint_ptr id) override
    {
        if (const auto* raster = raster_for(id))
            return {raster->orientation, raster->resolution, raster->vector};
        return {};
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
        if(area.width.value() <= 0.0f || area.height.value() <= 0.0f || outside_strip(area))
        {
            return;
        }
        const auto& origin = layer.origin_box;
        if(!(origin.width.value() > 0) || !(origin.height.value() > 0)) return;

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

        const int saved = push_clip(dc, clip);
        if(m_surface.bits && m_surface.width > 0 && m_surface.height > 0)
        {
            if(!saved && !m_transforms.empty()) return;
            composite(dc, *raster, layer, bound_l, bound_t, bound_r, bound_b);
        } else
        {
            draw_raster_gdi(dc, *raster, x0, y0, width, height, bound_l, bound_t, bound_r, bound_b);
        }
        RestoreDC(dc, saved);
    }

    using Layer = litehtml::background_layer;
    int strip_rows(int width, int budget) const
    {
        if(m_effect_depth) budget = std::min(budget/(1+m_effect_depth),kEffectBytes/m_effect_depth);
        return std::max(1,budget/(4*width));
    }

    // On the opaque DIB, interpolating between before/after snapshots applies
    // group opacity once, including where descendants overlap each other.
    void push_opacity(litehtml::uint_ptr, float opacity) override
    {
        if(!m_surface.bits) return;
        auto& effect = m_effects.emplace_back();
        effect.alpha = static_cast<unsigned>(std::lround(std::clamp(opacity,0.f,1.f)*255));
    }

    // litehtml opens layers before it culls offscreen draws. Capture each
    // outstanding ancestor just before the first draw that reaches this strip.
    void capture_opacity()
    {
        const int depth = static_cast<int>(std::min<std::size_t>(m_effects.size(),kEffectDepth));
        if(!depth || !m_effects[depth-1].before.empty()) return;
        m_effect_depth = std::max(m_effect_depth,depth);
        const int bytes = m_surface.width*m_surface.height*4;
        if(bytes > m_snapshot_budget/depth) return; // retry with a smaller DIB and room for all snapshots
        GdiFlush();
        for(int i=0; i<depth; ++i) {
            auto& effect = m_effects[i];
            if(!effect.before.empty()) continue;
            effect.before.assign(m_surface.bits,m_surface.bits+bytes);
            if(effect.filters) {
                // Keep the group's premultiplied source on the same strip.
                // GDI fills write 0 into the high byte, so store inverse alpha.
                ++m_isolated_depth;
                std::fill_n(reinterpret_cast<RGBQUAD*>(m_surface.bits),bytes/4,RGBQUAD{0,0,0,255});
            }
        }
        m_peak_bytes = std::max(m_peak_bytes,m_transition_bytes+m_strip_bytes+depth*bytes);
    }
    void pop_opacity(litehtml::uint_ptr) override
    {
        if(m_effects.empty()) return;
        const auto& effect = m_effects.back();
        if(!effect.before.empty()) {
            GdiFlush();
            const auto a = effect.alpha;
            const int stride = m_surface.width * 4;
            for(int y=0; y<m_surface.height; ++y) {
                auto* dest = m_surface.bits + y*stride;
                const auto* old = effect.before.data() + y*stride;
                if(!std::memcmp(dest,old,stride)) continue;
                for(int i=0; i<stride; ++i)
                    dest[i] = static_cast<unsigned char>((dest[i]*a + old[i]*(255-a)+127)/255);
            }
        }
        m_effects.pop_back();
    }

    void paint_backdrop(litehtml::uint_ptr hdc, const litehtml::color_filters& filters,
                        const litehtml::position& box, const litehtml::border_radiuses& radius,
                        const litehtml::clipping* clip) override
    {
        // Color functions have zero sampling radius. Each dirty strip has all
        // the backdrop it needs, including under a fixed or sticky overlay.
        visit_pixels(hdc,box,clip,[&](unsigned char* dest, float x, float y) {
            const auto& before = m_effects.back().before;
            if(before.empty() || sbl::paint::distance(box,radius,x,y) > 0) return;
            constexpr unsigned char transparent[]{0,0,0,255};
            std::copy_n(before.data()+(dest-m_surface.bits),4,dest);
            litehtml::composite_filtered(dest,transparent,filters);
        });
    }
    void push_filter(litehtml::uint_ptr hdc, const litehtml::color_filters& filters) override
    {
        if(!m_surface.bits) return;
        push_opacity(hdc,1.f);
        m_effects.back().filters = &filters;
    }
    void push_blend(litehtml::uint_ptr hdc, litehtml::mix_blend_mode mode) override
    {
        if(!m_surface.bits) return;
        static const litehtml::color_filters identity;
        push_filter(hdc,identity);
        m_effects.back().blend = mode;
    }
    void pop_blend(litehtml::uint_ptr hdc) override { pop_filter(hdc); }
    void pop_filter(litehtml::uint_ptr) override
    {
        if(m_effects.empty()) return;
        const auto& effect = m_effects.back();
        if(!effect.before.empty()) {
            GdiFlush();
            --m_isolated_depth;
            if(effect.filters->empty()) {
                for(std::size_t i=0; i<effect.before.size(); i+=4)
                    litehtml::composite_blended(m_surface.bits+i,effect.before.data()+i,effect.blend);
            } else {
                for(std::size_t i=0; i<effect.before.size(); i+=4)
                    litehtml::composite_filtered(m_surface.bits+i,effect.before.data()+i,*effect.filters);
            }
        }
        m_effects.pop_back();
    }

    void push_mask(litehtml::uint_ptr hdc, const std::vector<litehtml::mask_layer>& layers) override
    {
        if(!m_surface.bits) return;
        push_opacity(hdc,1.f);
        auto& masks=m_effects.back().masks;
        masks.reserve(layers.size());
        for(const auto& layer:layers) {
            const auto& source=layer.border ? layer.border->source : layer.source;
            const auto* raster=source.type==litehtml::image::type_url && source.image_id ? raster_for(*source.image_id) : nullptr;
            masks.emplace_back(layer,raster);
        }
    }
    void pop_mask(litehtml::uint_ptr) override
    {
        if(m_effects.empty()) return;
        const auto& effect=m_effects.back();
        if(!effect.before.empty()) {
            GdiFlush();
            for(int y=m_surface.top; y<m_surface.top+m_surface.height; ++y) {
                auto* row=m_surface.row(y);
                // A small masked icon may touch just a few rows of a wide
                // strip. Unchanged rows have identical output for any mask.
                if(!std::memcmp(row,effect.before.data()+(row-m_surface.bits),m_surface.width*4)) continue;
                for(int x=0; x<m_surface.width; ++x) {
                    auto* dest=row+4*x;
                    const auto* old=effect.before.data()+(dest-m_surface.bits);
                    if(!std::memcmp(dest,old,4)) continue;
                    double u=x+.5, v=y+.5;
                    float alpha=0;
                    if(m_transforms.empty() || m_transforms.back().inverse.map(u,v)) {
                        for(size_t i=effect.masks.size(); i>0; --i)
                            alpha=effect.masks[i-1].combine(float(u),float(v),alpha,i==effect.masks.size());
                    }
                    const auto a=static_cast<unsigned>(std::lround(std::clamp(alpha,0.f,1.f)*255));
                    for(int c=0; c<4; ++c)
                        dest[c]=static_cast<unsigned char>((dest[c]*a+old[c]*(255-a)+127)/255);
                }
            }
        }
        m_effects.pop_back();
    }

    litehtml::shapes::Image shape_image(const std::string& url, const std::string& base) override
    {
        const auto* image = raster_for(load_image(url,base,false));
        if(!image || image->cross_origin || !image->width || !image->height ||
           image->width > image->pixels.size()/4/image->height) return {};
        return {image->pixels.data(),image->width,image->height};
    }

    int push_path(litehtml::uint_ptr hdc, const litehtml::shapes::Curve& curve,
                  litehtml::shapes::Point origin, bool evenodd) override
    {
        const auto dc = reinterpret_cast<HDC>(hdc);
        if(!dc) return 0;
        // GDI clip regions use device coordinates even when the drawing DC
        // has a world transform, a viewport offset, or both.
        POINT viewport{};
        GetViewportOrgEx(dc,&viewport);
        std::vector<POINT> points;
        std::vector<int> counts;
        points.reserve(curve.points.size());
        size_t start = 0;
        const auto coord = [](double v) { return LONG(std::lround(std::clamp(v,-16777215.,16777215.))); };
        for(size_t i=0; i<=curve.starts.size(); ++i) {
            const size_t end = i == curve.starts.size() ? curve.points.size() : curve.starts[i];
            const size_t before = points.size();
            for(; start<end; ++start) {
                auto p = curve.points[start].point+origin;
                if(!m_transforms.empty() && !m_transforms.back().plane.map(p.x,p.y)) continue;
                points.push_back({coord(p.x+viewport.x),coord(p.y+viewport.y)});
            }
            if(points.size()-before >= 3) counts.push_back(int(points.size()-before));
            else points.resize(before);
        }
        HRGN region = counts.empty() ? nullptr : CreatePolyPolygonRgn(points.data(),counts.data(),int(counts.size()),
                                                                      evenodd ? ALTERNATE : WINDING);
        const int saved = SaveDC(dc);
        if(saved && (!region || ExtSelectClipRgn(dc,region,RGN_AND) == ERROR)) IntersectClipRect(dc,0,0,0,0);
        if(region) DeleteObject(region);
        return saved;
    }
    void pop_path(litehtml::uint_ptr hdc, int saved) override { RestoreDC(reinterpret_cast<HDC>(hdc),saved); }

    bool push_transform(litehtml::uint_ptr hdc, const litehtml::projection& plane,
                        const litehtml::projection& inverse, const litehtml::clipping* clip) override
    {
        HDC dc = reinterpret_cast<HDC>(hdc);
        if(!dc) return false;
        const int saved = push_clip(dc, clip);
        if(!saved) return false;
        // GDI's affine world transform covers text, strokes and native controls.
        // For a perspective plane take the tangent at the element center. The
        // DIB paths below always sample the full projective mapping.
        const auto& a = plane.m;
        const double x = plane.center_x, y = plane.center_y;
        const double w = a[6]*x + a[7]*y + a[8];
        double px = x, py = y;
        if(!plane.map(px,py)) { RestoreDC(dc,saved); return false; }
        const double xx = (a[0]-px*a[6])/w, xy = (a[1]-px*a[7])/w;
        const double yx = (a[3]-py*a[6])/w, yy = (a[4]-py*a[7])/w;
        const XFORM transform{float(xx),float(yx),float(xy),float(yy),float(px-xx*x-xy*y),float(py-yx*x-yy*y)};
        if(!SetGraphicsMode(dc,GM_ADVANCED) || !SetWorldTransform(dc,&transform)) {
            RestoreDC(dc,saved);
            return false;
        }
        m_transforms.push_back({plane,inverse,saved});
        return true;
    }
    void pop_transform(litehtml::uint_ptr hdc) override
    {
        RestoreDC(reinterpret_cast<HDC>(hdc),m_transforms.back().saved);
        m_transforms.pop_back();
    }

    template<class Paint>
    void transformed_pixels(HDC dc, const litehtml::position& area, Paint paint)
    {
        const auto& transform = m_transforms.back();
        const auto box = transform.plane.bounds(area);
        // The caller restores this DC after painting. Retain the viewport
        // displacement and the device clip, and work in unscaled strip pixels.
        if(!ModifyWorldTransform(dc,nullptr,MWT_IDENTITY)) return;
        RECT bounds{};
        const int region = GetClipBox(dc,&bounds);
        if(region <= NULLREGION) return;
        const int left = std::max({0,int(bounds.left),int(std::floor(box.left().value()))});
        const int top = std::max({m_surface.top,int(bounds.top),int(std::floor(box.top().value()))});
        const int right = std::min({m_surface.width,int(bounds.right),int(std::ceil(box.right().value()))});
        const int bottom = std::min({m_surface.top+m_surface.height,int(bounds.bottom),int(std::ceil(box.bottom().value()))});
        clipped_spans(dc,region,left,top,right,bottom,[&](int y,int start,int end) {
            auto* dest = m_surface.row(y) + start*4;
            for(int x=start; x<end; ++x,dest+=4) {
                double u = x+0.5, v = y+0.5;
                if(!transform.inverse.map(u,v) || u < area.left().value() || u >= area.right().value() ||
                   v < area.top().value() || v >= area.bottom().value()) continue;
                paint(dest,float(u),float(v));
            }
        });
    }

    bool axis_aligned_pixels() const
    {
        // An identity transform still establishes a CSS stacking context.
        // Only its per-pixel inverse projection is redundant.
        return m_transforms.empty() || m_transforms.back().inverse.m == litehtml::projection{}.m;
    }

    template<class Visit>
    void visit_rows(litehtml::uint_ptr hdc, const litehtml::position& area, const litehtml::clipping* clip,
                    Visit visit)
    {
        HDC dc = reinterpret_cast<HDC>(hdc);
        if(!dc || !m_surface.bits || outside_strip(area)) return;
        const int saved = push_clip(dc,clip);
        if(!saved) return;
        RECT bounds{};
        const int region = GetClipBox(dc,&bounds);
        // The projected path tests pixel centers against a half-open area.
        // Preserve that convention when bypassing the identity matrix.
        const auto edge = [&](litehtml::pixel_t p) {
            return m_transforms.empty() ? int(p) : int(std::ceil(double(p.value()) - .5));
        };
        const int left = std::max({0,int(bounds.left),edge(area.left())});
        const int top = std::max({m_surface.top,int(bounds.top),edge(area.top())});
        const int right = std::min({m_surface.width,int(bounds.right),edge(area.right())});
        const int bottom = std::min({m_surface.top + m_surface.height,int(bounds.bottom),edge(area.bottom())});
        clipped_spans(dc,region,left,top,right,bottom,visit);
        RestoreDC(dc,saved);
    }

    template<class Visit>
    void visit_pixels(litehtml::uint_ptr hdc, const litehtml::position& area, const litehtml::clipping* clip,
                      Visit visit)
    {
        if(!axis_aligned_pixels()) {
            HDC dc = reinterpret_cast<HDC>(hdc);
            if(!dc || !m_surface.bits) return;
            const int saved = push_clip(dc,clip);
            if(!saved) return;
            transformed_pixels(dc,area,visit);
            RestoreDC(dc,saved);
            return;
        }
        visit_rows(hdc,area,clip,[&](int y,int start,int end) {
            auto* dest = m_surface.row(y) + start*4;
            for(int x=start; x<end; ++x,dest+=4) visit(dest,x+0.5f,y+0.5f);
        });
    }

    template<class Sample>
    void paint_pixels(litehtml::uint_ptr hdc, const litehtml::position& area, const litehtml::clipping* clip,
                      Sample sample)
    {
        visit_pixels(hdc,area,clip,[&](unsigned char* dest,float x,float y) { sbl::paint::over(dest,sample(x,y)); });
    }

    template<class Gradient>
    void gradient(litehtml::uint_ptr hdc, const Layer& layer, const Gradient& g, const litehtml::clipping* clip)
    {
        const auto& tile = layer.origin_box;
        const auto& box = layer.border_box;
        const sbl::paint::TileMapping mapping(tile,layer.tile_step);
        if(tile.width.value() <= 0 || tile.height.value() <= 0) return;
        auto area = box.intersect(layer.clip_box);
        // Limit nonrepeating axes to the tile before entering the pixel loop.
        // Round outwards and leave fractional edge coverage to mapping.wrap().
        const auto limit = [](const sbl::paint::TileAxis& axis, litehtml::pixel_t& start, litehtml::pixel_t& extent) {
            if(axis.step > 0) return;
            const auto end = std::min((start+extent).value(), float(std::ceil(axis.start+axis.length)));
            start = std::max(start.value(), float(std::floor(axis.start)));
            extent = end - start.value();
        };
        limit(mapping.x,area.x,area.width);
        limit(mapping.y,area.y,area.height);
        if(area.width.value() <= 0 || area.height.value() <= 0) return;
        const sbl::paint::BoxClip bounds(box,layer.border_radius);
        const auto& stops = g.color_points;
        const bool simple = stops.size() == 2 && !stops[0].hint && stops[0].offset == 0 && stops[1].offset == 1;
        const auto color = [&](float x, float y) {
            const float p = sbl::paint::gradient_position(g,x,y);
            if(simple && std::isfinite(p)) {
                if(p < 0) return stops[0].color;
                if(p >= 1) return stops[1].color;
                return sbl::paint::interpolate(stops[0].color,stops[1].color,p);
            }
            return sbl::paint::sample(g,p);
        };
        if(!axis_aligned_pixels()) {
            paint_pixels(hdc,area,clip,[&](float x,float y) {
                if(!bounds.contains(x,y) || !mapping.wrap(x,y)) return litehtml::web_color::transparent;
                return color(x,y);
            });
            return;
        }
        visit_rows(hdc,area,clip,[&](int y,int start,int end) {
            if(!bounds.trim(y,start,end)) return;
            const auto v = mapping.y.local(y + .5);
            if(v < 0) return;
            const float py = float(mapping.y.start + v);
            auto* dest = m_surface.row(y) + start*4;
            const bool in_tile = start + .5 >= mapping.x.start && end - .5 < mapping.x.start + mapping.x.length;
            if constexpr(std::is_same_v<Gradient,Layer::linear_gradient>) {
                if(g.start.x == g.end.x) {
                    const auto c = color(start + .5f,py);
                    if(in_tile || (mapping.x.step > 0 && mapping.x.step <= mapping.x.length))
                        sbl::paint::over_span(dest,end-start,c);
                    else for(int x=start; x<end; ++x,dest+=4)
                        if(mapping.x.local(x + .5) >= 0) sbl::paint::over(dest,c);
                    return;
                }
            }
            if(in_tile) {
                if constexpr(std::is_same_v<Gradient,Layer::radial_gradient>) {
                    // The two pixel centers must be exact reflections inside
                    // this clipped span. Blend each against its own backdrop.
                    const float twice_center = 2*g.position.x;
                    if(start + 1 < end && twice_center > 2*start && twice_center < 2*end &&
                       twice_center == std::floor(twice_center)) {
                        const int middle = static_cast<int>(twice_center);
                        auto* row = m_surface.row(y);
                        while(start + end < middle) {
                            sbl::paint::over(row + 4*start,color(start+.5f,py));
                            ++start;
                        }
                        while(start + end > middle) {
                            --end;
                            sbl::paint::over(row + 4*end,color(end+.5f,py));
                        }
                        while(start < end) {
                            const auto c = color(start+.5f,py);
                            sbl::paint::over(row + 4*start,c);
                            if(start != --end) sbl::paint::over(row + 4*end,c);
                            ++start;
                        }
                        return;
                    }
                }
                for(int x=start; x<end; ++x,dest+=4) sbl::paint::over(dest,color(x+.5f,py));
            } else for(int x=start; x<end; ++x,dest+=4) {
                const auto u = mapping.x.local(x + .5);
                if(u >= 0) sbl::paint::over(dest,color(float(mapping.x.start+u),py));
            }
        });
    }

    void draw_linear_gradient(litehtml::uint_ptr hdc, const Layer& layer,
                              const Layer::linear_gradient& g, const litehtml::clipping* clip) override
    {
        gradient(hdc,layer,g,clip);
    }
    void draw_radial_gradient(litehtml::uint_ptr hdc, const Layer& layer,
                              const Layer::radial_gradient& g, const litehtml::clipping* clip) override
    {
        gradient(hdc,layer,g,clip);
    }
    void draw_conic_gradient(litehtml::uint_ptr hdc, const Layer& layer,
                             const Layer::conic_gradient& g, const litehtml::clipping* clip) override
    {
        gradient(hdc,layer,g,clip);
    }

    void draw_box_shadow(litehtml::uint_ptr hdc, const litehtml::position& box, const litehtml::border_radiuses& radius,
                         const litehtml::shadow_paint& shadow, const litehtml::clipping* clip) override
    {
        const float spread = shadow.spread.value()*(shadow.inset ? -1.f : 1.f);
        const float blur = shadow.blur.value();
        auto area = box;
        if(!shadow.inset) {
            const litehtml::pixel_t pad(std::max(0.f,spread+blur));
            area.x += shadow.x-pad; area.y += shadow.y-pad;
            area.width += pad+pad; area.height += pad+pad;
        }
        const sbl::paint::BoxClip bounds(box,radius);
        const auto sample = [&](float x,float y) {
            const float d = sbl::paint::distance(box,radius,x-shadow.x.value(),y-shadow.y.value(),spread);
            float a = blur > 0 ? std::clamp(0.5f-d/(2*blur),0.f,1.f) : (d<=0 ? 1.f : 0.f);
            a = a*a*(3-2*a);
            auto color = shadow.color;
            color.alpha = static_cast<unsigned char>(std::lround(color.alpha*(shadow.inset ? 1-a : a)));
            return color;
        };
        if(!axis_aligned_pixels()) {
            paint_pixels(hdc,area,clip,[&](float x,float y) {
                return bounds.contains(x,y) == shadow.inset ? sample(x,y) : litehtml::web_color::transparent;
            });
            return;
        }
        // Across the inset's straight center the horizontal distance is
        // below both the blur cutoff and the corner threshold. A row there
        // is either transparent or has the same coverage at every pixel.
        const float margin = std::max({0.f,blur-spread,radius.top_left_x.value(),radius.top_right_x.value(),
                                       radius.bottom_left_x.value(),radius.bottom_right_x.value()}) + 1;
        const float left = box.left().value()+shadow.x.value()+margin;
        const float right = box.right().value()+shadow.x.value()-margin;
        visit_rows(hdc,area,clip,[&](int y,int start,int end) {
            const auto edge = [&](int from,int to) {
                auto* dest = m_surface.row(y)+from*4;
                for(int x=from; x<to; ++x,dest+=4) sbl::paint::over(dest,sample(x+.5f,y+.5f));
            };
            int first = start, last = end;
            const bool inside = bounds.trim(y,first,last);
            if(!shadow.inset) {
                if(inside) { edge(start,first); edge(last,end); }
                else edge(start,end);
            } else if(inside) {
                const int a = int(std::ceil(std::clamp(left,float(first),float(last))));
                const int b = int(std::floor(std::clamp(right,float(first),float(last))));
                if(a >= b) return edge(first,last);
                edge(first,a);
                sbl::paint::over_span(m_surface.row(y)+a*4,b-a,sample(a+.5f,y+.5f));
                edge(b,last);
            }
        });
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
        if(box.width.value() <= 0.0f || box.height.value() <= 0.0f || outside_strip(box))
        {
            return;
        }
        if(m_surface.bits && (!m_transforms.empty() || color.alpha != 255 || layer.border_radius.top_left_x.value() > 0 ||
            layer.border_radius.top_right_x.value() > 0 || layer.border_radius.bottom_left_x.value() > 0 ||
            layer.border_radius.bottom_right_x.value() > 0)) {
            const sbl::paint::BoxClip bounds(layer.border_box,layer.border_radius);
            if(axis_aligned_pixels()) {
                visit_rows(hdc,box,clip,[&](int y,int start,int end) {
                    if(bounds.trim(y,start,end)) sbl::paint::over_span(m_surface.row(y)+start*4,end-start,color);
                });
                return;
            }
            paint_pixels(hdc,box,clip,[&](float x,float y) {
                return bounds.contains(x,y) ? color : litehtml::web_color::transparent;
            });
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
        if(dc && m_surface.bits && borders.decoration && borders.decoration->image) {
            const auto& value = *borders.decoration->image;
            const auto* raster = value.source.image_id ? raster_for(*value.source.image_id) : nullptr;
            const litehtml::margins widths{borders.left.width,borders.right.width,borders.top.width,borders.bottom.width};
            const sbl::paint::BorderImagePaint image(value,widths,draw_pos,raster);
            if(image) {
                paint_pixels(hdc,image.area,clip,[&](float x,float y) { return image(x,y); });
                return;
            }
        }
        if(!dc || !borders.is_visible() || outside_strip(draw_pos))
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
        const auto& radius = borders.radius;
        const bool rounded = radius.top_left_x.value() || radius.top_right_x.value() ||
                             radius.bottom_left_x.value() || radius.bottom_right_x.value();
        if(m_surface.bits && (borders.decoration || rounded || !m_transforms.empty() ||
            borders.top.color.alpha < 255 || borders.right.color.alpha < 255 ||
            borders.bottom.color.alpha < 255 || borders.left.color.alpha < 255)) {
            const sbl::paint::BorderPaint border(borders,draw_pos);
            auto area = draw_pos;
            if(!rounded && m_transforms.empty()) {
                // A single straight edge can be much smaller than its content
                // box. Keep the original box for dashes and color sampling.
                const auto narrow = [](litehtml::pixel_t& start, litehtml::pixel_t& extent,
                                       const litehtml::border& first, const litehtml::border& last) {
                    const auto end = start + extent;
                    if(!first.width.value()) {
                        start = std::max(start.value(), std::floor((end-last.width).value()));
                        extent = end - start;
                    } else if(!last.width.value()) {
                        extent = std::min(end.value(), std::ceil((start+first.width).value())) - start.value();
                    }
                };
                if(!borders.left.width.value() && !borders.right.width.value())
                    narrow(area.y,area.height,borders.top,borders.bottom);
                else if(!borders.top.width.value() && !borders.bottom.width.value())
                    narrow(area.x,area.width,borders.left,borders.right);
            }
            if(axis_aligned_pixels() && border.hole().width.value() > 0 && border.hole().height.value() > 0) {
                const sbl::paint::BoxClip hole(border.hole(),border.hole_radius());
                visit_rows(hdc,area,clip,[&](int y,int start,int end) {
                    const auto edge = [&](int from,int to) {
                        auto* dest = m_surface.row(y)+from*4;
                        for(int x=from; x<to; ++x,dest+=4) sbl::paint::over(dest,border(x+.5f,y+.5f));
                    };
                    int left = start, right = end;
                    if(hole.trim(y,left,right)) { edge(start,left); edge(right,end); }
                    else edge(start,end);
                });
            } else paint_pixels(hdc,area,clip,[&](float x,float y) { return border(x,y); });
            return;
        }
        const int saved = push_clip(dc, clip);
        const auto side = [&](const litehtml::border& border, bool horizontal, bool end) {
            if(border.width.value() <= 0.0f || border.style == litehtml::border_style_none ||
               border.style == litehtml::border_style_hidden || border.color.alpha == 0)
            {
                return;
            }
            const int width = std::min(horizontal ? y2 - y1 : x2 - x1,
                                       std::max(1, static_cast<int>(std::lround(border.width.value()))));
            const int x = horizontal || !end ? x1 : x2 - width;
            const int y = !horizontal || !end ? y1 : y2 - width;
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
            // Wide GDI pens have round caps extending past the box and can
            // shift even-width bottom/right edges inward by one pixel.
            if(style == PS_SOLID)
            {
                RECT stripe{x, y, horizontal ? x2 : x + width, horizontal ? y + width : y2};
                SetDCBrushColor(dc, to_colorref(border.color));
                FillRect(dc, &stripe, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
                return;
            }
            HPEN pen = CreatePen(style, width, to_colorref(border.color));
            if(!pen)
            {
                return;
            }
            HGDIOBJ old = SelectObject(dc, pen);
            MoveToEx(dc, x, y, nullptr);
            LineTo(dc, horizontal ? x2 : x, horizontal ? y : y2);
            SelectObject(dc, old);
            DeleteObject(pen);
        };
        side(borders.top, true, false);
        side(borders.bottom, true, true);
        side(borders.left, false, false);
        side(borders.right, false, true);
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
        if(const auto* video=dynamic_cast<const VideoControl*>(el.get())) {
            if(!video->can_be_focused()) return true;
            sbl::Action action;
            video->snapshot(action);
            node_of(el,action);
            if(action.node) m_events.emplace_back(action.node,"click");
            m_action = std::move(action);
            return true;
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
            if(std::holds_alternative<litehtml::text_control_data>(data)) pending_change = action.node;
            else m_events.emplace_back(action.node, "change");
        }
        m_action = std::move(action);
    }

    void on_focus_change(const litehtml::element::ptr&, const char*, litehtml::control_type,
                         const litehtml::control_data&) override
    {
        if(pending_change) m_events.emplace_back(std::exchange(pending_change, 0u), "change");
    }

    std::unordered_set<unsigned> edited;
    unsigned pending_change = 0;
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

    // litehtml passes our base string to every nested import and image, with no end-of-import callback.
    // A per-application index keeps sibling cascades independent and preserves redirected bases.
    void import_css(std::string& text, const std::string& url, std::string& baseurl) override
    {
        text.clear();
        if(const auto* source = import_css_source(text, url, baseurl)) text = *source;
    }

    // PageData owns all CSS through this synchronous layout pass. A cache
    // insertion cannot invalidate references to existing unordered_map nodes.
    const std::string* import_css_source(std::string&, const std::string& url, std::string& baseurl) override
    {
        if(!m_data || url.empty()) return nullptr;
        const auto parent = sheet_id(baseurl);
        auto key = m_data->resource_key(url, parent ? *m_sheets[parent-1].base : baseurl);
        if(key.empty() || key.starts_with("sbl-svg:")) return nullptr;
        unsigned depth = 0;
        for(auto id = parent; id; id = m_sheets[id-1].parent)
        {
            const auto& ancestor = m_sheets[id-1];
            if(++depth >= 16 || key == *ancestor.key || key == *ancestor.base) return nullptr;
        }
        const auto found = m_data->styles.find(key);
        if(found == m_data->styles.end())
        {
            if(m_style_requests.size() < m_data->resource_slots && m_requested_styles.insert(key).second)
                m_style_requests.push_back(std::move(key));
            return nullptr;
        }
        const auto& sheet = found->second;
        if(sheet.text.empty() || m_sheets.size() >= 256 || sheet.text.size() > (12u << 20) - m_css_bytes) return nullptr;
        const auto& base = sheet.final_url.empty() ? found->first : sheet.final_url;
        if(!sheet.final_url.empty())
            for(auto id = parent; id; id = m_sheets[id-1].parent)
                if(base == *m_sheets[id-1].base) return nullptr;
        m_sheets.push_back({&found->first, &base, parent});
        m_css_bytes += sheet.text.size();
        baseurl = "sbl-css:" + std::to_string(m_sheets.size());
        return &sheet.text;
    }

    void get_viewport(litehtml::position& viewport) const override
    {
        viewport = m_viewport;
    }

    litehtml::element::ptr create_element(const char* tag, const litehtml::string_map& attrs,
                                          const std::shared_ptr<litehtml::document>& doc) override
    {
        if(m_data && !std::strcmp(tag, "video")) return std::make_shared<VideoControl>(doc);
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
        media.type          = printing ? litehtml::media_type_print : litehtml::media_type_screen;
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
    std::size_t sheet_id(const std::string& base) const
    {
        constexpr std::string_view prefix = "sbl-css:";
        if(!base.starts_with(prefix)) return 0;
        std::size_t id = 0;
        const auto end = base.data() + base.size();
        const auto parsed = std::from_chars(base.data() + prefix.size(), end, id);
        return parsed.ec == std::errc{} && parsed.ptr == end && id <= m_sheets.size() ? id : 0;
    }

    const std::string& sheet_base(const std::string& base) const
    {
        const auto id = sheet_id(base);
        return id ? *m_sheets[id-1].base : base;
    }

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
        dest[3] = static_cast<unsigned char>((dest[3]*(255-alpha) + 127)/255);
    }

    // Premultiplied source-over of the host raster into the strip, scaled to the origin box and
    // tiled according to the layer repeat. Reads the host pixels in place: no copy is made.
    void composite(HDC dc, const sbl::Raster& raster, const Layer& layer, int bound_l, int bound_t, int bound_r, int bound_b)
    {
        const sbl::paint::TileMapping mapping(layer.origin_box,layer.tile_step);
        const double tile_w = mapping.x.length, tile_h = mapping.y.length;
        if(!m_surface.bits || !dc || tile_w <= 0 || tile_h <= 0)
        {
            return;
        }
        const std::size_t needed = static_cast<std::size_t>(raster.width) * raster.height * 4u;
        if(raster.pixels.size() < needed)
        {
            return;
        }
        double draw_w = tile_w, draw_h = tile_h;
        const auto& view = raster.view;
        double ax = view.align_x, ay = view.align_y;
        if (view.ratio > 0) {
            const auto ratio = (layer.orientation & 1) ? 1 / view.ratio : view.ratio;
            if ((draw_w / draw_h > ratio) != view.slice) draw_w = draw_h * ratio;
            else draw_h = draw_w / ratio;
            for (unsigned i = 0; i < (layer.orientation & 3); ++i) {
                std::swap(ax, ay);
                ax = 1 - ax;
            }
            if (layer.orientation & 4) ax = 1 - ax;
        }
        const sbl::paint::ImageSampler samples(raster, layer, (tile_w - draw_w) * ax, (tile_h - draw_h) * ay, draw_w, draw_h);
        if(!m_transforms.empty()) {
            const litehtml::position area(bound_l,bound_t,bound_r-bound_l,bound_b-bound_t);
            transformed_pixels(dc,area,[&](unsigned char* dest,float x,float y) {
                if(sbl::paint::distance(layer.border_box,layer.border_radius,x,y) > 0) return;
                const double u = mapping.x.local(x), v = mapping.y.local(y);
                if(u < 0 || v < 0) return;
                const auto source_y = samples.row(v);
                if(!samples.visible(source_y)) return;
                unsigned char interpolated[4];
                if(const auto* color = samples.read(u,source_y,interpolated)) blend(dest,color);
            });
            return;
        }
        int clip_l = 0;
        int clip_t = m_surface.top;
        int clip_r = m_surface.width;
        int clip_b = m_surface.top + m_surface.height;
        RECT dc_clip{};
        const int region = GetClipBox(dc, &dc_clip);
        if(region != ERROR)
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

        const auto& radius = layer.border_radius;
        const bool rounded = radius.top_left_x.value() > 0 || radius.top_right_x.value() > 0 ||
                             radius.bottom_left_x.value() > 0 || radius.bottom_right_x.value() > 0;
        clipped_spans(dc,region,clip_l,clip_t,clip_r,clip_b,[&](int y,int start,int end)
        {
            const double local_y = mapping.y.local(y + .5);
            if(local_y < 0) return;
            const auto source_y = samples.row(local_y);
            if (!samples.visible(source_y)) return;
            unsigned char* dest_row = m_surface.row(y);
            for(int x = start; x < end; ++x)
            {
                if(rounded && sbl::paint::distance(layer.border_box,radius,x+0.5f,y+0.5f) > 0) continue;
                const double local_x = mapping.x.local(x + .5);
                if(local_x < 0) continue;
                unsigned char interpolated[4];
                if (const auto* color = samples.read(local_x, source_y, interpolated))
                    blend(dest_row + static_cast<std::size_t>(x) * 4u, color);
            }
        });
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
    int push_clip(HDC dc, const litehtml::clipping* clip)
    {
        const int saved = SaveDC(dc);
        if(!saved) { capture_opacity(); return 0; }
        for(auto node = clip; node; node = node->parent()) {
            const litehtml::position& box = node->pos();
            if(!node->clips_x() || !node->clips_y()) {
                // Keep the current strip and all ancestor clips on the visible axis.
                RECT bounds{};
                if(GetClipBox(dc, &bounds) <= NULLREGION) break;
                if(node->clips_x()) {
                    bounds.left = static_cast<int>(box.x);
                    bounds.right = static_cast<int>(box.right());
                }
                if(node->clips_y()) {
                    bounds.top = static_cast<int>(box.y);
                    bounds.bottom = static_cast<int>(box.bottom());
                }
                if(IntersectClipRect(dc, bounds.left, bounds.top, bounds.right, bounds.bottom) == NULLREGION) break;
                continue;
            }
            const float               rx  = node->radius().top_left_x.value();
            const float               ry  = node->radius().top_left_y.value();
            const int                 x1  = static_cast<int>(box.x);
            const int                 y1  = static_cast<int>(box.y);
            const int                 x2  = static_cast<int>(box.right());
            const int                 y2  = static_cast<int>(box.bottom());
            if(x2 <= x1 || y2 <= y1)
            {
                IntersectClipRect(dc, 0, 0, 0, 0);
                break;
            }
            if(IntersectClipRect(dc,x1,y1,x2,y2) == NULLREGION) break;
            if(rx > 0 && ry > 0) {
                // GDI regions use device coordinates even when the viewport is translated.
                if(auto part = CreateRoundRectRgn(x1,y1,x2,y2,static_cast<int>(rx*2),static_cast<int>(ry*2))) {
                    if(m_surface.top) OffsetRgn(part,0,-m_surface.top);
                    ExtSelectClipRgn(dc,part,RGN_AND);
                    DeleteObject(part);
                }
            }
        }
        if(!m_effects.empty()) {
            RECT bounds{};
            if(GetClipBox(dc,&bounds) != NULLREGION) capture_opacity();
        }
        return saved;
    }

    HDC                m_measure = nullptr;
    sbl::paint::InkStrip m_ink;
    std::unordered_map<HFONT, std::unique_ptr<sbl::FontLayout>> m_font_layouts;
    sbl::LocalFonts m_local_fonts;
    std::vector<sbl::PaletteValues> m_palettes;
    std::vector<sbl::FontFeatureValues> m_feature_values;
    litehtml::position m_viewport;
    int                m_font_px = 16;
    std::string        m_link;
    const wchar_t*     m_cursor = IDC_ARROW;
    const sbl::PageData*     m_data = nullptr;
    // PageData outlives the document. Inserting more images preserves element addresses.
    std::vector<const sbl::Raster*> m_sources;
    struct PendingImage { std::size_t handle = 0; ImageUpdate update = ImageUpdate::None; };
    std::unordered_map<std::string, PendingImage> m_pending_images;
    struct SvgPaintEntry { sbl::Raster raster; litehtml::uint_ptr id = 0; };
    std::unordered_map<const litehtml::html_tag*, SvgPaintEntry> m_svg_paints;
    std::size_t m_svg_bytes = 0;
    std::vector<std::string> m_requests, m_style_requests;
    std::unordered_set<std::string> m_requested_styles;
    struct Sheet { const std::string *key, *base; std::size_t parent; };
    std::vector<Sheet> m_sheets;
    std::size_t m_css_bytes = 0;
    Surface                  m_surface;
    struct Transform { litehtml::projection plane, inverse; int saved; };
    std::vector<Transform> m_transforms;
    struct Effect {
        std::vector<unsigned char> before;
        std::vector<sbl::paint::MaskLayer> masks;
        const litehtml::color_filters* filters = nullptr;
        litehtml::mix_blend_mode blend = litehtml::mix_blend_mode_normal;
        unsigned alpha = 0;
    };
    std::vector<Effect> m_effects;
    int m_effect_depth = 0, m_isolated_depth = 0;
    unsigned char* m_clip_output = nullptr;
    int m_strip_bytes = 0, m_snapshot_budget = 0, m_peak_bytes = 0, m_transition_bytes = 0;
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
    if(ref.starts_with("sbl-svg:")) return images.contains(ref) ? ref : std::string{};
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
    std::unordered_map<unsigned, std::weak_ptr<litehtml::html_tag>> animation_targets;
    std::unordered_map<unsigned, std::weak_ptr<litehtml::element>> observed_nodes;
    litehtml::pixel_t press_x = 0; // document coordinates of the last mouse-down
    litehtml::pixel_t press_y = 0;

    int         width      = 0;
    int         height     = 0;
    int         offset     = 0;
    int         font_px    = 16;
    bool        dark_mode  = false;
    bool        live       = false;
    std::string fragment;
    bool        root_scrolled = false;
    std::unordered_set<litehtml::element::ptr> scrolled_ports;
    struct SnapPair {
        litehtml::element::ptr x, y;
        bool operator==(const SnapPair&) const = default;
    };
    std::unordered_map<const litehtml::element*, SnapPair> snapped;
    bool snap_styles = false;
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

    struct ViewSnapshot {
        std::vector<unsigned char> pixels, weights;
        std::vector<TransitionRegion> regions;
        int step = 1, columns = 0;
        unsigned char weight = 255;
        int bytes() const { return static_cast<int>(pixels.size() + weights.size()); }
    } snapshot;

    void discard_transition()
    {
        snapshot = {};
        container.view_types.clear();
        container.snapshot_bytes(0);
    }

    ~Impl()
    {
        PageNames::Scope scope(names);
        scrolled_ports.clear();
        snapped.clear();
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

    bool ensure_strip(int strip_width, int strip_height, int max_rows)
    {
        if(strip_width <= 0 || strip_height <= 0)
        {
            return false;
        }
        if(strip.dc && strip.width == strip_width && strip.height >= strip_height && strip.height <= max_rows)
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
        observed_nodes.clear();
        offset      = 0;
        snapped.clear();
        snap_styles = false;
        root_scrolled = false;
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
        discard_transition();
        scrolled_ports.clear();
        snapped.clear();
        doc.reset();
        names.reset();
        live       = false;
        dark_mode  = dark;
        paper      = dark ? RGB(0x18, 0x23, 0x27) : RGB(0xFA, 0xF9, 0xF5);
        container.attach(nullptr);
        defaults(size);
        doc = litehtml::document::createFromBytes(markup, &container, litehtml::master_css,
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

    static litehtml::element::ptr find_node(const litehtml::element::ptr& el, unsigned node)
    {
        if(!el || marker(el) == node) return el;
        for(const auto& child : el->children())
            if(auto found = find_node(child, node)) return found;
        return {};
    }

    litehtml::element::ptr layout_node(unsigned node) const
    {
        const auto it = observed_nodes.find(node);
        return it == observed_nodes.end() ? find_node(doc->root(), node) : it->second.lock();
    }

    LayoutBox measure(litehtml::element::ptr el, bool fragments, PseudoBox pseudo, bool untransformed, bool metrics) const;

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

#include "scroll_restore.inc"

    bool load_page(const std::string& markup, const PageData& data, int size, bool preserve)
    {
        if(!preserve) discard_transition();
        if(!preserve || !live || !doc)
        {
            const auto& url = data.document_url.empty() ? data.base : data.document_url;
            const auto hash = url.find(L'#');
            fragment = hash == url.npos ? std::string{} : utf8(std::wstring_view(url).substr(hash + 1));
        }
        std::unordered_map<unsigned, Control> saved;
        const bool restoring = preserve && live && doc;
        const auto positions = restoring ? save_scroll() : std::vector<ScrollRecord>{};
        const auto focus = preserve && live && doc ? marker(doc->get_focused_element()) : 0;
        const bool pending_change = focus && container.pending_change == focus;
        const auto surrogate = pending_high;
        if(restoring && (focus || !container.edited.empty()))
        {
            visit_nodes(doc->root(), [&](const auto& el, unsigned id) {
                const bool edited = container.edited.contains(id);
                if(id == focus || edited)
                    saved.emplace(id, Control{el->get_control_type(), el->get_control_data(), edited});
            });
        }
        scrolled_ports.clear();
        snapped.clear();
        doc.reset();
        names.reset();
        live      = true;
        dark_mode = false;
        paper     = RGB(0xFF, 0xFF, 0xFF);
        container.attach(&data);
        defaults(size);
        constexpr auto video_style = "svg[hidden],video[hidden]{display:none}"
            "video{display:inline-block;padding:.5em 1em;background:#005951;color:white;cursor:pointer}"
            "video:hover,video:focus-visible{background:#003c36;text-decoration:underline}";
        static const std::string defaults_css = std::string(litehtml::master_css) +
            "\nmain,details{display:block}details>summary:first-of-type{display:list-item;cursor:pointer;list-style:inside disc}";
        doc = litehtml::document::createFromBytes(markup, &container, defaults_css,
                                                   markup.find("<video") == markup.npos ? "svg[hidden]{display:none}" : video_style,
                                                   litehtml::encoding::utf_8);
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
        if(!fragment.empty() && (names.contains("target") || names.contains("target-within")))
            set_fragment_target(fragment);
        restore_scroll(positions);
        initialize_scroll();
        if(refocus && focus_candidate(refocus))
        {
            doc->set_focus(refocus, true, no_redraw());
            if(pending_change) container.pending_change = focus;
            pending_high = surrogate;
        }
        clamp_offset();
        return true;
    }

    bool scroll_item(const litehtml::element::ptr& el, litehtml::pixel_t left, litehtml::pixel_t top)
    {
        if(!el) return false;
        const auto item = el->get_render_item();
        if(!item || item->skip() || !item->uses_overflow_scroll_view()) return false;
        const auto dx = item->h_scroll(left - item->get_scroll_left());
        const auto dy = item->v_scroll(top - item->get_scroll_top());
        if(!dx.value() && !dy.value()) return false;
        if(!scrolled_ports.contains(el)) scrolled_ports.insert(el);
        return true;
    }

    static double scroll_edge(const litehtml::element::ptr& el, litehtml::Interaction key, double basis)
    {
        const auto* value = litehtml::interaction_value(el.get(), key);
        if(!value || !value->is<litehtml::css_length>()) return 0;
        return el->get_document()->to_pixels(value->get<litehtml::css_length>(), el->css().get_font_metrics(),
                                             litehtml::pixel_t(static_cast<float>(basis))).value();
    }

    ScrollDestination destination(const litehtml::element::ptr& container_el, double x, double y, bool relative,
                                  const litehtml::element::ptr& target = {}, int horizontal = 0, int vertical = 0,
                                  SnapPair* targets = nullptr) const
    {
        using Key = litehtml::Interaction;
        ScrollDestination result{x, y};
        if(!container_el) return result;
        const auto snap = litehtml::interaction_keyword(container_el.get(), Key::snap_type);
        const bool snapping = !snap.empty() && snap != "none";
        if(!target && !snapping) return result;
        const bool root = container_el == doc->root();
        const auto item = container_el->get_render_item();
        if(!root && (!item || !item->uses_overflow_scroll_view())) return result;
        const bool rtl = container_el->css().get_direction() == litehtml::css_direction_rtl;
        litehtml::position port(0, offset, width, height);
        if(!root) {
            port = item->get_placement();
            port += item->get_paddings();
        }
        const double left = root ? 0 : item->get_scroll_left().value();
        const double top = root ? offset : item->get_scroll_top().value();
        const double l = port.left().value() + scroll_edge(container_el, Key::padding_left, port.width.value());
        const double t = port.top().value() + scroll_edge(container_el, Key::padding_top, port.height.value());
        const double r = port.right().value() - scroll_edge(container_el, Key::padding_right, port.width.value());
        const double b = port.bottom().value() - scroll_edge(container_el, Key::padding_bottom, port.height.value());
        const auto snap_area = [&](const auto& el, const auto& renderer) -> Rect {
            auto box = renderer->get_placement();
            box += renderer->get_paddings();
            box += renderer->get_borders();
            return {box.left().value() - scroll_edge(el, Key::margin_left, 0),
                    box.top().value() - scroll_edge(el, Key::margin_top, 0),
                    box.right().value() + scroll_edge(el, Key::margin_right, 0),
                    box.bottom().value() + scroll_edge(el, Key::margin_bottom, 0)};
        };
        // 0 = nearest, 1 = start, 2 = center, 3 = end. Physical horizontal
        // coordinates are converted to the inline direction for RTL ports.
        const auto delta = [](double a, double z, double start, double end, int mode, bool reverse) {
            if(mode == 2) return (a + z - start - end) / 2;
            if(mode) return (mode == 1) != reverse ? a - start : z - end;
            if((a >= start && z <= end) || (a <= start && z >= end)) return 0.;
            return std::abs(a - start) < std::abs(z - end) ? a - start : z - end;
        };
        if(target) {
            const auto renderer = target->get_render_item();
            if(!renderer || renderer->skip() || renderer->is_viewport_fixed()) return result;
            const auto box = snap_area(target, renderer);
            result.x = left + delta(box[0], box[2], l, r, horizontal, rtl);
            result.y = top + delta(box[1], box[3], t, b, vertical, false);
        }
        if(!snapping) return result;
        const auto axis = snap.substr(0, snap.find(' '));
        const bool mandatory = snap.ends_with(" mandatory");
        const bool along_x = !root && (axis == "x" || axis == "inline" || axis == "both");
        const bool along_y = axis == "y" || axis == "block" || axis == "both";
        const auto range = root ? litehtml::size{} : item->get_scroll_range();
        const double max_x = range.width.value(), max_y = root ? max_offset() : range.height.value();
        struct Candidate {
            double distance = 1.e30, position = 0, span = 0;
            litehtml::element::ptr element;
            bool stopped = false;
        };
        struct Coverage {
            double first, last;
            litehtml::element::ptr element;
            bool always;
        };
        struct SnapAxis {
            double old, requested, start, end, limit;
            bool reverse;
            Candidate best{};
            std::vector<double> aligned{};
            std::vector<Coverage> coverage{};
        } sx{left, result.x, l, r, max_x, rtl}, sy{top, result.y, t, b, max_y, false};
        const auto choose = [&](SnapAxis& a, double pos, const auto& el, bool always, double span) {
            auto& best = a.best;
            // A directly targeted snap area keeps its specified alignment.
            if(target && best.element == target) return;
            const double distance = std::abs(a.requested - pos);
            const double travel = pos - a.old, intended = a.requested - a.old;
            const bool stop = always && travel * intended > 0 && std::abs(travel) <= std::abs(intended);
            if(el != target) {
                if(!stop && !mandatory && distance > std::max(1., (a.end - a.start) / 3)) return;
                if(relative && intended != 0 && travel * intended <= 0) return;
                if(stop) {
                    if(best.stopped && std::abs(travel) >= std::abs(best.position - a.old)) return;
                } else if(best.stopped || distance > best.distance ||
                          (distance == best.distance && span >= best.span)) return;
            }
            best = {distance, pos, span, el, stop};
        };
        const auto consider = [&](SnapAxis& a, double lo, double hi, std::string_view align, const auto& el,
                                  bool horizontal_axis) {
            if(align == "none" || align.empty() || a.limit <= 0) return;
            const double low = a.reverse ? -a.limit : 0., high = a.reverse ? 0. : a.limit;
            const double first = std::max(low, a.old + lo - a.start);
            const double last = std::min(high, a.old + hi - a.end);
            const bool large = hi - lo > a.end - a.start;
            // The box's own inline direction determines its reading edge when oversized.
            const bool reverse = large && horizontal_axis ?
                el->css().get_direction() == litehtml::css_direction_rtl : a.reverse;
            const int mode = align == "start" ? 1 : align == "center" ? 2 : 3;
            const double pos = std::clamp(a.old + delta(lo, hi, a.start, a.end, mode, reverse), low, high);
            const bool always = relative && litehtml::interaction_keyword(el.get(), Key::snap_stop) == "always";
            // Both geometric neighbors matter even when one is behind the current scroll position.
            a.aligned.push_back(pos);
            const bool covers = large && first < last && el != target;
            if(covers) a.coverage.push_back({first, last, el, always});
            choose(a, pos, el, always && (!covers || a.old < first || a.old > last), 0);
        };
        // A nested scroll container contributes its own snap area, while its
        // descendants belong to the nested container. Do no work on unsnapped pages.
        const auto visit = [&](const auto& self, const auto& parent) -> void {
            for(const auto& el : parent->children()) {
                if(el->is_text() || el->css().get_display() == litehtml::display_none) continue;
                const auto renderer = el->get_render_item();
                if(renderer && (renderer->skip() || renderer->is_viewport_fixed())) continue;
                const auto align = litehtml::interaction_keyword(el.get(), Key::snap_align);
                if(!align.empty() && align != "none" && renderer) {
                    const auto sep = align.find(' ');
                    const auto block = align.substr(0, sep);
                    const auto inline_axis = sep == align.npos ? block : align.substr(sep+1);
                    const auto box = snap_area(el, renderer);
                    if(along_x) consider(sx, box[0], box[2], inline_axis, el, true);
                    if(along_y) consider(sy, box[1], box[3], block, el, false);
                }
                if(!renderer || !renderer->uses_overflow_scroll_view()) self(self, el);
            }
        };
        visit(visit, container_el);
        // CSS Scroll Snap 1 §5.2.2. An oversized area permits free movement
        // while it covers the snapport, except between closely spaced snaps.
        const auto resolve = [&](SnapAxis& a) {
            if(a.coverage.empty() || (target && a.best.element == target)) return;
            std::sort(a.aligned.begin(), a.aligned.end());
            for(const auto& area : a.coverage) {
                // A relative scroll must stop at the first edge it enters. Once
                // inside, it can traverse and leave the area in either direction.
                const bool entering = area.always && (a.old < area.first || a.old > area.last);
                double pos = std::clamp(entering ? a.old : a.requested, area.first, area.last);
                const auto next = std::lower_bound(a.aligned.begin(), a.aligned.end(), pos);
                if(next != a.aligned.begin() && next != a.aligned.end() && *next != pos &&
                   *next - *std::prev(next) <= a.end - a.start) {
                    if(!entering) continue;
                    pos = a.old < area.first ? *next : *std::prev(next);
                    if(pos < area.first || pos > area.last) continue;
                }
                // Prefer an exact alignment, then the tightest covering area.
                choose(a, pos, area.element, entering, area.last - area.first);
            }
        };
        resolve(sx);
        resolve(sy);
        if(sx.best.element) { result.x = sx.best.position; result.inline_target = marker(sx.best.element); }
        if(sy.best.element) { result.y = sy.best.position; result.block_target = marker(sy.best.element); }
        if(targets) *targets = {std::move(sx.best.element), std::move(sy.best.element)};
        return result;
    }

    // CSS snap target state belongs to the position that was actually reached.
    // In particular, a smooth scroll should not style a future target early.
    bool update_snap(const litehtml::element::ptr& port, bool initialize = false,
                     const litehtml::element::ptr& initial = {})
    {
        using namespace litehtml;
        if(!doc || !port || (!container.snap_ports && !initial)) return false;
        const bool root = port == doc->root();
        const auto item = port->get_render_item();
        if(!root && (!item || !item->uses_overflow_scroll_view())) return false;
        const double left = root ? 0 : item->get_scroll_left().value();
        const double top = root ? offset : item->get_scroll_top().value();
        SnapPair next;
        // A late stylesheet or a newly inserted scroller can introduce its
        // first target after other scrollports have already been moved.
        const bool moved = root ? root_scrolled : scrolled_ports.contains(port);
        const auto pos = destination(port, left, top, false, moved ? element::ptr{} : initial, 0, 1, &next);
        if(initialize) {
            if(root) {
                offset = static_cast<int>(std::round(std::clamp(pos.y, 0., double(max_offset()))));
                root_scrolled |= offset != 0;
                doc->set_viewport_scroll(0, offset);
            } else scroll_item(port, pixel_t(static_cast<float>(pos.x)), pixel_t(static_cast<float>(pos.y)));
        } else {
            if(std::abs(pos.x-left) > .5) next.x.reset();
            if(std::abs(pos.y-top) > .5) next.y.reset();
        }
        const auto found = snapped.find(port.get());
        const SnapPair old = found == snapped.end() ? SnapPair{} : found->second;
        if(old == next) return false;
        if(next.x || next.y) snapped[port.get()] = next;
        else snapped.erase(port.get());
        if(!snap_styles) return false;
        const auto mark = [](const SnapPair& pair, bool value) {
            if(pair.x) {
                pair.x->set_pseudo_class(_id("snapped"), value);
                pair.x->set_pseudo_class(_id("snapped-inline"), value);
                pair.x->set_pseudo_class(_id("snapped-x"), value);
            }
            if(pair.y) {
                pair.y->set_pseudo_class(_id("snapped"), value);
                pair.y->set_pseudo_class(_id("snapped-block"), value);
                pair.y->set_pseudo_class(_id("snapped-y"), value);
            }
        };
        mark(old, false);
        mark(next, true);
        return initialize || doc->update_styles(no_redraw());
    }

    void initialize_scroll(bool resizing = false)
    {
        using namespace litehtml;
        if(!container.snap_ports && !container.initial_targets) return;
        snap_styles = names.contains("snapped") || names.contains("snapped-x") || names.contains("snapped-y") ||
                      names.contains("snapped-inline") || names.contains("snapped-block");
        bool changed = false;
        // Each initial target belongs exclusively to its nearest scrollport.
        // Visit descendants in tree order, committing inner scrollports first.
        const auto walk = [&](const auto& self, const element::ptr& parent, element::ptr& first) -> void {
            for(const auto& node : parent->children()) {
                if(node->is_text() || node->css().get_display() == display_none) continue;
                const auto item = node->get_render_item();
                if(item && item->skip()) continue;
                if(!resizing && !first && container.initial_targets && item && !item->is_viewport_fixed() &&
                   (interaction_keyword(node.get(), Interaction::initial_target) == "nearest" ||
                    interaction_keyword(node.get(), Interaction::start_target) == "auto")) first = node;
                if(item && item->uses_overflow_scroll_view()) {
                    element::ptr inner;
                    self(self, node, inner);
                    changed |= update_snap(node, true, inner);
                } else self(self, node, first);
            }
        };
        element::ptr first;
        walk(walk, doc->root(), first);
        changed |= update_snap(doc->root(), true, first);
        if(changed) doc->update_styles(no_redraw());
    }

    void resize(int new_width, int new_height)
    {
        if(width == new_width && height == new_height) return;
        if(!container.view_types.empty()) {
            discard_transition();
            if(doc && names.contains("active-view-transition")) doc->update_styles(no_redraw());
        }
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
            if(live && container.snap_ports) initialize_scroll(true);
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
        if(doc) doc->set_viewport_scroll(0, offset);
    }

    bool scroll_to(int y)
    {
        const int before = offset;
        offset = std::min(std::max(y, 0), max_offset());
        root_scrolled |= before != offset;
        if(doc) doc->set_viewport_scroll(0, offset);
        return before != offset && doc && container.snap_ports && update_snap(doc->root());
    }

    // painting ------------------------------------------------------------
    bool draw_strip(int scroll, int y, int rows, HBRUSH fill, int budget, int left = 0, int right = -1)
    {
        if(!ensure_strip(width, rows, container.strip_rows(width,budget))) return false;
        if(right < 0) right = width;
        RECT raster{left, 0, right, rows};
        FillRect(strip.dc, &raster, fill);
        // Fixed boxes use the viewport origin. Only the DC and raw pixel writes move between strips.
        const int saved = SaveDC(strip.dc);
        if(!saved) return false;
        struct Restore {
            ReaderContainer& container;
            HDC dc;
            int saved;
            ~Restore() { container.surface(nullptr, 0, 0); RestoreDC(dc, saved); }
        } restore{container, strip.dc, saved};
        if(!SetViewportOrgEx(strip.dc, 0, -y, nullptr)) return false;
        SetBkMode(strip.dc, TRANSPARENT);
        SetTextAlign(strip.dc, TA_LEFT | TA_TOP);
        // Match the renderer's culling rectangle and the device clip. Keep
        // the usual DIB stride so raw image writes use the same coordinates.
        if((left || right != width) && IntersectClipRect(strip.dc, left, y, right, y + rows) == ERROR) return false;
        litehtml::position clip(left, y, right - left, rows);
        container.surface(strip.bits, strip.width, rows, y, strip.width*strip.height*4, budget, left, right);
        doc->draw(reinterpret_cast<litehtml::uint_ptr>(strip.dc), 0, -static_cast<litehtml::pixel_t>(scroll), &clip);
        return true;
    }

    HBRUSH canvas_brush()
    {
        // Media queries and dynamic selectors can change the root scheme
        // without reloading the document. Paint author backgrounds over it.
        if(live) {
            const bool dark = doc && doc->root() && doc->root()->css().dark_scheme();
            const auto canvas = dark ? to_colorref(litehtml::dark_canvas) : RGB(255, 255, 255);
            if(paper != canvas) {
                if(paper_brush) DeleteObject(paper_brush);
                paper_brush = nullptr;
                paper = canvas;
            }
        }
        if(!paper_brush) paper_brush = CreateSolidBrush(paper);
        return paper_brush ? paper_brush : static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH));
    }

    // Reserve at most half the existing display raster budget. Reuse the DIB
    // for both capture and playback, sampling larger viewports on a grid.
    bool capture_transition()
    {
        constexpr int limit = kMaxRasterBytes / 2;
        if(!doc || width <= 0 || height <= 0 || width > 16384 || height > 16384) return false;
        snapshot = {};
        auto& old = snapshot;
        while(((width + old.step - 1) / old.step) * ((height + old.step - 1) / old.step) > (limit - width) / 3)
            ++old.step;
        old.columns = (width + old.step - 1) / old.step;
        const int bytes = old.columns * ((height + old.step - 1) / old.step) * 3;
        const int budget = kMaxRasterBytes - bytes - width;
        if(strip.height > container.strip_rows(width, budget)) free_strip();
        old.pixels.resize(bytes);
        old.weights.resize(width);
        container.snapshot_bytes(old.bytes());
        auto* dest = old.pixels.data();
        for(int y = 0; y < height; ) {
            const int rows = std::min(container.strip_rows(width,budget), height - y);
            if(!draw_strip(offset, y, rows, canvas_brush(), budget)) {
                discard_transition();
                return false;
            }
            if(strip.height > container.strip_rows(width,budget)) continue;
            GdiFlush();
            for(int r = (old.step - y % old.step) % old.step; r < rows; r += old.step)
                for(int x = 0; x < width; x += old.step, dest += 3)
                    std::memcpy(dest, strip.bits + (r * width + x) * 4, 3);
            y += rows;
        }
        return true;
    }

    static unsigned char alpha(double value)
    {
        return static_cast<unsigned char>(std::lround(std::clamp(value, 0., 1.) * 255));
    }

    void blend_transition(int y, int rows)
    {
        if(snapshot.pixels.empty()) return;
        GdiFlush();
        auto& old = snapshot;
        for(int r = 0; r < rows; ++r) {
            auto* dest = strip.bits + r * width * 4;
            const auto* source = old.pixels.data() + (y + r) / old.step * old.columns * 3;
            std::fill(old.weights.begin(), old.weights.end(), old.weight);
            for(const auto& region : old.regions) {
                const auto& b = region.bounds;
                if(y + r < b[1] || y + r >= b[3]) continue;
                const int left = static_cast<int>(std::clamp(b[0], 0., double(width)));
                const int right = static_cast<int>(std::clamp(b[2], 0., double(width)));
                if(right > left) std::fill(old.weights.begin()+left, old.weights.begin()+right, alpha(region.weight));
            }
            for(int x = 0; x < width; ++x, dest += 4) {
                const unsigned a = old.weights[x];
                const auto* previous = source + x / old.step * 3;
                for(int c = 0; c < 3; ++c)
                    dest[c] = static_cast<unsigned char>((dest[c]*(255-a) + previous[c]*a + 127)/255);
            }
        }
    }

    bool print_sheet(HDC target, int first_row, int output_width, int output_height, int row_limit)
    {
        if(!target || !doc || width <= 0 || width > kMaxPrintBytes / 4 || height <= 0 ||
           first_row < 0 || first_row >= document_height() || output_width <= 0 || output_height <= 0) return false;
        const int visible = std::min({height, document_height() - first_row, row_limit < 0 ? height : row_limit});
        BITMAPINFO info{};
        info.bmiHeader = {sizeof(BITMAPINFOHEADER), width, 0, 1, 32, BI_RGB};
        for(int y = 0; y < visible; )
        {
            const int rows = std::min(container.strip_rows(width,kMaxPrintBytes), visible - y);
            // Round shared boundaries once so adjacent strips neither overlap nor leave gaps.
            const int top = MulDiv(y, output_height, height);
            const int bottom = std::max(1, MulDiv(y + rows, output_height, height));
            if(bottom <= top) { y += rows; continue; }
            if(!draw_strip(first_row, y, rows, canvas_brush(), kMaxPrintBytes)) return false;
            if(strip.height > container.strip_rows(width,kMaxPrintBytes)) continue;
            y += rows;
            GdiFlush();
            info.bmiHeader.biHeight = -rows;
            if(StretchDIBits(target, 0, top, output_width, bottom - top, 0, 0, width, rows,
                             strip.bits, &info, DIB_RGB_COLORS, SRCCOPY) <= 0) return false;
        }
        return true;
    }

    void paint(HDC target, RECT dirty)
    {
        load_profile::Span duration("paint");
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
        duration.size(static_cast<std::uint64_t>(area.right - area.left) * (area.bottom - area.top) * 4);
        HBRUSH fill = canvas_brush();
        if(!doc || width <= 0)
        {
            FillRect(target, &area, fill);
            return;
        }

        const std::size_t row_bytes = static_cast<std::size_t>(width) * 4u;
        const int budget = kMaxRasterBytes - snapshot.bytes();
        if(row_bytes == 0 || row_bytes > static_cast<std::size_t>(budget))
        {
            paint_direct(target, area, fill);
            return;
        }
        int y = area.top;
        while(y < area.bottom)
        {
            const int rows = std::min(container.strip_rows(width,budget), static_cast<int>(area.bottom) - y);
            if(!draw_strip(offset, y, rows, fill, budget, area.left, area.right))
            {
                paint_direct(target, area, fill);
                return;
            }
            if(strip.height > container.strip_rows(width,budget)) continue;
            blend_transition(y,rows);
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
        std::stable_sort(links.begin(), links.end(), [](const litehtml::element::ptr& a, const litehtml::element::ptr& b) {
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
            // Keyboard activation bypasses document::on_lbutton_up, which
            // normally rechecks selectors after a native control changes.
            using Type = litehtml::control_type;
            if(litehtml::is_one_of(element->get_control_type(), Type::checkbox, Type::radio, Type::reset))
                doc->update_styles(no_redraw());
        }
    }

    litehtml::element::ptr set_fragment_target(const std::string& name)
    {
        const auto element = fragment_element(doc->root(), name);
        const bool changed = container.fragment_target.lock() != element;
        container.fragment_target = element;
        if((changed && (names.contains("target") || names.contains("target-within"))) || names.contains("local-link"))
            doc->update_styles(no_redraw());
        return element;
    }

    bool scroll_anchor(const std::string& name)
    {
        if(!doc) return false;
        fragment = name;
        const auto element = set_fragment_target(name);
        if(!element) return false;
        doc->ensure_layout();
        const litehtml::position box = element->get_placement();
        const auto pos = destination(doc->root(), 0, box.y.value(), false, element, 0, 1);
        scroll_to(static_cast<int>(std::floor(std::clamp(pos.y, 0., double(max_offset())))));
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
            const auto current = doc->get_focused_element();
            if(vk == VK_SPACE && (type != litehtml::control_type::none ||
                                  (current && current->tag() == litehtml::_summary_)))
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

Reader::Reader(Media media) :
    impl_(std::make_unique<Impl>())
{
    impl_->container.printing = media == Media::Print;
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

Reader::ImageUpdate Reader::image_ready(const std::string& key)
{
    return impl_->container.image_ready(key);
}

void Reader::reflow_images()
{
    PageNames::Scope scope(impl_->names);
    auto& view = *impl_;
    if(!view.doc || !view.live) return;
    const auto positions = view.save_scroll();
    view.doc->invalidate_layout_cache();
    view.doc->render(static_cast<litehtml::pixel_t>(view.width));
    view.restore_scroll(positions);
    if(view.container.snap_ports) view.initialize_scroll(true);
    view.clamp_offset();
}

std::optional<bool> Reader::match_media(const std::string& query) const
{
    if(!impl_->doc || !complete_css_query(query)) return {};
    PageNames local;
    PageNames::Scope scope(local);
    const auto list = litehtml::parse_media_query_list(query, impl_->doc);
    if(list.m_queries.size() != 1) return {};
    const auto& q = list.m_queries.front();
    // A parse error is represented by the renderer as the single query 'not all'.
    if(q.m_not && q.m_media_type == litehtml::media_type_all && q.m_conditions.empty()) return {};
    litehtml::media_features features{};
    impl_->container.get_media_features(features);
    features.device_width = features.width;
    features.device_height = features.height;
    return list.check(features);
}

namespace {
litehtml::position viewport_box(const std::shared_ptr<litehtml::render_item>& item, int scroll)
{
    auto pos = item->get_placement();
    auto ancestor = item;
    while(ancestor && !ancestor->is_viewport_fixed()) ancestor = ancestor->parent();
    if(!ancestor) pos.y -= litehtml::pixel_t(scroll);
    return pos;
}

// Include a pixel for fractional origins and antialiased edges. Always clip
// before rounding to the device coordinate range, even after a projection.
RECT viewport_damage(const litehtml::position& box, int width, int height)
{
    if(!std::isfinite(box.left().value()) || !std::isfinite(box.top().value()) ||
       !std::isfinite(box.right().value()) || !std::isfinite(box.bottom().value())) return {0,0,width,height};
    const auto edge = [](double v, int limit) { return LONG(std::clamp(v, 0., double(limit))); };
    return {edge(std::floor(box.left().value()) - 1, width), edge(std::floor(box.top().value()) - 1, height),
            edge(std::ceil(box.right().value()) + 1, width), edge(std::ceil(box.bottom().value()) + 1, height)};
}

RECT scrollport_damage(const std::shared_ptr<litehtml::render_item>& item, int scroll, int width, int height)
{
    const RECT full{0,0,width,height};
    // One rectangle cannot describe continuations across columns or an
    // open axis projected through a transformed ancestor.
    bool transformed = false;
    for(auto p = item; p; p = p->parent()) {
        if(!p->fragment_boxes().empty()) return full;
        transformed |= p->has_transform();
        if(p->is_viewport_fixed()) break;
    }
    const auto pos = viewport_box(item, scroll);
    const auto x = pos.x - item->pos().x, y = pos.y - item->pos().y;
    auto box = item->overflow_clip_box();
    box.x += x;
    box.y += y;
    if(transformed) {
        if(!item->clips_overflow_x() || !item->clips_overflow_y()) return full;
        box = litehtml::project_item(*item,x,y).bounds(box);
    }
    auto dirty = viewport_damage(box,width,height);
    if(!item->clips_overflow_x()) { dirty.left = 0; dirty.right = width; }
    if(!item->clips_overflow_y()) { dirty.top = 0; dirty.bottom = height; }
    return dirty;
}
}

Reader::Rect Reader::client_rect(unsigned node) const { return layout_box(node,false,PseudoBox::None,false,false).bounds; }

bool Reader::large_stylesheet() const { return impl_->container.large_stylesheet(); }

Reader::LayoutBox Reader::measure_pending(const std::string& markup, unsigned node) const
{
    const auto* data = impl_->container.page_data();
    if(!data || !impl_->live || markup.empty() || !node) return {};
    Reader pending;
    pending.resize(impl_->width, impl_->height);
    if(!pending.load_page(markup, *data, impl_->font_px)) return {};
    pending.scroll_to(impl_->offset);
    return pending.layout_box(node, true);
}

Reader::LayoutBox Reader::layout_box(unsigned node, bool fragments, PseudoBox pseudo, bool untransformed, bool metrics) const
{
    PageNames::Scope scope(impl_->names);
    if(!impl_->doc || !node) return {};
    return impl_->measure(impl_->layout_node(node),fragments,pseudo,untransformed,metrics);
}

Reader::LayoutBox Reader::Impl::measure(litehtml::element::ptr el, bool fragments, PseudoBox pseudo,
                                       bool untransformed, bool metrics) const
{
    if(!el) return {};
    const bool marker = pseudo == PseudoBox::Marker || pseudo == PseudoBox::BeforeMarker || pseudo == PseudoBox::AfterMarker;
    const bool before = pseudo == PseudoBox::Before || pseudo == PseudoBox::BeforeMarker;
    if(before || pseudo == PseudoBox::After || pseudo == PseudoBox::AfterMarker) {
        const auto tag = before ? litehtml::__tag_before_ : litehtml::__tag_after_;
        const auto& children = el->children();
        const auto it = std::find_if(children.begin(), children.end(), [tag](const auto& n) { return n->tag() == tag; });
        if(it == children.end()) return {};
        el = *it;
    }
    LayoutBox result;
    auto& bounds = result.bounds;
    auto& layout = result.layout_bounds;
    const auto edges = [](const litehtml::margins& m) -> Rect {
        return {m.left.value(), m.top.value(), m.right.value(), m.bottom.value()};
    };
    const auto include_item = [&](const auto& item) {
        if(item->skip()) return true;
        if(metrics && !result.present) {
            result.border = edges(item->get_borders());
            result.padding = edges(item->get_paddings());
            result.margin = edges(item->get_margins());
            result.inline_box = el->css().get_display() == litehtml::display_inline && !el->is_replaced();
            result.visible = item->is_visible();
            result.fixed = item->is_viewport_fixed();
            result.scroll_left = item->get_scroll_left().value();
            result.scroll_top = item->get_scroll_top().value();
            const auto range = item->get_scroll_range();
            result.scroll_width = range.width.value();
            result.scroll_height = range.height.value();
            const bool table_parent = !el->is_positioned();
            const bool has_offset_parent = !result.fixed && !el->is_root() && !el->is_body();
            for(auto a = el; a; a = a->parent()) {
                if(a->css().get_opacity() == 0) result.transparent = true;
                if(a == el || !has_offset_parent || result.offset_parent) continue;
                const auto d = a->css().get_display();
                if(a->is_body() || a->is_positioned() || (a->get_render_item() && a->get_render_item()->establishes_positioning_context()) ||
                   (table_parent && (d == litehtml::display_table_cell || d == litehtml::display_table)))
                    result.offset_parent = Impl::marker(a);
            }
        }
        auto pos = viewport_box(item, offset);
        const auto transform = doc->layout_has_transforms()
            ? litehtml::project_item(*item, pos.x-item->pos().x, pos.y-item->pos().y) : litehtml::projection{};
        if(!result.present) result.transform = transform.m;
        const auto extend = [&](Rect& r, const litehtml::position& box) {
            const Rect rect{box.left().value(),box.top().value(),box.right().value(),box.bottom().value()};
            if(!result.present) r = rect;
            else r = {std::min(r[0],rect[0]),std::min(r[1],rect[1]),std::max(r[2],rect[2]),std::max(r[3],rect[3])};
        };
        auto include = [&](const litehtml::position& original) {
            extend(layout,original);
            const auto box = !untransformed && doc->layout_has_transforms() ? transform.bounds(original) : original;
            const double l = box.left().value(), t = box.top().value();
            const double r = box.right().value(), b = box.bottom().value();
            if(fragments && result.fragments.size() < 1024) result.fragments.push_back({l, t, r, b});
            extend(bounds,box);
            result.present = true;
        };
        if(marker) {
            const auto rect = litehtml::marker_context::bounds(*el, pos, *item);
            if(rect.width.value() > 0 && rect.height.value() > 0) {
                result.border = result.padding = result.margin = {};
                result.scroll_left = result.scroll_top = result.scroll_width = result.scroll_height = 0;
                result.inline_box = true;
                include(rect);
            }
            return true;
        }
        // Inline fragments already include their decorations and are relative to the parent.
        if(!item->for_inline_boxes([&](litehtml::position box, bool, bool) {
            box.x += pos.x - item->pos().x;
            box.y += pos.y - item->pos().y;
            include(box);
            return true;
        })) {
            pos += item->get_paddings();
            pos += item->get_borders();
            include(pos);
        }
        return true;
    };
    if(pseudo >= PseudoBox::Selection && pseudo <= PseudoBox::Suffix) {
        const unsigned mask = pseudo == PseudoBox::Selection ? 0 : 1u << (static_cast<unsigned>(pseudo) -
            static_cast<unsigned>(PseudoBox::FirstLine));
        unsigned visited = 0;
        const auto selected = [&](const auto& self, const auto& n) -> void {
            if(++visited > 4096 || result.fragments.size() >= 1024) return;
            if(n->is_text() && (mask || doc->is_selected(n.get()))) {
                n->run_on_renderers([&](const auto& run) {
                    if(run->children().empty()) return mask ? true : include_item(run);
                    for(const auto& child : run->children()) {
                        if(mask) {
                            const auto* part = dynamic_cast<const litehtml::pseudo_text_part*>(child.get());
                            if(!part || !(part->pseudo_flags & mask) ||
                               (mask == 1 ? part->line_origin : part->letter_origin) != el.get()) continue;
                        }
                        include_item(child);
                        if(result.fragments.size() >= 1024) return false;
                    }
                    return true;
                });
                return;
            }
            for(const auto& child : n->children()) {
                if(visited >= 4096 || result.fragments.size() >= 1024) break;
                self(self, child);
            }
        };
        selected(selected, el);
        result.inline_box = result.present;
    } else el->run_on_renderers(include_item);
    if(metrics) {
        result.scroll_width += std::max(0., layout[2] - layout[0] - result.border[0] - result.border[2]);
        result.scroll_height += std::max(0., layout[3] - layout[1] - result.border[1] - result.border[3]);
    }
    return result;
}

void Reader::prepare_observations(const std::vector<unsigned>& nodes)
{
    PageNames::Scope scope(impl_->names);
    auto& cache = impl_->observed_nodes;
    if(!impl_->doc || nodes.empty() || nodes.size() > 2048) { cache.clear(); return; }
    if(std::all_of(nodes.begin(),nodes.end(),[&](unsigned id) { return cache.contains(id); })) return;
    // A missing marker stays absent until the next serialized DOM is loaded.
    // Retain only weak pointers and cap the set even as targets rotate.
    if(cache.size() + nodes.size() > 2048) cache.clear();
    for(unsigned id : nodes) cache.try_emplace(id);
    Impl::visit_nodes(impl_->doc->root(),[&](const auto& el, unsigned id) {
        if(auto it = cache.find(id); it != cache.end() && it->second.expired()) it->second = el;
    });
}

std::optional<Reader::Observation> Reader::observation(unsigned node, unsigned root, const Rect& scroll_margin,
                                                      unsigned percent) const
{
    PageNames::Scope scope(impl_->names);
    if(!node || !impl_->doc) return {};
    const auto el = impl_->layout_node(node);
    if(!el) return {};
    const auto item = el->get_render_item();
    if(!item) return {};
    const auto box = impl_->measure(el,false,PseudoBox::None,false,false);
    if(!box.present) return {};
    Observation result{box.bounds,box.bounds,item->uses_overflow_scroll_view()};
    auto& rect = result.clipped;
    const auto port = [&](const auto& ancestor, bool padding) -> Rect {
        auto pos = viewport_box(ancestor,impl_->offset);
        const auto x = pos.x - ancestor->pos().x, y = pos.y - ancestor->pos().y;
        if(padding) pos += ancestor->get_paddings();
        else {
            pos = ancestor->overflow_clip_box();
            pos.x += x;
            pos.y += y;
        }
        if(impl_->doc->layout_has_transforms()) pos = litehtml::project_item(*ancestor,x,y).bounds(pos);
        return {pos.left().value(),pos.top().value(),pos.right().value(),pos.bottom().value()};
    };
    // An explicit root clips to its padding area when it clips overflow and
    // to its bounding rectangle otherwise. The caller applies rootMargin.
    if(node == root) {
        if(item->clips_overflow_x() || item->clips_overflow_y()) rect = port(item,true);
        return result;
    }
    auto position = item->css().get_position();
    bool fixed = position == litehtml::element_position_fixed;
    bool apply = !fixed && position != litehtml::element_position_absolute;
    if(item->is_viewport_fixed()) return root ? std::nullopt : std::optional(result);
    for(auto a = item->parent(); a; a = a->parent()) {
        position = a->css().get_position();
        if(a->establishes_positioning_context(fixed) || (!fixed && position != litehtml::element_position_static))
            apply = true;
        if(root && Impl::marker(a->src_el()) == root) return apply ? std::optional(result) : std::nullopt;
        if(apply && (a->clips_overflow_x() || a->clips_overflow_y())) {
            const auto edges = port(a,false);
            const auto margin = [&](unsigned side) {
                if(!a->uses_overflow_scroll_view()) return 0.;
                return scroll_margin[side] * ((percent & (1u << side)) ? (edges[2] - edges[0]) / 100. : 1.);
            };
            if(a->clips_overflow_x()) {
                rect[0] = std::max(rect[0],edges[0] - margin(3));
                rect[2] = std::min(rect[2],edges[2] + margin(1));
            }
            if(a->clips_overflow_y()) {
                rect[1] = std::max(rect[1],edges[1] - margin(0));
                rect[3] = std::min(rect[3],edges[3] + margin(2));
            }
        }
        if(a->is_viewport_fixed()) break;
        if(apply && (position == litehtml::element_position_absolute || position == litehtml::element_position_fixed)) {
            fixed = position == litehtml::element_position_fixed;
            apply = false;
        }
    }
    if(root) return {};
    return result;
}

Reader::ScrollDestination Reader::scroll_destination(unsigned node, double left, double top, bool relative,
                                                     unsigned target, int horizontal, int vertical) const
{
    PageNames::Scope scope(impl_->names);
    if(!impl_->doc || !std::isfinite(left) || !std::isfinite(top)) return {0, 0};
    const auto root = impl_->doc->root();
    return impl_->destination(node ? Impl::find_node(root, node) : root, left, top, relative,
                              target ? Impl::find_node(root, target) : nullptr, horizontal, vertical);
}

bool Reader::wheel(int x, int y, int amount, bool horizontal, unsigned& moved, RECT* damage)
{
    PageNames::Scope scope(impl_->names);
    moved = 0;
    if(damage) *damage = {};
    if(!impl_->doc || !amount || x < 0 || y < 0 || x >= impl_->width || y >= impl_->height) return false;
    if(!impl_->doc->has_wheel_containers()) return false;
    const load_profile::Span duration("wheel_hit_test");
    const auto root = impl_->doc->root_render();
    if(!root) return false;
    const litehtml::pixel_t dx(x), dy(y + impl_->offset);
    auto el = root->get_element_by_point(dx, dy, dx, litehtml::pixel_t(y), dx, dy, {});
    for(; el && !el->is_root(); el = el->parent()) {
        const auto item = el->get_render_item();
        if(!item || !item->uses_overflow_scroll_view()) continue;
        const auto overflow = horizontal ? el->css().get_overflow_x() : el->css().get_overflow_y();
        if(overflow != litehtml::overflow_auto && overflow != litehtml::overflow_scroll) continue;
        const litehtml::pixel_t step(amount);
        if(horizontal ? item->is_h_scrollable(step) : item->is_v_scrollable(step)) {
            const auto pos = impl_->destination(el, item->get_scroll_left().value() + (horizontal ? amount : 0),
                                                 item->get_scroll_top().value() + (horizontal ? 0 : amount), true);
            if(impl_->scroll_item(el, litehtml::pixel_t(static_cast<float>(pos.x)), litehtml::pixel_t(static_cast<float>(pos.y)))) {
                const bool restyled = impl_->update_snap(el);
                if(damage) *damage = restyled || !impl_->snapshot.pixels.empty()
                    ? RECT{0,0,impl_->width,impl_->height}
                    : scrollport_damage(item,impl_->offset,impl_->width,impl_->height);
                moved = Impl::marker(el);
                return true;
            }
        }
        const auto behavior = litehtml::interaction_keyword(el.get(), horizontal ? litehtml::Interaction::overscroll_x :
                                                                                  litehtml::Interaction::overscroll_y);
        if(behavior == "contain" || behavior == "none") return true;
    }
    return false;
}

bool Reader::focus_element(unsigned node)
{
    PageNames::Scope scope(impl_->names);
    if(!impl_->doc || !impl_->live) return false;
    const auto el = node ? Impl::find_node(impl_->doc->root(), node) : nullptr;
    if(node && (!el || !el->can_be_focused() || !el->get_render_item() || !el->get_render_item()->is_visible())) return false;
    if(impl_->doc->get_focused_element() == el) return false;
    impl_->doc->set_focus(el, true, impl_->no_redraw());
    return impl_->doc->get_focused_element() == el;
}

std::array<unsigned, 4> Reader::selector_states() const
{
    PageNames::Scope scope(impl_->names);
    if(!impl_->doc || !impl_->live) return {};
    auto hover = std::const_pointer_cast<litehtml::element>(impl_->doc->get_over_element());
    while(hover && !Impl::marker(hover)) hover = hover->parent();
    const auto focus = impl_->doc->get_focused_element();
    const auto state = [](const litehtml::element::ptr& el, const char* name) {
        if(!el) return false;
        litehtml::css_element_selector selector{};
        selector.m_tag = litehtml::star_id;
        selector.m_attrs.emplace_back(litehtml::select_pseudo_class, name);
        return el->select(selector, true) != litehtml::select_no_match;
    };
    const auto hovered = Impl::marker(hover), focused = Impl::marker(focus);
    return {hovered, state(hover, "active") ? hovered : 0,
            focused, state(focus, "focus-visible") ? focused : 0};
}

std::vector<unsigned> Reader::snap_states() const
{
    PageNames::Scope scope(impl_->names);
    std::vector<unsigned> states;
    for(const auto& [port, pair] : impl_->snapped) {
        if(const auto id = Impl::marker(pair.x)) states.insert(states.end(), {id, pair.x == pair.y ? 3u : 1u});
        if(pair.y != pair.x) if(const auto id = Impl::marker(pair.y)) states.insert(states.end(), {id, 2u});
    }
    return states;
}

std::string Reader::interaction_style(unsigned node, const std::string& property) const
{
    PageNames::Scope scope(impl_->names);
    if(!impl_->doc || !node) return {};
    const auto name = PageNames::builtin(property);
    const int index = name ? litehtml::interaction_property_index(*name) : -1;
    if(index < 0) return {};
    const auto el = Impl::find_node(impl_->doc->root(), node);
    const auto* value = litehtml::interaction_value(el.get(), static_cast<litehtml::Interaction>(index));
    if(!value) return {};
    if(value->is<std::string>()) return value->get<std::string>();
    if(value->is<litehtml::web_color>()) return value->get<litehtml::web_color>().to_string();
    if(value->is<litehtml::css_length>()) {
        const auto& len = value->get<litehtml::css_length>();
        return len.is_predefined() ? "auto" : len.to_string();
    }
    if(value->is<litehtml::length_vector>() && property.starts_with("overflow-clip-margin")) {
        const auto& pair = value->get<litehtml::length_vector>();
        const auto box = pair.back().predef();
        const auto prefix = box == litehtml::background_box_border ? "border-box " :
                            box == litehtml::background_box_content ? "content-box " : "";
        return prefix + pair.front().to_string();
    }
    return {};
}

std::optional<bool> Reader::sample_opacity(const std::vector<std::pair<unsigned, float>>& samples, RECT* damage)
{
    PageNames::Scope scope(impl_->names);
    if(!impl_->doc || samples.empty() || samples.size() > 128) return std::nullopt;
    // Resolve all new targets in a single walk. Weak entries expire on document
    // replacement, and only the current set of animated elements is retained.
    auto& cache = impl_->animation_targets;
    std::unordered_map<unsigned, litehtml::html_tag::ptr> targets;
    bool missing = false;
    for(const auto& [id, value] : samples) {
        auto it = cache.find(id);
        auto tag = it == cache.end() ? nullptr : it->second.lock();
        if(!tag || tag->get_document() != impl_->doc) { tag.reset(); missing = true; }
        targets.emplace(id, std::move(tag));
    }
    if(missing) {
        cache.clear();
        Impl::visit_nodes(impl_->doc->root(), [&](const auto& el, unsigned id) {
            if(auto it = targets.find(id); it != targets.end()) {
                it->second = std::dynamic_pointer_cast<litehtml::html_tag>(el);
                cache[id] = it->second;
            }
        });
    }
    // Check the entire batch before writing. Crossing opacity 1 can change
    // stacking contexts, and an important declaration can beat a sample.
    for(const auto& [id, value] : samples) {
        const auto& tag = targets.at(id);
        if(!tag || !(value >= 0 && value < 1) || tag->css().get_opacity() >= 1) return std::nullopt;
        const auto* prop = tag->specified_property(litehtml::_opacity_);
        if(!prop || prop->m_important || prop->m_cascade_scope != litehtml::cascade_scope_inline) return std::nullopt;
        for(const auto& child : tag->children()) {
            if(auto* element = dynamic_cast<litehtml::html_tag*>(child.get())) {
                const auto* inherited = element->specified_property(litehtml::_opacity_);
                if(inherited && inherited->is<litehtml::inherit>()) return std::nullopt;
            }
        }
    }
    const RECT viewport{0, 0, impl_->width, impl_->height};
    RECT dirty{};
    // Always update the computed value. A later scroll can reveal the target
    // without another sample, even if none of its ink is currently visible.
    auto include = [&](const auto& item) {
        litehtml::position box;
        if(!impl_->doc->viewport_ink(*item, box)) { dirty = viewport; return false; }
        if(box.width.value() <= 0 || box.height.value() <= 0) return true;
        const auto ink = viewport_damage(box,impl_->width,impl_->height);
        UnionRect(&dirty, &dirty, &ink);
        return !EqualRect(&dirty, &viewport);
    };
    for(const auto& [id, value] : samples) {
        const auto& tag = targets.at(id);
        if(tag->css().get_opacity() == value) continue;
        tag->writable_css().set_opacity(value);
        if(!EqualRect(&dirty, &viewport)) tag->run_on_renderers(std::ref(include));
    }
    if(damage) *damage = dirty;
    return !IsRectEmpty(&dirty);
}

std::optional<bool> Reader::sample_pseudo(const std::vector<PseudoSample>& samples, RECT* damage)
{
    PageNames::Scope scope(impl_->names);
    if(!impl_->doc || samples.empty() || samples.size() > 128) return std::nullopt;
    const auto shrinking_scale = [](std::string_view text) {
        if(!text.starts_with("scale(") || !text.ends_with(')')) return false;
        text.remove_prefix(6); text.remove_suffix(1);
        const auto trim = [&] { while(!text.empty() && std::isspace(static_cast<unsigned char>(text.front()))) text.remove_prefix(1); };
        const auto number = [&] {
            trim();
            double value = -1;
            const auto result = std::from_chars(text.data(), text.data() + text.size(), value);
            if(result.ec != std::errc{} || !(value >= 0 && value <= 1)) return false;
            text.remove_prefix(result.ptr - text.data());
            return true;
        };
        if(!number()) return false;
        trim();
        if(text.empty()) return true;
        if(text.front() != ',') return false;
        text.remove_prefix(1);
        if(!number()) return false;
        trim();
        return text.empty();
    };
    std::unordered_map<unsigned, litehtml::html_tag::ptr> targets;
    auto& cache = impl_->animation_targets;
    bool missing = false;
    for(const auto& sample : samples) {
        auto it = cache.find(sample.node);
        auto tag = it == cache.end() ? nullptr : it->second.lock();
        if(!tag || tag->get_document() != impl_->doc) { tag.reset(); missing = true; }
        targets.emplace(sample.node,std::move(tag));
    }
    if(missing) {
        cache.clear();
        Impl::visit_nodes(impl_->doc->root(), [&](const auto& el, unsigned id) {
            if(auto it = targets.find(id); it != targets.end()) {
                it->second = std::dynamic_pointer_cast<litehtml::html_tag>(el);
                cache[id] = it->second;
            }
        });
    }
    struct Prepared { litehtml::html_tag::ptr tag; litehtml::style style; };
    std::vector<Prepared> prepared;
    prepared.reserve(samples.size());
    for(const auto& sample : samples) {
        const auto& host = targets.at(sample.node);
        if(!host || (sample.pseudo != PseudoBox::Before && sample.pseudo != PseudoBox::After) ||
           !(sample.opacity >= 0 && sample.opacity < 1) || !shrinking_scale(sample.transform)) return std::nullopt;
        const auto kind = sample.pseudo == PseudoBox::Before ? litehtml::__tag_before_ : litehtml::__tag_after_;
        litehtml::html_tag::ptr tag;
        for(const auto& child : host->children()) if(child->tag() == kind) {
            tag = std::dynamic_pointer_cast<litehtml::html_tag>(child); break;
        }
        if(!tag || !tag->css().get_transform() || tag->css().get_opacity() >= 1 ||
           (tag->css().get_position() != litehtml::element_position_absolute &&
            tag->css().get_position() != litehtml::element_position_fixed)) return std::nullopt;
        // Fixed overlay bounds are cached during layout. Sampling their
        // transforms in place would leave stale coverage for later scrolls.
        bool viewport_fixed = false;
        tag->run_on_renderers([&](const auto& item) {
            for(auto ancestor = item; ancestor; ancestor = ancestor->parent()) {
                if(ancestor->is_viewport_fixed()) { viewport_fixed = true; return false; }
            }
            return true;
        });
        if(viewport_fixed) return std::nullopt;
        for(const auto& child : tag->children()) {
            std::string text;
            if(!child->is_text()) return std::nullopt;
            child->get_text(text);
            if(!text.empty()) return std::nullopt;
        }
        for(const auto key : {litehtml::_opacity_,litehtml::_transform_}) {
            const auto* prop = tag->specified_property(key);
            if(!prop || prop->m_important || prop->is<litehtml::inherit>()) return std::nullopt;
        }
        for(const auto key : {litehtml::TransformOption::translate,litehtml::TransformOption::rotate,
                             litehtml::TransformOption::scale,litehtml::TransformOption::offset_path}) {
            const auto* prop = tag->specified_property(litehtml::transform_id(key));
            if(prop && (!prop->is<std::string>() || prop->get<std::string>() != "none")) return std::nullopt;
        }
        const auto* origin = tag->specified_property(litehtml::transform_id(litehtml::TransformOption::origin));
        if(origin) {
            if(!origin->is<litehtml::length_vector>()) return std::nullopt;
            const auto& values = origin->get<litehtml::length_vector>();
            if(values.size() < 2) return std::nullopt;
            for(unsigned i = 0; i < 2; ++i)
                if(values[i].units() != litehtml::css_units_percentage || !(values[i].val() >= 0 && values[i].val() <= 100))
                    return std::nullopt;
            if(values.size() > 2 && values[2].val() != 0) return std::nullopt;
        }
        Prepared next{tag,{}};
        next.style.m_cascade_scope = litehtml::cascade_scope_inline;
        next.style.add_property(litehtml::_transform_,sample.transform);
        next.style.add_property(litehtml::_opacity_,std::to_string(sample.opacity));
        if(!next.style.find_property(litehtml::_transform_)) return std::nullopt;
        prepared.push_back(std::move(next));
    }
    const RECT viewport{0,0,impl_->width,impl_->height};
    RECT dirty{};
    const auto include = [&](const auto& item) {
        litehtml::position box;
        if(!impl_->doc->viewport_ink(*item,box)) { dirty = viewport; return false; }
        if(box.width.value() <= 0 || box.height.value() <= 0) return true;
        const auto ink = viewport_damage(box,impl_->width,impl_->height);
        UnionRect(&dirty,&dirty,&ink);
        return !EqualRect(&dirty,&viewport);
    };
    for(auto& next : prepared) {
        next.tag->run_on_renderers(std::ref(include));
        next.tag->add_style(next.style);
        next.tag->writable_css().compute(next.tag.get(),impl_->doc);
        next.tag->run_on_renderers(std::ref(include));
    }
    if(damage) *damage = dirty;
    return !IsRectEmpty(&dirty);
}

bool Reader::transition_state(std::string types, bool capture)
{
    PageNames::Scope scope(impl_->names);
    auto& old = impl_->container.view_types;
    if(!impl_->doc) { impl_->discard_transition(); return false; }
    if(capture && !impl_->capture_transition()) return false;
    if(old != types) {
        if(types.empty()) impl_->discard_transition();
        else old = std::move(types);
        if(impl_->names.contains("active-view-transition")) impl_->doc->update_styles(impl_->no_redraw());
    }
    return true;
}

void Reader::transition_frame(double weight, std::vector<TransitionRegion> regions)
{
    impl_->snapshot.regions = std::move(regions);
    impl_->snapshot.weight = Impl::alpha(weight);
}

bool Reader::scroll_element(unsigned node, double left, double top)
{
    PageNames::Scope scope(impl_->names);
    if(!impl_->doc || !std::isfinite(left) || !std::isfinite(top)) return false;
    if(!node) {
        const auto old = impl_->offset;
        impl_->scroll_to(static_cast<int>(std::round(std::clamp(top, 0., double(impl_->max_offset())))));
        return old != impl_->offset;
    }
    const auto value = [](double n) { return litehtml::pixel_t(static_cast<float>(std::clamp(n, -1e10, 1e10))); };
    const auto el = Impl::find_node(impl_->doc->root(), node);
    if(!impl_->scroll_item(el, value(left), value(top))) return false;
    impl_->update_snap(el);
    return true;
}

std::vector<unsigned> Reader::elements_at(double x, double y, bool first) const
{
    PageNames::Scope scope(impl_->names);
    if(!impl_->doc || !(x >= 0 && x < impl_->width && y >= 0 && y < impl_->height)) return {};
    const auto root = impl_->doc->root_render();
    if(!root) return {};
    const litehtml::pixel_t cx(static_cast<float>(x)), cy(static_cast<float>(y));
    const litehtml::pixel_t dy = cy + litehtml::pixel_t(impl_->offset);
    std::vector<unsigned> result;
    // The renderer already visits hit targets in front-to-back painting order,
    // accounting for stacking contexts, overflow clipping and fixed elements.
    root->get_element_by_point(cx, dy, cx, cy, cx, dy, [&](const auto& item) {
        auto el = item->src_el();
        while(el && !Impl::marker(el)) el = el->parent();
        const unsigned id = Impl::marker(el);
        if(id && std::find(result.begin(), result.end(), id) == result.end()) result.push_back(id);
        return (first && !result.empty()) || result.size() >= 128;
    });
    return result;
}

std::vector<Reader::TextFragment> Reader::text_rects(unsigned parent, unsigned start, unsigned end, bool untransformed) const
{
    PageNames::Scope scope(impl_->names);
    if(!impl_->doc || !parent || end < start) return {};
    const auto el = Impl::find_node(impl_->doc->root(), parent);
    if(!el) return {};
    std::vector<TextFragment> fragments;
    unsigned offset = 0;
    for(const auto& child : el->children()) {
        if(!child->is_text()) continue;
        std::string raw;
        child->get_text(raw);
        const auto len = static_cast<unsigned>(MultiByteToWideChar(CP_UTF8, 0, raw.c_str(), static_cast<int>(raw.size()), nullptr, 0));
        const auto base = offset;
        offset += len;
        if(!len || start > offset || (start == offset && start != end)) continue;
        if(base > end || (base == end && start != end)) break;
        const auto append = [&](const auto& item, unsigned first, unsigned last, const std::string* rendered) {
            if(item->skip()) return true;
            if(first >= last || start > last || end < first || (start != end && (start == last || end == first))) return true;
            const auto from = std::max(start, first), to = std::min(end, last);
            const auto pos = viewport_box(item, impl_->offset);
            const auto prefix = [&](unsigned index) -> double {
                if(index == first) return 0;
                if(index == last) return pos.width.value();
                if(!rendered || rendered->size() > 65536) return double(pos.width.value()) * (index - first) / (last - first);
                auto text = to_wide(*rendered);
                auto cut = text.size() * (index - first) / (last - first);
                if(cut && cut < text.size() && IS_LOW_SURROGATE(text[cut])) --cut;
                // The final source offset includes a chosen hyphen marker via
                // pos.width above. Earlier soft hyphens occupy no advance.
                text.resize(cut);
                text.erase(std::remove(text.begin(), text.end(), L'\u00ad'), text.end());
                const auto bytes = to_utf8(text);
                return impl_->container.text_width(bytes.c_str(), item->run_css().get_font()).value();
            };
            const double left = pos.left().value(), x = left + prefix(from);
            litehtml::position box(float(x),pos.top(),float(from == to ? 0. : left+prefix(to)-x),pos.height);
            if(!untransformed && impl_->doc->layout_has_transforms())
                box = litehtml::project_item(*item,pos.x-item->pos().x,pos.y-item->pos().y).bounds(box);
            fragments.push_back({{box.left().value(),box.top().value(),box.right().value(),box.bottom().value()},from,to});
            return fragments.size() < 1024 && start != end;
        };
        child->run_on_renderers([&](const auto& item) {
            if(item->children().empty()) return append(item, base, offset, child->rendered_text());
            for(const auto& box : item->children()) {
                const auto* part = dynamic_cast<const litehtml::render_text_part*>(box.get());
                if(part && !append(box, base + std::min(len, part->start), base + std::min(len, part->end), &part->value)) return false;
            }
            return true;
        });
        if(fragments.size() >= 1024 || (start == end && !fragments.empty())) break;
    }
    return fragments;
}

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
std::vector<std::string> Reader::take_style_requests() { return impl_->container.take_style_requests(); }
const Stylesheet* Reader::loaded_stylesheet(std::string& url) const { return impl_->container.loaded_stylesheet(url); }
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

bool Reader::refresh_video(Action& action)
{
    if(!impl_ || !impl_->doc || !action.video || !action.node) return false;
    PageNames::Scope scope(impl_->names);
    bool found = false;
    Impl::visit_nodes(impl_->doc->root(), [&](const auto& el, unsigned id) {
        if(id != action.node) return;
        const auto* video = dynamic_cast<const VideoControl*>(el.get());
        if(video && video->can_be_focused()) {
            video->snapshot(action);
            found = true;
        }
    });
    return found;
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

bool Reader::refresh_local_links()
{
    PageNames::Scope scope(impl_->names);
    if(!impl_->doc || !impl_->names.contains("local-link")) return false;
    impl_->doc->update_styles(impl_->no_redraw());
    return true;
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

Reader::Pagination Reader::print_pages(int limit) const
{
    PageNames::Scope scope(impl_->names);
    Pagination result;
    const int length = impl_->document_height(), height = impl_->height;
    if(length <= 0 || height <= 0 || !impl_->doc || !impl_->doc->root()) return result;
    const auto root = impl_->doc->root()->get_render_item();
    if(!root) return result;
    const auto pos = root->get_placement();
    std::vector<litehtml::fragment_atom> atoms;
    root->fragment_atoms(pos.x, pos.y, atoms);
    litehtml::annotate_breaks(atoms, root.get(), true);
    const bool rtl = root->css().get_direction() == litehtml::css_direction_rtl;
    const auto row = [length](litehtml::pixel_t v) {
        return static_cast<int>(std::clamp(std::round(double(v.value())), 0., double(length)));
    };
    size_t i = 0;
    int start = 0;
    using litehtml::forced_break;
    while(start < length && static_cast<int>(result.sheets.size()) < limit) {
        int end = start + std::min(height, length - start);
        for(; i < atoms.size(); ++i) {
            const auto& atom = atoms[i];
            const int top = row(atom.top);
            if(top >= end) break;
            if(top == start && (atom.before == forced_break::left || atom.before == forced_break::right)) {
                const bool left = ((result.sheets.size() % 2) != 0) != rtl;
                if(left != (atom.before == forced_break::left)) {
                    result.sheets.push_back({start, 0});
                    if(static_cast<int>(result.sheets.size()) >= limit) break;
                }
            }
            if(top <= start) continue;
            const int bottom = row(atom.bottom), avoid_end = row(atom.keep_until);
            if(atom.before != forced_break::none || (bottom > end && bottom - top <= height) ||
               (avoid_end > end && avoid_end - top <= height)) {
                end = top;
                break;
            }
        }
        if(static_cast<int>(result.sheets.size()) >= limit) break;
        result.sheets.push_back({start, end - start});
        start = end;
    }
    result.truncated = start < length;
    return result;
}

bool Reader::print_sheet(HDC target, int first_row, int output_width, int output_height, int rows)
{
    PageNames::Scope scope(impl_->names);
    return impl_->print_sheet(target, first_row, output_width, output_height, rows);
}

int Reader::height() const
{
    PageNames::Scope scope(impl_->names);
    return impl_->document_height();
}

bool Reader::allows_user_scroll() const
{
    PageNames::Scope scope(impl_->names);
    if (!impl_->doc || !impl_->doc->root()) return true;
    const auto& source = litehtml::render_item::viewport_overflow_source(*impl_->doc->root());
    const auto mode = source.css().get_overflow_y();
    return mode != litehtml::overflow_hidden && mode != litehtml::overflow_clip;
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

Reader::ScrollUpdate Reader::scroll_viewport(int y)
{
    PageNames::Scope scope(impl_->names);
    ScrollUpdate result;
    if(!impl_->doc) return result;
    const auto next = std::clamp(y, 0, impl_->max_offset());
    result.dy = impl_->offset - next;
    if(!result.dy) return result;
    std::vector<litehtml::document::scroll_overlay> before, after;
    result.repaint_all = std::abs(result.dy) >= impl_->height || !impl_->snapshot.pixels.empty() ||
                         !impl_->doc->scroll_overlays(before);
    if(impl_->scroll_to(next)) result.repaint_all = true;
    if(result.repaint_all) return result;
    if(!impl_->doc->scroll_overlays(after) || after.size() != before.size()) {
        result.repaint_all = true;
        return result;
    }
    const auto include = [&](const litehtml::position& box, int shift) {
        RECT r = viewport_damage(box,impl_->width,impl_->height);
        if(IsRectEmpty(&r)) return;
        OffsetRect(&r, 0, shift);
        if(r.bottom > 0 && r.top < impl_->height) result.overlays.push_back(r);
    };
    for(size_t i = 0; i < before.size(); ++i) {
        const auto& old = before[i];
        const auto& now = after[i];
        // Until a sticky box actually sticks it moves with its parent. Its
        // previous pixels are already correct after the ordinary scroll copy.
        if(!old.fixed && !now.fixed && old.x == now.x && old.y == now.y) continue;
        include(old.ink,result.dy);
        include(now.ink,0);
    }
    return result;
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
    return impl_ ? impl_->container.peak_bytes() : 0;
}

} // namespace sbl
