#include "article.h"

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

// Bounds. Exceeding any of them is treated as hostile input and yields nothing.
constexpr std::size_t max_scan_nesting = 1024;
constexpr std::size_t max_nesting = 512;
constexpr std::size_t max_tags = 131072;
constexpr std::size_t max_nodes = 131072;
constexpr std::size_t max_articles = 32;
constexpr std::size_t max_mains = 4;
constexpr std::size_t max_href_length = 2048;
constexpr std::size_t max_output = article_limit;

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

bool is_void_tag(std::string_view name) noexcept {
    constexpr std::string_view void_tags[] = {
        "area", "base", "basefont", "bgsound", "br",    "col",  "embed", "frame", "hr",   "img",
        "input", "isindex", "keygen", "link", "meta",  "param", "source", "track", "wbr"};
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
}

// Cheap pre-pass: rejects markup that would build an absurdly deep tree before
// the parser can allocate any of it. Deliberately approximate and conservative.
bool nesting_ok(std::string_view html) {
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
        const bool closing = (lead == '/');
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

struct OutputDeleter {
    void operator()(GumboOutput* output) const noexcept {
        if (output) gumbo_destroy_output(&parser_options(), output);
    }
};
using OutputPtr = std::unique_ptr<GumboOutput, OutputDeleter>;

class Sink {
public:
    bool failed() const noexcept { return failed_; }
    bool has_text() const noexcept { return text_seen_; }

    void markup(std::string_view text) {
        if (failed_ || text.empty()) return;
        flush_space();
        append(text);
    }

    void attribute(std::string_view value) {
        if (failed_) return;
        for (char ch : value) {
            const unsigned char c = static_cast<unsigned char>(ch);
            switch (c) {
                case '&': append("&amp;"); break;
                case '"': append("&quot;"); break;
                case '<': append("&lt;"); break;
                case '>': append("&gt;"); break;
                default:
                    if (c < 0x20 || c == 0x7F) break;
                    append_byte(c);
                    break;
            }
            if (failed_) return;
        }
    }

    void text(const char* value, bool preformatted) {
        if (failed_ || !value) return;
        for (const unsigned char* cursor = reinterpret_cast<const unsigned char*>(value); *cursor;
             ++cursor) {
            const unsigned char c = *cursor;
            if (preformatted) {
                if (c == '\r') continue;
                if (c != '\n' && c != '\t' && c < 0x20) continue;
                if (c == 0x7F) continue;
                flush_space();
                append_escaped(c);
                if (c != ' ' && c != '\n' && c != '\t') text_seen_ = true;
            } else {
                if (is_space(c)) {
                    space();
                    continue;
                }
                if (c < 0x20 || c == 0x7F) continue;
                flush_space();
                append_escaped(c);
                text_seen_ = true;
            }
            if (failed_) return;
        }
    }

    void space() {
        if (failed_ || pending_space_ || out_.empty() || out_.back() == '\n') return;
        pending_space_ = true;
    }

    void newline() {
        if (failed_) return;
        pending_space_ = false;
        if (out_.empty() || out_.back() == '\n') return;
        append("\n");
    }

    std::string finish() {
        std::size_t end = out_.size();
        while (end > 0 && (out_[end - 1] == ' ' || out_[end - 1] == '\n')) --end;
        out_.resize(end);
        if (!out_.empty()) out_.push_back('\n');
        return std::move(out_);
    }

private:
    void flush_space() {
        if (!pending_space_) return;
        pending_space_ = false;
        append(" ");
    }

    void append(std::string_view text) {
        if (failed_) return;
        if (out_.size() + text.size() > max_output) {
            failed_ = true;
            return;
        }
        out_.append(text);
    }

    void append_byte(unsigned char c) {
        if (failed_) return;
        if (out_.size() + 1 > max_output) {
            failed_ = true;
            return;
        }
        out_.push_back(static_cast<char>(c));
    }

    void append_escaped(unsigned char c) {
        switch (c) {
            case '&': append("&amp;"); break;
            case '<': append("&lt;"); break;
            case '>': append("&gt;"); break;
            default: append_byte(c); break;
        }
    }

    std::string out_;
    bool failed_ = false;
    bool pending_space_ = false;
    bool text_seen_ = false;
};

const GumboAttribute* find_attribute(const GumboElement& element, const char* name) noexcept {
    return gumbo_get_attribute(&element.attributes, name);
}

bool is_skipped(const GumboElement& element) noexcept {
    switch (element.tag) {
        case GUMBO_TAG_HEAD:
        case GUMBO_TAG_TITLE:
        case GUMBO_TAG_BASE:
        case GUMBO_TAG_LINK:
        case GUMBO_TAG_META:
        case GUMBO_TAG_STYLE:
        case GUMBO_TAG_SCRIPT:
        case GUMBO_TAG_NOSCRIPT:
        case GUMBO_TAG_TEMPLATE:
        case GUMBO_TAG_NAV:
        case GUMBO_TAG_ASIDE:
        case GUMBO_TAG_FOOTER:
        case GUMBO_TAG_FORM:
        case GUMBO_TAG_FIELDSET:
        case GUMBO_TAG_LEGEND:
        case GUMBO_TAG_LABEL:
        case GUMBO_TAG_INPUT:
        case GUMBO_TAG_BUTTON:
        case GUMBO_TAG_SELECT:
        case GUMBO_TAG_SELECTEDCONTENT:
        case GUMBO_TAG_DATALIST:
        case GUMBO_TAG_OPTGROUP:
        case GUMBO_TAG_OPTION:
        case GUMBO_TAG_TEXTAREA:
        case GUMBO_TAG_KEYGEN:
        case GUMBO_TAG_OUTPUT:
        case GUMBO_TAG_PROGRESS:
        case GUMBO_TAG_METER:
        case GUMBO_TAG_IFRAME:
        case GUMBO_TAG_FRAME:
        case GUMBO_TAG_FRAMESET:
        case GUMBO_TAG_NOFRAMES:
        case GUMBO_TAG_NOEMBED:
        case GUMBO_TAG_OBJECT:
        case GUMBO_TAG_EMBED:
        case GUMBO_TAG_APPLET:
        case GUMBO_TAG_PARAM:
        case GUMBO_TAG_SOURCE:
        case GUMBO_TAG_TRACK:
        case GUMBO_TAG_CANVAS:
        case GUMBO_TAG_MAP:
        case GUMBO_TAG_AREA:
        case GUMBO_TAG_SVG:
        case GUMBO_TAG_MATH:
        case GUMBO_TAG_VIDEO:
        case GUMBO_TAG_AUDIO:
        case GUMBO_TAG_BGSOUND:
        case GUMBO_TAG_DETAILS:
        case GUMBO_TAG_SUMMARY:
        case GUMBO_TAG_DIALOG:
        case GUMBO_TAG_MENU:
        case GUMBO_TAG_MENUITEM:
            return true;
        default:
            return false;
    }
}

bool equals_ascii_ignore_case(std::string_view value, std::string_view expected) noexcept {
    std::size_t begin = 0;
    std::size_t end = value.size();
    while (begin < end && is_space(static_cast<unsigned char>(value[begin]))) ++begin;
    while (end > begin && is_space(static_cast<unsigned char>(value[end - 1]))) --end;
    if (end - begin != expected.size()) return false;
    for (std::size_t i = 0; i < expected.size(); ++i) {
        if (lower_ascii(value[begin + i]) != expected[i]) return false;
    }
    return true;
}

bool style_hides(const char* style) {
    std::string compact;
    for (const char* cursor = style; cursor && *cursor && compact.size() < 512; ++cursor) {
        const unsigned char c = static_cast<unsigned char>(*cursor);
        if (is_space(c)) continue;
        compact.push_back(lower_ascii(static_cast<char>(c)));
    }
    return compact.find("display:none") != std::string::npos ||
           compact.find("visibility:hidden") != std::string::npos;
}

bool is_hidden(const GumboElement& element) {
    for (unsigned int i = 0; i < element.attributes.length; ++i) {
        const GumboAttribute* attribute =
            static_cast<const GumboAttribute*>(element.attributes.data[i]);
        if (!attribute || !attribute->name) continue;
        if (std::strcmp(attribute->name, "hidden") == 0) return true;
        if (std::strcmp(attribute->name, "inert") == 0) return true;
        if (std::strcmp(attribute->name, "aria-hidden") == 0 && attribute->value &&
            equals_ascii_ignore_case(attribute->value, "true")) {
            return true;
        }
        if (std::strcmp(attribute->name, "style") == 0 && attribute->value &&
            style_hides(attribute->value)) {
            return true;
        }
    }
    return false;
}

bool safe_href(std::string_view raw, std::string& out) {
    if (raw.empty() || raw.size() > max_href_length) return false;
    std::string cleaned;
    cleaned.reserve(raw.size());
    for (char ch : raw) {
        const unsigned char c = static_cast<unsigned char>(ch);
        if (c < 0x20 || c == 0x7F) return false;
        if (c == ' ') {
            cleaned += "%20";
            continue;
        }
        if (c == '"' || c == '\'' || c == '<' || c == '>' || c == '\\') return false;
        cleaned.push_back(ch);
    }
    if (cleaned.empty()) return false;
    const std::size_t colon = cleaned.find(':');
    const std::size_t boundary = cleaned.find_first_of("/?#");
    if (colon != std::string::npos && (boundary == std::string::npos || colon < boundary)) {
        const std::string_view scheme(cleaned.data(), colon);
        if (scheme.size() < 2 || scheme.size() > 16) return false;
        std::string lowered;
        lowered.reserve(scheme.size());
        for (char ch : scheme) lowered.push_back(lower_ascii(ch));
        if (lowered != "http" && lowered != "https") return false;
    }
    out = std::move(cleaned);
    return true;
}

const char* emitted_tag(GumboTag tag) noexcept {
    switch (tag) {
        case GUMBO_TAG_P: return "p";
        case GUMBO_TAG_H1: return "h1";
        case GUMBO_TAG_H2: return "h2";
        case GUMBO_TAG_H3: return "h3";
        case GUMBO_TAG_H4: return "h4";
        case GUMBO_TAG_H5: return "h5";
        case GUMBO_TAG_H6: return "h6";
        case GUMBO_TAG_UL: return "ul";
        case GUMBO_TAG_OL: return "ol";
        case GUMBO_TAG_LI: return "li";
        case GUMBO_TAG_DL: return "dl";
        case GUMBO_TAG_DT: return "dt";
        case GUMBO_TAG_DD: return "dd";
        case GUMBO_TAG_PRE: return "pre";
        case GUMBO_TAG_CODE: return "code";
        case GUMBO_TAG_BLOCKQUOTE: return "blockquote";
        case GUMBO_TAG_STRONG: return "strong";
        case GUMBO_TAG_B: return "strong";
        case GUMBO_TAG_EM: return "em";
        case GUMBO_TAG_I: return "em";
        case GUMBO_TAG_A: return "a";
        case GUMBO_TAG_BR: return "br";
        case GUMBO_TAG_TABLE: return "table";
        case GUMBO_TAG_THEAD: return "thead";
        case GUMBO_TAG_TBODY: return "tbody";
        case GUMBO_TAG_TFOOT: return "tfoot";
        case GUMBO_TAG_TR: return "tr";
        case GUMBO_TAG_TD: return "td";
        case GUMBO_TAG_TH: return "th";
        case GUMBO_TAG_CAPTION: return "caption";
        default: return nullptr;
    }
}

bool ends_block(GumboTag tag) noexcept {
    switch (tag) {
        case GUMBO_TAG_P:
        case GUMBO_TAG_H1:
        case GUMBO_TAG_H2:
        case GUMBO_TAG_H3:
        case GUMBO_TAG_H4:
        case GUMBO_TAG_H5:
        case GUMBO_TAG_H6:
        case GUMBO_TAG_UL:
        case GUMBO_TAG_OL:
        case GUMBO_TAG_LI:
        case GUMBO_TAG_DL:
        case GUMBO_TAG_DT:
        case GUMBO_TAG_DD:
        case GUMBO_TAG_PRE:
        case GUMBO_TAG_BLOCKQUOTE:
        case GUMBO_TAG_TABLE:
        case GUMBO_TAG_THEAD:
        case GUMBO_TAG_TBODY:
        case GUMBO_TAG_TFOOT:
        case GUMBO_TAG_TR:
        case GUMBO_TAG_CAPTION:
            return true;
        default:
            return false;
    }
}

bool is_block_container(GumboTag tag) noexcept {
    switch (tag) {
        case GUMBO_TAG_DIV:
        case GUMBO_TAG_SECTION:
        case GUMBO_TAG_ARTICLE:
        case GUMBO_TAG_MAIN:
        case GUMBO_TAG_HEADER:
        case GUMBO_TAG_FIGURE:
        case GUMBO_TAG_FIGCAPTION:
        case GUMBO_TAG_HGROUP:
        case GUMBO_TAG_ADDRESS:
        case GUMBO_TAG_CENTER:
            return true;
        default:
            return false;
    }
}

bool emit(const GumboNode* root, Sink& sink, std::size_t& budget) {
    struct Frame {
        const GumboNode* node;
        const char* close_name;
        bool block;
        unsigned int next;
    };

    std::vector<Frame> frames;
    frames.reserve(32);
    frames.push_back(Frame{root, nullptr, false, 0});
    std::size_t pre_depth = 0;

    while (!frames.empty()) {
        const GumboElement& element = frames.back().node->v.element;
        if (frames.back().next < element.children.length) {
            const GumboNode* child =
                static_cast<const GumboNode*>(element.children.data[frames.back().next]);
            ++frames.back().next;
            if (budget == 0) return false;
            --budget;
            if (child) {
                switch (child->type) {
                    case GUMBO_NODE_TEXT:
                    case GUMBO_NODE_CDATA:
                        sink.text(child->v.text.text, pre_depth > 0);
                        break;
                    case GUMBO_NODE_WHITESPACE:
                        if (pre_depth > 0) {
                            sink.text(child->v.text.text, true);
                        } else {
                            sink.space();
                        }
                        break;
                    case GUMBO_NODE_ELEMENT:
                    case GUMBO_NODE_TEMPLATE: {
                        const GumboElement& node = child->v.element;
                        if (node.tag_namespace != GUMBO_NAMESPACE_HTML) break;
                        if (is_skipped(node) || is_hidden(node)) break;
                        if (node.tag == GUMBO_TAG_IMG || node.tag == GUMBO_TAG_IMAGE) {
                            const GumboAttribute* alt = find_attribute(node, "alt");
                            if (alt && alt->value) sink.text(alt->value, pre_depth > 0);
                            break;
                        }
                        if (node.tag == GUMBO_TAG_HR) {
                            sink.newline();
                            break;
                        }
                        const char* name = emitted_tag(node.tag);
                        if (name && std::strcmp(name, "br") == 0) {
                            if (pre_depth > 0) {
                                sink.text("\n", true);
                            } else {
                                sink.markup("<br>");
                            }
                            break;
                        }
                        if (frames.size() >= max_nesting) return false;
                        std::string href;
                        if (node.tag == GUMBO_TAG_A) {
                            const auto* raw = find_attribute(node, "href");
                            if (!raw || !raw->value || !safe_href(raw->value, href)) name = nullptr;
                        }
                        if (name) {
                            sink.markup("<");
                            sink.markup(name);
                            if (!href.empty()) {
                                sink.markup(" href=\"");
                                sink.attribute(href);
                                sink.markup("\"");
                            }
                            sink.markup(">");
                            if (std::strcmp(name, "pre") == 0) ++pre_depth;
                            frames.push_back(Frame{child, name, ends_block(node.tag), 0});
                        } else if (is_block_container(node.tag)) {
                            frames.push_back(Frame{child, nullptr, true, 0});
                        } else if (node.children.length > 0) {
                            frames.push_back(Frame{child, nullptr, false, 0});
                        }
                        break;
                    }
                    default:
                        break;
                }
            }
            if (sink.failed()) return false;
            continue;
        }

        const Frame finished = frames.back();
        frames.pop_back();
        if (finished.close_name) {
            sink.markup("</");
            sink.markup(finished.close_name);
            sink.markup(">");
            if (std::strcmp(finished.close_name, "pre") == 0 && pre_depth > 0) --pre_depth;
            if (finished.block) {
                sink.newline();
            } else if (std::strcmp(finished.close_name, "td") == 0 ||
                       std::strcmp(finished.close_name, "th") == 0) {
                sink.space();
            }
        } else if (finished.block) {
            sink.newline();
        }
        if (sink.failed()) return false;
    }
    return true;
}

void collect_candidates(const GumboNode* root, std::vector<const GumboNode*>& articles,
                        std::vector<const GumboNode*>& mains, const GumboNode*& body) {
    std::vector<const GumboNode*> stack;
    stack.reserve(64);
    stack.push_back(root);
    std::size_t budget = max_nodes;
    while (!stack.empty() && budget > 0) {
        --budget;
        const GumboNode* node = stack.back();
        stack.pop_back();
        if (!node) continue;
        if (node->type != GUMBO_NODE_ELEMENT && node->type != GUMBO_NODE_TEMPLATE) continue;
        const GumboElement& element = node->v.element;
        if (element.tag_namespace != GUMBO_NAMESPACE_HTML || is_skipped(element) || is_hidden(element)) continue;
        if (element.tag == GUMBO_TAG_ARTICLE) {
            if (articles.size() < max_articles) articles.push_back(node);
        } else if (element.tag == GUMBO_TAG_MAIN) {
            if (mains.size() < max_mains) mains.push_back(node);
        } else if (element.tag == GUMBO_TAG_BODY && !body) {
            body = node;
        }
        for (unsigned int i = element.children.length; i > 0; --i) {
            stack.push_back(static_cast<const GumboNode*>(element.children.data[i - 1]));
        }
    }
}

}  // namespace

std::string article(std::string_view input) {
    if (input.empty() || input.size() > article_limit) return {};
    if (!nesting_ok(input)) return {};

    const std::string buffer(input);
    const OutputPtr output(gumbo_parse_with_options(&parser_options(), buffer.data(), buffer.size()));
    if (!output || !output->root) return {};

    std::vector<const GumboNode*> articles;
    std::vector<const GumboNode*> mains;
    const GumboNode* body = nullptr;
    collect_candidates(output->root, articles, mains, body);

    std::size_t budget = max_nodes;
    const auto attempt = [&budget](const GumboNode* node) -> std::string {
        if (!node || budget == 0) return {};
        if (node->type != GUMBO_NODE_ELEMENT && node->type != GUMBO_NODE_TEMPLATE) return {};
        if (is_hidden(node->v.element)) return {};
        Sink sink;
        if (!emit(node, sink, budget)) return {};
        if (!sink.has_text()) return {};
        return sink.finish();
    };

    for (const GumboNode* candidate : articles) {
        std::string result = attempt(candidate);
        if (!result.empty()) return result;
    }
    for (const GumboNode* candidate : mains) {
        std::string result = attempt(candidate);
        if (!result.empty()) return result;
    }
    return attempt(body);
}

}  // namespace sbl
