#include "document.h"

#include <gumbo.h>

#include <cstddef>
#include <cstring>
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
constexpr std::size_t max_string = markup_limit;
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

// Known names point to Gumbo's static table. Custom names must survive vector moves.
struct Name {
    std::string_view view;
    std::string storage;
    std::string_view get() const { return storage.empty() ? view : std::string_view(storage); }
};

void set_name(Name& name, const GumboElement& element) {
    if (element.tag != GUMBO_TAG_UNKNOWN) {
        const char* normalized = gumbo_normalized_tagname(element.tag);
        if (normalized && *normalized) {
            name.view = normalized;
            return;
        }
    }
    std::string_view original;
    if (element.original_tag.data && element.original_tag.length > 0) {
        GumboStringPiece piece = element.original_tag;
        gumbo_tag_from_original_text(&piece);
        if (piece.data && piece.length > 0) original = std::string_view(piece.data, piece.length);
    }
    if (original.empty()) {
        name.view = "span";
        return;
    }
    name.storage.reserve(original.size());
    for (char ch : original) name.storage.push_back(lower_ascii(ch));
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

const GumboOptions& parser_options() noexcept {
    static const GumboOptions options = [] {
        GumboOptions value = kGumboDefaultOptions;
        value.max_errors = 0;
        value.stop_on_first_error = false;
        value.fragment_context = GUMBO_TAG_LAST;
        value.fragment_namespace = GUMBO_NAMESPACE_HTML;
        return value;
    }();
    return options;
}

// Post-order walk with an explicit stack. gumbo's own teardown recurses once per
// nesting level, so the tree is detached first; a document that slipped past the
// pre-pass cannot then overflow the stack while being released. The document node
// is emptied, never freed, because gumbo_destroy_output still owns it.
void release_tree(GumboNode* root) noexcept {
    const GumboOptions& options = parser_options();
    if (!options.deallocator) return;
    void* user = options.userdata;
    struct Frame {
        GumboNode* node;
        bool document;
        unsigned int next;
    };
    std::vector<Frame> stack;
    stack.push_back(Frame{root, root->type == GUMBO_NODE_DOCUMENT, 0});
    while (!stack.empty()) {
        Frame& frame = stack.back();
        GumboNode* node = frame.node;
        if (frame.document) {
            GumboDocument& doc = node->v.document;
            if (frame.next < doc.children.length) {
                auto* child = static_cast<GumboNode*>(doc.children.data[frame.next]);
                ++frame.next;
                if (child) stack.push_back(Frame{child, child->type == GUMBO_NODE_DOCUMENT, 0});
                continue;
            }
            options.deallocator(user, doc.children.data);
            doc.children.data = nullptr;
            doc.children.length = 0;
            doc.children.capacity = 0;
            stack.pop_back();
            continue;
        }
        const bool container = node->type == GUMBO_NODE_ELEMENT || node->type == GUMBO_NODE_TEMPLATE;
        if (container) {
            GumboElement& element = node->v.element;
            if (frame.next < element.children.length) {
                auto* child = static_cast<GumboNode*>(element.children.data[frame.next]);
                ++frame.next;
                if (child) stack.push_back(Frame{child, child->type == GUMBO_NODE_DOCUMENT, 0});
                continue;
            }
            for (unsigned int i = 0; i < element.attributes.length; ++i) {
                auto* attribute = static_cast<GumboAttribute*>(element.attributes.data[i]);
                if (!attribute) continue;
                options.deallocator(user, const_cast<char*>(attribute->name));
                options.deallocator(user, const_cast<char*>(attribute->value));
                options.deallocator(user, attribute);
            }
            options.deallocator(user, element.attributes.data);
            element.attributes.data = nullptr;
            element.attributes.length = 0;
            element.attributes.capacity = 0;
            options.deallocator(user, element.children.data);
            element.children.data = nullptr;
            element.children.length = 0;
            element.children.capacity = 0;
        } else if (node->type != GUMBO_NODE_DOCUMENT) {
            options.deallocator(user, const_cast<char*>(node->v.text.text));
            node->v.text.text = nullptr;
        }
        if (node->type != GUMBO_NODE_DOCUMENT) options.deallocator(user, node);
        stack.pop_back();
    }
}

struct OutputDeleter {
    void operator()(GumboOutput* output) const noexcept {
        if (!output) return;
        // The document owns the root, its sibling comments and the children vector.
        release_tree(output->document);
        gumbo_destroy_output(&parser_options(), output);
    }
};
using OutputPtr = std::unique_ptr<GumboOutput, OutputDeleter>;

// Bounded string writer. Every string in Document is produced through one of
// these, so an oversized result fails once, in one place.
class Text {
public:
    bool failed() const noexcept { return failed_; }
    std::size_t size() const noexcept { return size_; }
    const std::string& value() const noexcept { return out_; }
    std::string take() { return std::move(out_); }

    void raw(std::string_view text) {
        if (failed_ || text.empty()) return;
        if (text.size() > max_string || size_ + text.size() > max_string) {
            fail();
            return;
        }
        out_.append(text);
        size_ += text.size();
    }
    void raw(char c) {
        if (failed_) return;
        if (size_ + 1 > max_string) {
            fail();
            return;
        }
        out_.push_back(c);
        ++size_;
    }
    void number(unsigned value) {
        char digits[12];
        unsigned count = 0;
        do {
            digits[count++] = static_cast<char>('0' + value % 10);
            value /= 10;
        } while (value != 0);
        for (unsigned i = count; i > 0; --i) raw(digits[i - 1]);
    }

    // Text content: markup-significant characters become entities, control bytes
    // are dropped, and line breaks survive so <pre> keeps its shape.
    void escaped(std::string_view text) {
        for (char ch : text) {
            const unsigned char c = static_cast<unsigned char>(ch);
            switch (c) {
                case '&': raw("&amp;"); break;
                case '<': raw("&lt;"); break;
                case '>': raw("&gt;"); break;
                case '\r': break;
                case 0: break;
                case '\n':
                case '\t': raw(static_cast<char>(c)); break;
                default:
                    if (c < 0x20 || c == 0x7F) break;
                    raw(static_cast<char>(c));
                    break;
            }
            if (failed_) return;
        }
    }

    // Attribute values, always emitted inside double quotes.
    void attribute(std::string_view text) {
        for (char ch : text) {
            const unsigned char c = static_cast<unsigned char>(ch);
            switch (c) {
                case '&': raw("&amp;"); break;
                case '"': raw("&quot;"); break;
                case '<': raw("&lt;"); break;
                case '>': raw("&gt;"); break;
                case '\r': break;
                default:
                    if (c < 0x20 || c == 0x7F) break;
                    raw(static_cast<char>(c));
                    break;
            }
            if (failed_) return;
        }
    }

private:
    void fail() {
        failed_ = true;
        std::string().swap(out_);
        size_ = 0;
    }

    std::string out_;
    std::size_t size_ = 0;
    bool failed_ = false;
};

// RFC 8259 string. Control characters are escaped so the script host always
// receives JSON it can parse.
void json_string(Text& out, std::string_view value) {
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
        "preload",         "loading",        "decoding",       "referrerpolicy",  "allow",
        "allowfullscreen", "frameborder",    "scrolling",      "media",           "cite",
        "datetime",        "download",       "hreflang",       "method",          "action",
        "enctype",         "novalidate",     "for",            "form",            "list",
        "size",            "tabindex",       "hidden",         "role",            "aria-label",
        "aria-hidden",     "aria-expanded",  "aria-controls",  "aria-describedby", "aria-level",
        "aria-valuemin",   "aria-valuemax",  "aria-valuenow",  "aria-current",    "aria-labelledby",
        "contenteditable", "spellcheck",     "translate",      "draggable",       "accesskey",
        "usemap",          "ismap",          "bgcolor",        "color",           "default",
        "defer",           "async",          "charset",        "http-equiv",      "content",
        "viewbox",         "fill",           "stroke",         "d"};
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

// A planned node. The plan is in document order with `parent` pointing at an
// earlier entry, so every walk here is one forward pass. `Close` entries carry
// no node, no id, and only end the element they are matched to.
struct Entry {
    enum Kind { Element, Text, Close } kind = Element;
    const GumboNode* node = nullptr;
    std::size_t parent = no_entry;
    std::size_t match = no_entry;  // Element: its Close entry. Close: its Element.
    unsigned id = 0;
    unsigned parent_id = 0;
    Name name;  // empty for text
};

std::string_view attribute_of(const GumboElement& element, const char* name) noexcept {
    const GumboAttribute* attribute = gumbo_get_attribute(&element.attributes, name);
    if (!attribute || !attribute->value) return {};
    return attribute->value;
}

std::string joined_text(const GumboNode* node) {
    std::string text;
    if (!node) return text;
    const GumboElement& element = node->v.element;
    for (unsigned int i = 0; i < element.children.length; ++i) {
        const auto* child = static_cast<const GumboNode*>(element.children.data[i]);
        if (!child) continue;
        if (child->type == GUMBO_NODE_TEXT || child->type == GUMBO_NODE_CDATA ||
            child->type == GUMBO_NODE_WHITESPACE) {
            if (child->v.text.text) text += child->v.text.text;
        }
    }
    return text;
}

bool script_runs(const GumboElement& element) {
    const std::string_view type = trim(attribute_of(element, "type"));
    if (type.empty()) return true;
    return equals_ignore_case(type, "text/javascript") ||
           equals_ignore_case(type, "application/javascript") ||
           equals_ignore_case(type, "application/ecmascript") ||
           equals_ignore_case(type, "application/x-javascript") ||
           equals_ignore_case(type, "text/ecmascript");
}

// Flat plan of a page: nodes, resources, title, base and whether it can execute.
struct Plan {
    std::vector<Entry> entries;
    std::vector<Resource> resources;
    std::string title;
    std::string base;
    bool script_capable = false;
};

// Iterative pre-order walk emitting open, text and close entries. Comments,
// doctype, processing instructions and foreign (SVG/MathML) content are skipped
// with their subtree. Each element remembers its close entry, and each close its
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
    set_name(html.name, root->v.element);
    plan.entries.push_back(std::move(html));
    frames.push_back(Frame{root, 0, 1, 0});
    std::size_t nodes = 1;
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
                    if (child->v.element.tag_namespace != GUMBO_NAMESPACE_HTML) continue;
                    if (child->type == GUMBO_NODE_TEMPLATE || child->v.element.tag == GUMBO_TAG_NOSCRIPT) continue;
                    Entry entry;
                    entry.kind = Entry::Element;
                    entry.node = child;
                    entry.parent = frame.entry;
                    entry.id = next_id++;
                    entry.parent_id = frame.entry == no_entry ? 0 : plan.entries[frame.entry].id;
                    set_name(entry.name, child->v.element);
                    if (!ascii_name(entry.name.get())) continue;
                    const std::size_t index = append(std::move(entry));
                    const std::size_t depth = frames.size();
                    frames.push_back(Frame{child, index, depth, 0});
                    break;
                }
                case GUMBO_NODE_TEXT:
                case GUMBO_NODE_CDATA:
                case GUMBO_NODE_WHITESPACE: {
                    if (!child->v.text.text) continue;
                    Entry entry;
                    entry.kind = Entry::Text;
                    entry.node = child;
                    entry.parent = frame.entry;
                    entry.id = next_id++;
                    entry.parent_id = frame.entry == no_entry ? 0 : plan.entries[frame.entry].id;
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

// Every entry that reaches the markup or the DOM mirror is counted first: two
// entries per element once its close is added, one per text run.
bool within_budget(const Plan& plan) {
    std::size_t count = 0;
    for (const Entry& entry : plan.entries) {
        if (entry.kind != Entry::Element) continue;
        count += 2;
        if (count > max_nodes) return false;
    }
    return true;
}

// Title, base, resources and whether anything can execute. Order is page order:
// external and inline scripts stay interleaved and duplicates are kept. Values
// are the exact decoded src/href, unresolved, with no network access.
bool classify(Plan& plan) {
    std::size_t resources = 0;
    for (const Entry& entry : plan.entries) {
        if (entry.kind != Entry::Element) continue;
        const GumboElement& element = entry.node->v.element;
        const std::string_view tag = entry.name.get();
        if (!valid_utf8(tag)) continue;
        for (unsigned int a = 0; a < element.attributes.length; ++a) {
            const auto* attribute = static_cast<const GumboAttribute*>(element.attributes.data[a]);
            if (attribute && attribute->name && is_event_attribute(attribute->name)) {
                plan.script_capable = true;
            }
        }
        const auto push = [&plan, &resources](Resource::Kind kind, std::string value) {
            if (resources >= max_resources) return true;
            ++resources;
            plan.resources.push_back(Resource{kind, std::move(value)});
            return true;
        };
        if (name_is(tag, "script")) {
            if (!script_runs(element)) continue;
            plan.script_capable = true;
            const std::string_view src = trim(attribute_of(element, "src"));
            if (src.empty()) {
                if (!push(Resource::Inline, joined_text(entry.node))) return false;
            } else if (!push(Resource::ScriptFile, std::string(src))) {
                return false;
            }
        } else if (name_is(tag, "link")) {
            if (!equals_ignore_case(attribute_of(element, "rel"), "stylesheet")) continue;
            const std::string_view href = trim(attribute_of(element, "href"));
            if (href.empty()) continue;
            if (!push(Resource::Style, std::string(href))) return false;
        } else if (name_is(tag, "img") ||
                   (name_is(tag, "input") && equals_ignore_case(attribute_of(element, "type"), "image"))) {
            const std::string_view src = trim(attribute_of(element, "src"));
            if (src.empty()) continue;
            if (!push(Resource::Image, std::string(src))) return false;
        } else if (name_is(tag, "iframe")) {
            const std::string_view src = trim(attribute_of(element, "src"));
            if (src.empty()) continue;
            if (!push(Resource::Frame, std::string(src))) return false;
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
bool render(const Plan& plan, bool ids, std::string& markup) {
    Text out;
    for (std::size_t i = 0; i < plan.entries.size(); ++i) {
        const Entry& entry = plan.entries[i];
        if (entry.kind == Entry::Text) {
            const char* body = entry.node->v.text.text;
            if (!body) continue;
            if (plan.entries[entry.parent].name.get() == "style") out.raw(body);
            else out.escaped(body);
            if (out.failed()) return false;
            continue;
        }
        if (entry.kind == Entry::Close) {
            const Entry& open = plan.entries[entry.match];
            const std::string_view name = open.name.get();
            if (is_void(name)) continue;
            out.raw("</");
            out.raw(rename_tag(name));
            out.raw('>');
            if (out.failed()) return false;
            continue;
        }
        const GumboElement& element = entry.node->v.element;
        const std::string_view tag = rename_tag(entry.name.get());
        if (!ascii_name(tag)) continue;  // not a tag litehtml can lay out
        if (name_is(tag, "script") || name_is(tag, "noscript") || name_is(tag, "template")) {
            i = entry.match;
            continue;
        }
        out.raw('<');
        out.raw(tag);
        if (ids || tag == "input" || tag == "textarea" || tag == "select" || tag == "button" || tag == "form") {
            out.raw(" data-sbl=\"");
            out.number(entry.id);
            out.raw('"');
        }
        for (unsigned int a = 0; a < element.attributes.length; ++a) {
            const auto* attribute = static_cast<const GumboAttribute*>(element.attributes.data[a]);
            if (!attribute || !attribute->name || !attribute->value) continue;
            const std::string_view name(attribute->name);
            if (is_event_attribute(name) || name_is(name, "data-sbl") || name_is(name, "data-sbl-empty")) continue;
            if (!kept_attribute(name) && !name.starts_with("data-")) continue;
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

// [id, parentId, tag, {attributes}, text] per node, in document order. Text
// nodes use #text. Script bodies and close entries are omitted, so the host never
// sees source it already has as a resource.
bool json(const Plan& plan, std::string& nodes) {
    Text out;
    out.raw('[');
    bool first_entry = true;
    for (std::size_t i = 0; i < plan.entries.size(); ++i) {
        const Entry& entry = plan.entries[i];
        if (entry.kind == Entry::Close) continue;
        const bool text = entry.kind == Entry::Text;
        const std::string_view tag = text ? std::string_view("#text") : rename_tag(entry.name.get());
        if (tag == "script") { i = entry.match; continue; }
        if (!valid_utf8(tag)) continue;  // mirrors the renderer: the element is not kept
        if (!first_entry) out.raw(',');
        first_entry = false;
        out.raw('[');
        out.number(entry.id);
        out.raw(',');
        out.number(entry.parent_id);
        out.raw(',');
        json_string(out, tag);
        out.raw(',');
        if (text) {
            out.raw("{},");
            const char* body = entry.node->v.text.text;
            json_string(out, body ? body : "");
        } else {
            out.raw('{');
            bool first = true;
            const GumboElement& element = entry.node->v.element;
            for (unsigned int a = 0; a < element.attributes.length; ++a) {
                const auto* attribute =
                    static_cast<const GumboAttribute*>(element.attributes.data[a]);
                if (!attribute || !attribute->name || !attribute->value) continue;
                const std::string_view name(attribute->name);
                if (name_is(name, "data-sbl") || name_is(name, "data-sbl-empty")) continue;
                if (!ascii_name(name) || name.size() > max_attribute_length) continue;
                if (std::strlen(attribute->value) > max_attribute_length) continue;
                if (!first) out.raw(',');
                first = false;
                json_string(out, name);
                out.raw(':');
                json_string(out, attribute->value);
                if (out.failed()) return false;
            }
            out.raw("},\"\"");
        }
        out.raw(']');
        if (out.failed()) return false;
    }
    out.raw(']');
    if (out.failed() || out.size() == 0) return false;
    nodes = out.take();
    return true;
}

// Structural markup is balanced by construction: every element opens, its
// children follow, and the close entry that ends it is appended in the same
// order, so rendering is a single forward pass with no lookup stack.

}  // namespace

Document parse_document(std::string_view html) {
    Document document;
    if (html.empty() || html.size() > document_limit) return document;
    if (!nesting_ok(html)) return document;

    OutputPtr output(gumbo_parse_with_options(&parser_options(), html.data(), html.size()));
    if (!output || !output->root) return document;

    Plan plan;
    if (!build_plan(output->root, plan)) return {};
    if (!within_budget(plan)) return {};
    if (!classify(plan)) return {};

    // Controls need stable IDs during image reflow even without a script runtime.
    if (!render(plan, plan.script_capable, document.markup)) return {};
    if (document.markup.empty()) return {};

    document.title = std::move(plan.title);
    document.base = std::move(plan.base);
    document.resources = std::move(plan.resources);

    if (plan.script_capable && !json(plan, document.nodes)) return {};
    return document;
}

bool Document::append_frame(std::string_view frame) {
    if (frame.empty() || markup.size() + frames.size() > markup_limit ||
        frame.size() > markup_limit - markup.size() - frames.size()) return false;
    frames.append(frame);
    return true;
}

bool Document::replace_markup(std::string html) {
    if (html.empty() || html.size() > markup_limit || html == markup) return false;
    // Keep the main document intact when an update leaves no room for frame articles.
    if (frames.size() > markup_limit - html.size()) std::string{}.swap(frames);
    markup = std::move(html);
    return true;
}

}  // namespace sbl
