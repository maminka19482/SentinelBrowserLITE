#include "document.h"
#include "markup_writer.h"
#include "css_support.h"
#include "image.h"
#include "gumbo_tree.h"
#include "stylesheet_link.h"

#include <cstddef>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <deque>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sbl {
namespace {

// Bound conversion work separately from the number of external requests.
constexpr std::size_t max_nodes = 30000;
constexpr std::size_t max_depth = 160;
constexpr std::size_t max_scan_nesting = 1024;
constexpr std::size_t max_tags = 131072;
constexpr std::size_t max_attribute_length = 65536;
constexpr std::size_t no_entry = static_cast<std::size_t>(-1);

bool is_space(unsigned char c) noexcept {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f';
}

bool ascii_alpha(unsigned char c) noexcept {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

bool ascii_digit(unsigned char c) noexcept { return c >= '0' && c <= '9'; }

char lower_ascii(char c) noexcept {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

bool name_is(std::string_view name, const char* expected) noexcept {
    return name == std::string_view(expected);
}

std::string_view trim(std::string_view text) noexcept {
    std::size_t begin = 0;
    std::size_t end = text.size();
    while (begin < end && is_space(static_cast<unsigned char>(text[begin]))) ++begin;
    while (end > begin && is_space(static_cast<unsigned char>(text[end - 1]))) --end;
    return text.substr(begin, end - begin);
}

bool equals_ignore_case(std::string_view value, std::string_view expected) noexcept {
    value = trim(value);
    if (value.size() != expected.size()) return false;
    for (std::size_t i = 0; i < expected.size(); ++i) {
        if (lower_ascii(value[i]) != expected[i]) return false;
    }
    return true;
}

// Legacy names gumbo keeps but HTML folds into another element.
std::string_view rename_tag(std::string_view name) noexcept {
    if (name_is(name, "image")) return "img";
    if (name_is(name, "keygen")) return "input";
    if (name_is(name, "isindex")) return "input";
    if (name_is(name, "selectedcontent")) return "option";
    return name;
}

// These views never escape parse_document. Gumbo's tag table and the input
// outlive the plan. Only mixed-case custom names need separate stable storage.
std::string_view tag_name(const GumboElement& element, std::deque<std::string>& folded) {
    if (element.tag != GUMBO_TAG_UNKNOWN) {
        const char* normalized = gumbo_normalized_tagname(element.tag);
        if (normalized && *normalized) return normalized;
    }
    std::string_view original;
    if (element.original_tag.data && element.original_tag.length > 0) {
        GumboStringPiece piece = element.original_tag;
        gumbo_tag_from_original_text(&piece);
        if (piece.data && piece.length > 0) original = std::string_view(piece.data, piece.length);
    }
    if (original.empty()) return "span";
    if (original.find_first_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ") == original.npos) return original;
    auto& name = folded.emplace_back(original);
    std::transform(name.begin(), name.end(), name.begin(), lower_ascii);
    return name;
}

bool is_void(std::string_view name) noexcept {
    switch (name.size()) {
        case 2: return name == "br" || name == "hr";
        case 3: return name == "img" || name == "col" || name == "wbr";
        case 4: return name == "meta" || name == "link" || name == "area" || name == "base";
        case 5: return name == "input" || name == "embed" || name == "track" || name == "param";
        case 6: return name == "source";
        case 7: return name == "keygen";
        default: return false;
    }
}

// Pre-pass that refuses absurd raw nesting before gumbo allocates anything.
// Approximate and conservative: it only rejects, never changes the parse.
bool nesting_ok(std::string_view html) {
    static constexpr std::string_view void_tags[] = {
        "area", "base", "basefont", "bgsound", "br",   "col",  "embed", "frame", "hr",   "img",
        "input", "isindex", "keygen", "link", "meta", "param", "source", "track", "wbr"};
    const auto is_void_tag = [](std::string_view name) {
        for (std::string_view tag : void_tags) {
            if (tag.size() != name.size()) continue;
            bool matches = true;
            for (std::size_t i = 0; i < tag.size(); ++i) {
                if (lower_ascii(name[i]) != tag[i]) {
                    matches = false;
                    break;
                }
            }
            if (matches) return true;
        }
        return false;
    };

    std::size_t depth = 0;
    std::size_t tags = 0;
    std::size_t i = 0;
    const std::size_t n = html.size();
    while (i < n) {
        if (html[i] != '<') {
            ++i;
            continue;
        }
        if (i + 1 >= n) break;
        const char lead = html[i + 1];
        if (lead == '!') {
            if (i + 3 < n && html[i + 2] == '-' && html[i + 3] == '-') {
                const std::size_t end = html.find("-->", i + 4);
                if (end == std::string_view::npos) return true;
                i = end + 3;
            } else {
                const std::size_t end = html.find('>', i + 2);
                if (end == std::string_view::npos) return true;
                i = end + 1;
            }
            continue;
        }
        if (lead == '?') {
            const std::size_t end = html.find('>', i + 2);
            if (end == std::string_view::npos) return true;
            i = end + 1;
            continue;
        }
        const bool closing = lead == '/';
        std::size_t j = i + (closing ? 2u : 1u);
        if (j >= n || !ascii_alpha(static_cast<unsigned char>(html[j]))) {
            ++i;
            continue;
        }
        const std::size_t name_begin = j;
        while (j < n) {
            const unsigned char ch = static_cast<unsigned char>(html[j]);
            if (!ascii_alpha(ch) && !ascii_digit(ch) && ch != '-' && ch != '_' && ch != ':') break;
            ++j;
        }
        const std::string_view name = html.substr(name_begin, j - name_begin);
        bool self_closing = false;
        bool closed = false;
        while (j < n) {
            const char ch = html[j];
            if (ch == '"' || ch == '\'') {
                ++j;
                while (j < n && html[j] != ch) ++j;
                if (j < n) ++j;
                continue;
            }
            if (ch == '>') {
                std::size_t k = j;
                while (k > name_begin && is_space(static_cast<unsigned char>(html[k - 1]))) --k;
                self_closing = k > name_begin && html[k - 1] == '/';
                closed = true;
                ++j;
                break;
            }
            ++j;
        }
        if (!closed) return true;
        i = j;
        if (++tags > max_tags) return false;
        if (closing) {
            if (depth > 0) --depth;
        } else if (!self_closing && !is_void_tag(name)) {
            ++depth;
            if (depth > max_scan_nesting) return false;
        }
    }
    return true;
}

// RFC 8259 string. Control characters are escaped so the script host always
// receives JSON it can parse.
void json_string(MarkupWriter& out, std::string_view value) {
    static constexpr char hex[] = "0123456789abcdef";
    out.raw('"');
    for (std::size_t i = 0; i < value.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(value[i]);
        switch (c) {
            case '"': out.raw("\\\""); continue;
            case '\\': out.raw("\\\\"); continue;
            case '\n': out.raw("\\n"); continue;
            case '\r': out.raw("\\r"); continue;
            case '\t': out.raw("\\t"); continue;
            case '\b': out.raw("\\b"); continue;
            case '\f': out.raw("\\f"); continue;
            default: break;
        }
        if (c < 0x20 || c == 0x7F) {
            const char piece[6] = {'\\', 'u', '0', '0', hex[(c >> 4) & 0xF], hex[c & 0xF]};
            out.raw(std::string_view(piece, 6));
            continue;
        }
        out.raw(static_cast<char>(c));
    }
    out.raw('"');
}

// Attributes the renderer may pass to litehtml. Anything else would arrive as a
// selector hook, plugin hint or script surface a native view cannot honour.
bool kept_attribute(std::string_view name) noexcept {
    static constexpr std::string_view kept[] = {
        "id",              "class",          "style",          "title",           "lang",
        "dir",             "href",           "src",            "srcset",          "sizes",
        "alt",             "width",          "height",         "rel",             "target",
        "name",            "type",           "value",          "checked",         "disabled",
        "readonly",        "required",       "multiple",       "selected",        "placeholder",
        "maxlength",       "minlength",      "min",            "max",             "step",
        "pattern",         "accept",         "autocomplete",   "autofocus",       "rows",
        "cols",            "wrap",           "span",           "colspan",         "rowspan",
        "scope",           "headers",        "start",          "reversed",        "summary",
        "open",            "controls",       "loop",           "muted",           "poster",
        "preload",         "playsinline",    "autoplay",       "controlslist",    "crossorigin",
        "loading",         "decoding",       "referrerpolicy",  "allow",
        "allowfullscreen", "frameborder",    "scrolling",      "media",           "cite",
        "datetime",        "download",       "hreflang",       "method",          "action",
        "enctype",         "novalidate",     "for",            "form",            "list",
        "size",            "tabindex",       "hidden",         "role",            "aria-label",
        "aria-hidden",     "aria-expanded",  "aria-controls",  "aria-describedby", "aria-level",
        "aria-valuemin",   "aria-valuemax",  "aria-valuenow",  "aria-current",    "aria-labelledby",
        "contenteditable", "spellcheck",     "translate",      "draggable",       "accesskey",
        "usemap",          "ismap",          "bgcolor",        "color",           "default",
        "defer",           "async",          "charset",        "http-equiv",      "content",
        "viewbox",         "fill",           "stroke",         "d",
        "slot",            "part",           "exportparts",    "is"};
    for (std::string_view candidate : kept) {
        if (candidate == name) return true;
    }
    return false;
}

bool is_event_attribute(std::string_view name) noexcept {
    return name.size() > 2 && lower_ascii(name[0]) == 'o' && lower_ascii(name[1]) == 'n';
}

// UTF-8 validation. Gumbo passes invalid sequences through; text keeps them (they
// are bytes of the original page, not syntax), but a name that is not plain ASCII
// is dropped rather than handed to litehtml as a tag or attribute.
bool valid_utf8(std::string_view text) noexcept {
    std::size_t i = 0;
    while (i < text.size()) {
        const auto c = static_cast<unsigned char>(text[i]);
        std::size_t length = 0;
        unsigned minimum = 0;
        if (c < 0x80) {
            ++i;
            continue;
        } else if ((c & 0xE0) == 0xC0) {
            length = 2;
            minimum = 0x80;
        } else if ((c & 0xF0) == 0xE0) {
            length = 3;
            minimum = 0x800;
        } else if ((c & 0xF8) == 0xF0) {
            length = 4;
            minimum = 0x10000;
        } else {
            return false;
        }
        if (i + length > text.size()) return false;
        unsigned code = c & (0x7F >> length);
        for (std::size_t k = 1; k < length; ++k) {
            const auto next = static_cast<unsigned char>(text[i + k]);
            if ((next & 0xC0) != 0x80) return false;
            code = (code << 6) | (next & 0x3F);
        }
        if (code < minimum || code > 0x10FFFF || (code >= 0xD800 && code <= 0xDFFF)) return false;
        i += length;
    }
    return true;
}

bool ascii_name(std::string_view name) noexcept {
    if (name.empty()) return false;
    for (char ch : name) {
        const auto c = static_cast<unsigned char>(ch);
        if (!ascii_alpha(c) && !ascii_digit(c) && c != '-' && c != '.' && c != '_' && c != ':') return false;
    }
    return true;
}

// Only decoded SVG roots need this pair of strings.
struct InlineVector {
    std::string key, style;
};

// A planned node. The plan is in document order with `parent` pointing at an
// earlier entry, so every walk here is one forward pass. `Close` entries carry
// no node, no id, and only end the element they are matched to.
struct Entry {
    const GumboNode* node = nullptr;
    std::size_t parent = no_entry;
    std::size_t match = no_entry;  // Element: its Close entry. Close: its Element.
    std::string_view name;
    std::unique_ptr<InlineVector> image;
    unsigned id = 0;
    unsigned style_offset = 0;
    enum Kind : unsigned char { Element, Text, Comment, Close } kind = Element;
    bool executable = false;
};

std::string_view attribute_of(const GumboElement& element, const char* name) noexcept {
    const GumboAttribute* attribute = gumbo_get_attribute(&element.attributes, name);
    if (!attribute || !attribute->value) return {};
    return attribute->value;
}

std::string joined_text(const GumboNode* node, std::size_t limit = markup_limit) {
    std::string text;
    if (!node) return text;
    const GumboElement& element = node->v.element;
    for (unsigned int i = 0; i < element.children.length; ++i) {
        const auto* child = static_cast<const GumboNode*>(element.children.data[i]);
        if (!child) continue;
        if (child->type == GUMBO_NODE_TEXT || child->type == GUMBO_NODE_CDATA ||
            child->type == GUMBO_NODE_WHITESPACE) {
            const auto part = gumbo_text(child->v.text);
            if (part.size() > limit - text.size()) return {};
            text += part;
        }
    }
    return text;
}

bool script_runs(const GumboElement& element) {
    const std::string_view type = trim(attribute_of(element, "type"));
    if (equals_ignore_case(type, "module")) return true;
    if (gumbo_get_attribute(&element.attributes, "nomodule")) return false;
    return type.empty() || equals_ignore_case(type, "text/javascript") ||
           equals_ignore_case(type, "application/javascript") ||
           equals_ignore_case(type, "application/ecmascript") ||
           equals_ignore_case(type, "application/x-javascript") ||
           equals_ignore_case(type, "text/ecmascript");
}

bool script_available(const GumboElement& element) {
    if (!script_runs(element)) return false;
    if (gumbo_get_attribute(&element.attributes, "src")) return !trim(attribute_of(element, "src")).empty();
    std::size_t bytes = 0;
    bool nonempty = false;
    for (unsigned int i = 0; i < element.children.length; ++i) {
        const auto* child = static_cast<const GumboNode*>(element.children.data[i]);
        if (!child || (child->type != GUMBO_NODE_TEXT && child->type != GUMBO_NODE_CDATA &&
            child->type != GUMBO_NODE_WHITESPACE)) continue;
        const auto text = gumbo_text(child->v.text);
        bytes += text.size();
        if (bytes > script_source_limit) return false;
        if (!trim(text).empty()) nonempty = true;
    }
    return nonempty;
}

// Flat plan of a page: nodes, resources, title, base and whether it can execute.
struct Plan {
    std::deque<std::string> folded_names;
    std::vector<Entry> entries;
    std::vector<Resource> resources;
    std::string title;
    std::string base;
    std::string_view doctype;
    bool script_capable = false;
};

// Keep presentation markup understood by the math renderer. Embedded HTML,
// alternative annotation trees and executable elements stay out of the plan.
bool presentation_math(std::string_view name) {
    static constexpr std::string_view tags[] = {
        "math", "mi", "mo", "mn", "ms", "mtext", "mrow", "mspace", "mfrac", "msub", "msup", "msubsup",
        "munder", "mover", "munderover", "mmultiscripts", "mprescripts", "none", "msqrt", "mroot", "mstyle",
        "merror", "mpadded", "mphantom", "mfenced", "menclose", "mtable", "mtr", "mtd", "maction", "semantics"};
    for (auto tag : tags) if (tag == name) return true;
    return false;
}

// Iterative pre-order walk emitting open, text and close entries. Only the
// SVG root survives as an inert replaced element. Each close remembers its
// element, so both renderer and JSON writer need no lookup stack.
bool build_plan(const GumboNode* root, Plan& plan) {
    struct Frame {
        const GumboNode* node;
        std::size_t entry;
        std::size_t depth;
        unsigned int next;
    };
    std::vector<Frame> frames;
    Entry html;
    html.node = root;
    html.id = 1;
    html.name = tag_name(root->v.element, plan.folded_names);
    plan.entries.push_back(std::move(html));
    frames.push_back(Frame{root, 0, 1, 0});
    std::size_t nodes = 1;
    std::size_t elements = 1;
    unsigned next_id = 2;
    const auto append = [&plan](Entry entry) {
        plan.entries.push_back(std::move(entry));
        return plan.entries.size() - 1;
    };
    while (!frames.empty()) {
        Frame& frame = frames.back();
        const GumboElement& element = frame.node->v.element;
        if (frame.next < element.children.length) {
            const auto* child = static_cast<const GumboNode*>(element.children.data[frame.next]);
            ++frame.next;
            if (!child) continue;
            if (++nodes > max_nodes) return false;
            if (frames.size() + 1 > max_depth) return false;
            switch (child->type) {
                case GUMBO_NODE_ELEMENT:
                case GUMBO_NODE_TEMPLATE: {
                    const bool svg = child->v.element.tag_namespace == GUMBO_NAMESPACE_SVG && child->v.element.tag == GUMBO_TAG_SVG;
                    const bool math = child->v.element.tag_namespace == GUMBO_NAMESPACE_MATHML;
                    if (element.tag_namespace == GUMBO_NAMESPACE_MATHML && !math) continue;
                    if (!svg && !math && child->v.element.tag_namespace != GUMBO_NAMESPACE_HTML) continue;
                    if (child->v.element.tag == GUMBO_TAG_NOSCRIPT) continue;
                    Entry entry;
                    entry.kind = Entry::Element;
                    entry.node = child;
                    entry.parent = frame.entry;
                    entry.id = next_id++;
                    entry.name = tag_name(child->v.element, plan.folded_names);
                    if (!ascii_name(entry.name) || (math && !presentation_math(entry.name))) continue;
                    // Each element accounts for both an open and a close entry.
                    if (++elements > max_nodes / 2) return false;
                    const std::size_t index = append(std::move(entry));
                    const std::size_t depth = frames.size();
                    const bool inert = svg || child->type == GUMBO_NODE_TEMPLATE;
                    frames.push_back(Frame{child, index, depth, inert ? child->v.element.children.length : 0});
                    break;
                }
                case GUMBO_NODE_COMMENT:
                case GUMBO_NODE_TEXT:
                case GUMBO_NODE_CDATA:
                case GUMBO_NODE_WHITESPACE: {
                    Entry entry;
                    entry.kind = child->type == GUMBO_NODE_COMMENT ? Entry::Comment : Entry::Text;
                    entry.node = child;
                    entry.parent = frame.entry;
                    entry.id = next_id++;
                    append(std::move(entry));
                    break;
                }
                default:
                    break;
            }
            continue;
        }
        const std::size_t entry = frame.entry;
        const std::size_t depth = frame.depth;
        frames.pop_back();
        if (depth == 0) continue;
        Entry close;
        close.kind = Entry::Close;
        close.match = entry;
        const std::size_t close_index = append(std::move(close));
        plan.entries[entry].match = close_index;
    }
    return !plan.entries.empty();
}

bool vector_paint(std::string_view key) {
    constexpr std::string_view paint = " color fill stroke fill-color stroke-color fill-opacity stroke-opacity "
        "fill-rule stroke-width stroke-linecap stroke-linejoin stroke-miterlimit stroke-dasharray stroke-dashoffset "
        "paint-order stroke-align shape-rendering fill-position fill-size fill-repeat fill-origin "
        "stroke-position stroke-size stroke-repeat stroke-origin fill-image stroke-image ";
    return !key.empty() && key.find(' ') == key.npos && paint.find(" " + std::string(key) + " ") != paint.npos;
}

// Keep sizing, positioning and non-URL paint in the page cascade. A passive
// image must never introduce a new network request from inline XML.
std::string vector_layout(std::string_view style) {
    constexpr std::string_view allowed = " display visibility width height min-width min-height max-width max-height "
        "margin margin-left margin-right margin-top margin-bottom padding padding-left padding-right padding-top "
        "padding-bottom position top left bottom right vertical-align float flex flex-grow flex-shrink flex-basis "
        "align-self justify-self box-sizing overflow z-index ";
    std::string result;
    while (!style.empty()) {
        const auto end = style.find(';');
        const auto declaration = style.substr(0,end);
        const auto colon = declaration.find(':');
        if (colon != declaration.npos) {
            std::string key(trim(declaration.substr(0,colon)));
            std::transform(key.begin(),key.end(),key.begin(),lower_ascii);
            const auto value = trim(declaration.substr(colon+1));
            if (!key.empty() && key.find(' ') == key.npos && allowed.find(" "+key+" ") != allowed.npos &&
                value.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789 .%+-!\t") == value.npos)
                result += key + ":" + std::string(value) + ";";
            else if (vector_paint(key) && value.size() <= 1024 && value.find_first_not_of(
                "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789 .%+-!\t,#()/") == value.npos) {
                std::string token(value);
                std::transform(token.begin(),token.end(),token.begin(),lower_ascii);
                if (token.find("url(") == token.npos && token.find("var(") == token.npos &&
                    token.find("attr(") == token.npos && token.find("/*") == token.npos)
                    result += key + ":" + std::string(value) + ";";
            }
        }
        if (end == style.npos) break;
        style.remove_prefix(end+1);
    }
    return result;
}

// Title, base, resources and whether anything can execute. Order is page order:
// external and inline scripts stay interleaved and duplicates are kept. Values
// are the exact decoded src/href, unresolved, with no network access.
bool classify(Plan& plan, std::string_view html, Document& document, std::stop_token cancel) {
    std::size_t resources = 0;
    // Reserve room for code and styles even when they follow a gallery.
    // Preserve the original resource order, including duplicate scripts.
    std::size_t optional_slots = max_resources;
    const auto sheet = [](const GumboElement& el) {
        return stylesheet_link(attribute_of(el, "rel")) && stylesheet_type(attribute_of(el, "type")) &&
               !gumbo_get_attribute(&el.attributes, "disabled") && !trim(attribute_of(el, "href")).empty();
    };
    for (const auto& entry : plan.entries) {
        if (!optional_slots) break;
        if (entry.kind != Entry::Element) continue;
        const auto& el = entry.node->v.element;
        if ((entry.name == "script" && script_available(el)) || (entry.name == "link" && sheet(el))) --optional_slots;
    }
    std::size_t pixels = 0, attempts = 0;
    std::size_t inline_svg_bytes = 256 * 1024;
    for (Entry& entry : plan.entries) {
        if (cancel.stop_requested()) return false;
        if (entry.kind != Entry::Element) continue;
        const GumboElement& element = entry.node->v.element;
        const std::string_view tag = entry.name;
        if (tag == "template") continue;
        if (element.tag_namespace == GUMBO_NAMESPACE_MATHML) continue;
        if (!valid_utf8(tag)) continue;
        if (element.tag_namespace == GUMBO_NAMESPACE_SVG) {
            if (!optional_slots || resources >= max_resources || attempts++ >= max_resources || pixels >= image_budget) continue;
            const auto begin = static_cast<std::size_t>(element.start_pos.offset);
            const auto end = static_cast<std::size_t>(element.end_pos.offset) + element.original_end_tag.length;
            if (!element.original_end_tag.length || begin >= end || end > html.size()) continue;
            const auto remaining = image_budget - pixels;
            const auto edge = std::min(1024u, static_cast<unsigned>(std::sqrt(remaining / 4.0)));
            auto source = html.substr(begin,end-begin);
            std::string normalized;
            // HTML permits a bare hidden flag; the passive XML decoder requires a value.
            if (auto* hidden = gumbo_get_attribute(&element.attributes,"hidden"); hidden &&
                (!hidden->original_value.length || hidden->original_value.data == hidden->original_name.data)) {
                const auto pos = static_cast<std::size_t>(hidden->name_start.offset) + hidden->original_name.length;
                if (pos < begin || pos >= end || source.size() > (1u << 20)) continue;
                normalized = source;
                normalized.insert(pos-begin,"=\"\"");
                source = normalized;
            }
            auto raster = decode_image({reinterpret_cast<const unsigned char*>(source.data()), source.size()}, edge, remaining,
                                       &inline_svg_bytes);
            if (cancel.stop_requested()) return false;
            if (raster.pixels.empty()) continue;
            pixels += raster.pixels.size();
            entry.image = std::make_unique<InlineVector>();
            entry.image->key = "sbl-svg:" + std::to_string(entry.id);
            entry.image->style = vector_layout(attribute_of(element,"style"));
            document.inline_images.emplace(entry.image->key, std::move(raster));
            plan.resources.push_back({Resource::Image, entry.image->key});
            --optional_slots;
            ++resources;
            continue;
        }
        for (unsigned int a = 0; a < element.attributes.length; ++a) {
            const auto* attribute = static_cast<const GumboAttribute*>(element.attributes.data[a]);
            if (attribute && attribute->name && is_event_attribute(attribute->name)) {
                plan.script_capable = true;
            }
        }
        const auto push = [&plan, &resources, &optional_slots](Resource::Kind kind, std::string value) {
            if (resources >= max_resources) return;
            if (kind == Resource::Image || kind == Resource::Frame) {
                if (!optional_slots) return;
                --optional_slots;
            }
            ++resources;
            plan.resources.push_back(Resource{kind, std::move(value)});
        };
        // Disclosure activation uses the same cancellable DOM click path on
        // pages with and without authored scripts.
        if (name_is(tag, "details")) plan.script_capable = true;
        if (name_is(tag, "script")) {
            if (resources >= max_resources || !script_available(element)) continue;
            plan.script_capable = true;
            entry.executable = true;
            const bool module = equals_ignore_case(trim(attribute_of(element, "type")), "module");
            const auto before = plan.resources.size();
            const std::string_view src = trim(attribute_of(element, "src"));
            if (src.empty()) {
                auto code = joined_text(entry.node, script_source_limit);
                if (!code.empty()) push(module ? Resource::Module : Resource::Inline, std::move(code));
            } else push(module ? Resource::ModuleFile : Resource::ScriptFile, std::string(src));
            if (plan.resources.size() != before)
                plan.resources.back().include_credentials = equals_ignore_case(attribute_of(element,"crossorigin"),"use-credentials");
        } else if (name_is(tag, "link")) {
            if (!sheet(element)) continue;
            push(Resource::Style, std::string(trim(attribute_of(element, "href"))));
        } else if (name_is(tag, "img") ||
                   (name_is(tag, "input") && equals_ignore_case(attribute_of(element, "type"), "image"))) {
            const std::string_view src = trim(attribute_of(element, "src"));
            if (src.empty()) continue;
            push(Resource::Image, std::string(src));
        } else if (name_is(tag, "iframe")) {
            const std::string_view src = trim(attribute_of(element, "src"));
            if (src.empty()) continue;
            push(Resource::Frame, std::string(src));
        } else if (name_is(tag, "base")) {
            if (plan.base.empty()) plan.base.assign(trim(attribute_of(element, "href")));
        } else if (name_is(tag, "title")) {
            if (plan.title.empty()) plan.title = joined_text(entry.node);
        }
    }
    return true;
}

// Renderable markup: same element tree litehtml will lay out, with scripts and
// other non-renderable elements dropped whole, entities escaped, inline styles
// kept, and controls intact. Script-capable pages tag every element with its id,
// and page-supplied data-sbl is always discarded so no id appears twice.
bool vector_attribute(std::string_view name) {
    return name == "width" || name == "height" || name == "class" || name == "id" || name == "hidden" ||
           name == "title" || name == "role" || name == "aria-label" || name == "aria-hidden" ||
           name == "fill" || name == "stroke" || name == "color" || name == "fill-rule" || name == "stroke-width" ||
           name == "fill-opacity" || name == "stroke-opacity" || name == "stroke-linecap" || name == "stroke-linejoin" ||
           name == "stroke-miterlimit" || name == "stroke-dasharray" || name == "stroke-dashoffset" ||
           name == "paint-order" || name == "shape-rendering";
}

bool math_attribute(std::string_view name) {
    return name == "id" || name == "class" || name == "style" || name == "display" || name == "mathvariant" ||
           name == "dir" || name == "lang" || name == "title" || name == "role" || name == "hidden" ||
           name == "rowspan" || name == "colspan" || name.starts_with("aria-") || name.starts_with("data-");
}

bool render(Plan& plan, bool ids, std::string& markup) {
    MarkupWriter out;
    out.raw(plan.doctype);
    for (std::size_t i = 0; i < plan.entries.size(); ++i) {
        Entry& entry = plan.entries[i];
        if (entry.kind == Entry::Comment) continue;
        if (entry.kind == Entry::Text) {
            const auto body = gumbo_text(entry.node->v.text);
            if (plan.entries[entry.parent].name == "style") {
                entry.style_offset = static_cast<unsigned>(out.size());
                out.raw(body);
            } else out.escaped(body);
            if (out.failed()) return false;
            continue;
        }
        if (entry.kind == Entry::Close) {
            const Entry& open = plan.entries[entry.match];
            const std::string_view name = open.name;
            if (is_void(name)) continue;
            out.raw("</");
            out.raw(rename_tag(name));
            out.raw('>');
            if (out.failed()) return false;
            continue;
        }
        const GumboElement& element = entry.node->v.element;
        const std::string_view tag = rename_tag(entry.name);
        if (!ascii_name(tag)) continue;  // not a tag litehtml can lay out
        if (name_is(tag, "script") || name_is(tag, "noscript") || name_is(tag, "template") ||
            (element.tag_namespace == GUMBO_NAMESPACE_SVG && !entry.image)) {
            i = entry.match;
            continue;
        }
        out.raw('<');
        out.raw(tag);
        if (entry.image) {
            out.raw(" data-vector=\"");
            out.raw(entry.image->key);
            out.raw('"');
            if (!entry.image->style.empty()) {
                out.raw(" style=\"");
                out.attribute(entry.image->style);
                out.raw('"');
            }
        }
        if (ids || tag == "input" || tag == "textarea" || tag == "select" || tag == "button" || tag == "form") {
            out.raw(" data-sbl=\"");
            out.number(entry.id);
            out.raw('"');
        }
        for (unsigned int a = 0; a < element.attributes.length; ++a) {
            const auto* attribute = static_cast<const GumboAttribute*>(element.attributes.data[a]);
            if (!attribute || !attribute->name || !attribute->value) continue;
            const std::string_view name(attribute->name);
            if (entry.image && !vector_attribute(name)) continue;
            if (is_event_attribute(name) || name_is(name, "data-sbl") || name_is(name, "data-sbl-empty") ||
                name_is(name, "data-sbl-control")) continue;
            if (element.tag_namespace == GUMBO_NAMESPACE_MATHML) {
                if (!math_attribute(name)) continue;
            } else if (!entry.image && tag.find('-') == tag.npos && !kept_attribute(name) &&
                       !name.starts_with("data-") && !name.starts_with("aria-")) continue;
            if (!ascii_name(name)) continue;
            if (name.size() > max_attribute_length) continue;
            const std::string_view value(attribute->value);
            if (value.size() > max_attribute_length) continue;
            out.raw(' ');
            out.raw(name);
            out.raw("=\"");
            out.attribute(value);
            out.raw('"');
            if (out.failed()) return false;
        }
        out.raw('>');
        if (out.failed()) return false;
    }
    if (out.failed() || out.size() == 0) return false;
    markup = out.take();
    return true;
}

// Compare the exact serialized attributes, including their order. Offsets
// survive buffer growth and a collision simply evicts an older dictionary.
struct AttributeIndex {
    struct Entry { unsigned offset, length, id; };
    std::array<Entry, 512> table{};
    std::size_t saved = 0;

    void compact(MarkupWriter& out, std::size_t start, unsigned id) {
        const auto bytes = out.view().substr(start);
        if (bytes.size() <= 5) return; // Empty or shorter than a five-digit reference.
        auto& hit = table[std::hash<std::string_view>{}(bytes) % table.size()];
        if (hit.length == bytes.size() && out.view().substr(hit.offset, hit.length) == bytes) {
            const auto end = out.size();
            out.truncate(start);
            out.number(hit.id);
            saved += end - out.size();
        } else {
            hit = {static_cast<unsigned>(start), static_cast<unsigned>(bytes.size()), id};
        }
    }
};

// Document-order rows follow Script::start's format. Executable script
// bodies are owned by the loader and never duplicated in the DOM rows.
bool json(const Plan& plan, Document& document, std::string_view html, bool inert_data = true) {
    MarkupWriter out;
    AttributeIndex attributes;
    std::size_t source_bytes = 0;
    // Keep hydration data and templates outside QuickJS until first use.
    // If these optional rows would crowd out page content, retry without them.
    std::size_t remaining = inert_data ? script_source_limit : 0;
    std::size_t map_bytes = import_map_bytes;
    bool after_base = false, after_module = false;
    out.raw('[');
    bool first_entry = true;
    for (std::size_t i = 0; i < plan.entries.size(); ++i) {
        const Entry& entry = plan.entries[i];
        if (entry.kind == Entry::Close) continue;
        const bool comment = entry.kind == Entry::Comment;
        const bool text = entry.kind == Entry::Text || comment;
        const std::string_view tag = comment ? "#comment" : text ? "#text" : rename_tag(entry.name);
        if (tag == "base" && !trim(attribute_of(entry.node->v.element,"href")).empty()) after_base = true;
        if (tag == "script" && entry.executable && equals_ignore_case(attribute_of(entry.node->v.element,"type"),"module"))
            after_module = true;
        // An empty parser element has not started. It can acquire text or
        // a src later without taking a position in the initial script list.
        const bool empty_script = tag == "script" && !entry.executable &&
            !entry.node->v.element.children.length && !gumbo_get_attribute(&entry.node->v.element.attributes,"src");
        unsigned source = 0;
        if (comment) {
            const auto length = std::strlen(entry.node->v.text.text);
            if (!remaining || length > std::min(remaining,max_attribute_length)) continue;
            remaining -= length;
        } else if (tag == "template" || (tag == "script" && !entry.executable && !empty_script)) {
            const auto& el = entry.node->v.element;
            const auto type = attribute_of(el,"type");
            const bool map = tag == "script" && equals_ignore_case(type,"importmap") && !after_module &&
                !gumbo_get_attribute(&el.attributes,"src") && document.import_maps.size() < import_map_count;
            if (!map && (!remaining || (tag == "script" && (!equals_ignore_case(type,"application/json") &&
                !equals_ignore_case(type,"application/ld+json"))))) { i = entry.match; continue; }
            const auto begin = static_cast<std::size_t>(el.start_pos.offset) + el.original_tag.length;
            const auto end = static_cast<std::size_t>(el.end_pos.offset);
            auto& budget = map ? map_bytes : remaining;
            if (begin > end || end > html.size() || end-begin > budget) { i = entry.match; continue; }
            if (end-begin > markup_limit - source_bytes) return false;
            source_bytes += end-begin;
            budget -= end-begin;
            document.dom_sources.push_back({std::string(html.substr(begin,end-begin))});
            source = static_cast<unsigned>(document.dom_sources.size());
            if (map) document.import_maps.push_back({source,after_base});
        } else if (tag == "svg" && !entry.image) { i = entry.match; continue; }
        if (!valid_utf8(tag)) continue;  // mirrors the renderer: the element is not kept
        if (!first_entry) out.raw(',');
        first_entry = false;
        out.raw('[');
        out.number(entry.id);
        out.raw(',');
        out.number(entry.parent == no_entry ? 0 : plan.entries[entry.parent].id);
        out.raw(',');
        json_string(out, tag);
        out.raw(',');
        if (text) {
            out.raw("{},");
            const auto body = gumbo_text(entry.node->v.text);
            // A single non-Latin character can widen an entire sheet to
            // UTF-16 in the script heap. Keep uninspectable sheets in UTF-8.
            if (!comment && body.size() > inspected_sheet_limit && plan.entries[entry.parent].name == "style") {
                if (body.size() > markup_limit - source_bytes) return false;
                source_bytes += body.size();
                document.dom_sources.push_back({{},entry.style_offset,body.size()});
                out.number(static_cast<unsigned>(document.dom_sources.size()));
            } else json_string(out, body);
        } else {
            const auto start = out.size();
            out.raw('{');
            bool first = true;
            const GumboElement& element = entry.node->v.element;
            if (entry.image) {
                out.raw("\"data-vector\":");
                json_string(out, entry.image->key);
                if (!entry.image->style.empty()) {
                    out.raw(",\"style\":");
                    json_string(out,entry.image->style);
                }
                first = false;
            }
            for (unsigned int a = 0; a < element.attributes.length; ++a) {
                const auto* attribute =
                    static_cast<const GumboAttribute*>(element.attributes.data[a]);
                if (!attribute || !attribute->name || !attribute->value) continue;
                const std::string_view name(attribute->name);
                if (entry.image && !vector_attribute(name)) continue;
                if (element.tag_namespace == GUMBO_NAMESPACE_MATHML && !math_attribute(name)) continue;
                if (name_is(name, "data-sbl") || name_is(name, "data-sbl-empty") || name_is(name, "data-sbl-control")) continue;
                if (!ascii_name(name) || name.size() > max_attribute_length) continue;
                if (std::strlen(attribute->value) > max_attribute_length) continue;
                if (!first) out.raw(',');
                first = false;
                json_string(out, name);
                out.raw(':');
                json_string(out, attribute->value);
                if (out.failed()) return false;
            }
            out.raw('}');
            if (out.failed()) return false;
            if (!first && element.tag_namespace == GUMBO_NAMESPACE_HTML)
                attributes.compact(out, start, entry.id);
            out.raw(',');
            if (empty_script) out.raw("null");
            else if (source) out.number(source);
            else out.raw("\"\"");
            if (i == 0 && !plan.doctype.empty()) {
                out.raw(',');
                json_string(out, plan.doctype);
            } else if (element.tag_namespace != GUMBO_NAMESPACE_HTML) {
                out.raw(',');
                out.number(element.tag_namespace == GUMBO_NAMESPACE_SVG ? 1 : 2);
            }
        }
        out.raw(']');
        // Keep attributes and tree position for document.currentScript. The
        // loader already owns the source, which never enters the DOM rows.
        if (entry.executable || source) i = entry.match;
        if (out.failed()) return false;
    }
    out.raw(']');
    if (out.failed() || out.size() == 0) return false;
    // Compression must not relax the decoded document budget.
    if (out.size() + attributes.saved > markup_limit - source_bytes) return false;
    document.nodes = out.take();
    return true;
}

// Structural markup is balanced by construction: every element opens, its
// children follow, and the close entry that ends it is appended in the same
// order, so rendering is a single forward pass with no lookup stack.

}  // namespace

std::string parse_dom_html(std::string_view html, std::string_view context, unsigned namespace_id) {
    if (html.size() > markup_limit || context.size() > max_attribute_length || !nesting_ok(html)) return {};
    auto tag = context.empty() ? GUMBO_TAG_LAST : gumbo_tagn_enum(context.data(), static_cast<unsigned>(context.size()));
    if (tag == GUMBO_TAG_UNKNOWN) tag = GUMBO_TAG_DIV;
    const auto ns = namespace_id == 1 ? GUMBO_NAMESPACE_SVG : namespace_id == 2 ? GUMBO_NAMESPACE_MATHML : GUMBO_NAMESPACE_HTML;
    GumboTree tree(html.size(),tag,ns);
    auto* output = tree.parse(html, GumboTree::BorrowRawText);
    if (!output || !output->root) return {};

    // No resource classification or live document IDs. An iterative walk
    // streams [depth, tag, attributes or text, optional namespace] in order.
    // A fragment's synthetic html wrapper belongs only to the parser.
    struct Frame { const GumboVector* children; unsigned next; };
    std::vector<Frame> stack{{context.empty() ? &output->document->v.document.children :
                                               &output->root->v.element.children,0}};
    std::deque<std::string> names;
    MarkupWriter out;
    std::size_t count = 0;
    out.raw('[');
    while (!stack.empty()) {
        auto& frame = stack.back();
        if (frame.next == frame.children->length) { stack.pop_back(); continue; }
        const auto* child = static_cast<const GumboNode*>(frame.children->data[frame.next++]);
        if (!child) continue;
        if (stack.size() > max_depth || ++count > max_nodes || out.failed()) return {};
        if (count > 1) out.raw(',');
        out.raw('[');
        out.number(static_cast<unsigned>(stack.size()-1));
        out.raw(',');
        if (child->type == GUMBO_NODE_ELEMENT || child->type == GUMBO_NODE_TEMPLATE) {
            const auto& el = child->v.element;
            auto name = tag_name(el,names);
            if (el.tag_namespace == GUMBO_NAMESPACE_SVG) {
                GumboStringPiece piece{name.data(),name.size()};
                if (auto* mixed = gumbo_normalize_svg_tagname(&piece)) name = mixed;
            }
            json_string(out,ascii_name(name) ? name : "span");
            out.raw(",{");
            bool first = true;
            for (unsigned i = 0; i < el.attributes.length; ++i) {
                const auto* a = static_cast<const GumboAttribute*>(el.attributes.data[i]);
                if (!a || !a->name || !a->value) continue;
                const std::string_view key(a->name), value(a->value);
                if (key.size() > max_attribute_length || value.size() > max_attribute_length ||
                    key == "data-sbl" || key == "data-sbl-empty" || key == "data-sbl-control" || !valid_utf8(key)) continue;
                if (!first) out.raw(',');
                first = false;
                const char* prefix = a->attr_namespace == GUMBO_ATTR_NAMESPACE_XLINK ? "xlink:" :
                    a->attr_namespace == GUMBO_ATTR_NAMESPACE_XML ? "xml:" :
                    a->attr_namespace == GUMBO_ATTR_NAMESPACE_XMLNS && key != "xmlns" ? "xmlns:" : nullptr;
                if (prefix) json_string(out,std::string(prefix) + a->name);
                else json_string(out,key);
                out.raw(':');
                json_string(out,value);
            }
            out.raw('}');
            if (el.tag_namespace != GUMBO_NAMESPACE_HTML) {
                out.raw(',');
                out.number(el.tag_namespace == GUMBO_NAMESPACE_SVG ? 1 : 2);
            }
            if (el.children.length) stack.push_back({&el.children,0});
        } else {
            out.raw(child->type == GUMBO_NODE_COMMENT ? "\"#comment\"," : "\"#text\",");
            json_string(out,gumbo_text(child->v.text));
        }
        out.raw(']');
    }
    out.raw(']');
    return out.take();
}

Document parse_document(std::string_view html, std::stop_token cancel) {
    Document document;
    if (cancel.stop_requested() || html.empty() || html.size() > document_limit) return document;
    if (!nesting_ok(html)) return document;

    GumboTree tree(html.size());
    auto* output = tree.parse(html, GumboTree::BorrowRawText);
    if (!output || !output->root) return document;

    Plan plan;
    // Reparse in the mode selected by the HTML parser. Only emit known
    // declarations so authored public and system identifiers are never copied.
    switch (output->document->v.document.doc_type_quirks_mode) {
        case GUMBO_DOCTYPE_NO_QUIRKS: plan.doctype = "<!doctype html>"; break;
        case GUMBO_DOCTYPE_LIMITED_QUIRKS:
            plan.doctype = "<!doctype html PUBLIC \"-//W3C//DTD XHTML 1.0 Transitional//EN\">";
            break;
        case GUMBO_DOCTYPE_QUIRKS: break;
    }
    if (!build_plan(output->root, plan)) return {};
    if (!classify(plan, html, document, cancel)) return {};

    // Controls need stable IDs during image reflow even without a script runtime.
    if (!render(plan, plan.script_capable, document.markup)) return {};
    if (document.markup.empty()) return {};

    document.title = std::move(plan.title);
    document.base = std::move(plan.base);
    document.resources = std::move(plan.resources);

    if (plan.script_capable && !json(plan, document, html)) {
        document.dom_sources.clear();
        document.import_maps.clear();
        if (!json(plan, document, html, false)) return {};
    }
    return document;
}

void Document::install_inline_images(PageData& data) {
    for (auto& [key, raster] : inline_images) {
        const auto bytes = raster.pixels.size();
        if (bytes <= image_budget && data.pixel_bytes <= image_budget - bytes &&
            data.images.try_emplace(key, std::move(raster)).second) data.pixel_bytes += bytes;
    }
    inline_images.clear();
}

bool Document::append_frame(std::string_view frame) {
    if (frame.empty() || markup.size() + frames.size() > markup_limit ||
        frame.size() > markup_limit - markup.size() - frames.size()) return false;
    frames.append(frame);
    return true;
}

bool Document::replace_markup(std::string html, std::span<const std::size_t> source_offsets) {
    if (html.empty() || html.size() > markup_limit || html == markup) return false;
    // A detached sheet or an untouched clone may still be read by script.
    // Keep just its original text if no copy survived this snapshot. Reuse
    // the markup again if a later snapshot puts it back into the document.
    for (std::size_t i = 0; i < dom_sources.size(); ++i) {
        auto& source = dom_sources[i];
        if (!source.length) continue;
        const auto next = i < source_offsets.size() ? source_offsets[i] : std::string::npos;
        if (next <= html.size() && std::string_view(html).substr(next, source.length) == source.view(markup)) {
            source.offset = next;
            if (!source.owned.empty()) std::string{}.swap(source.owned);
        } else if (source.offset != std::string::npos) {
            source.owned.assign(source.view(markup));
            source.offset = std::string::npos;
        }
    }
    // Keep the main document intact when an update leaves no room for frame articles.
    if (frames.size() > markup_limit - html.size()) std::string{}.swap(frames);
    markup = std::move(html);
    return true;
}

}  // namespace sbl
