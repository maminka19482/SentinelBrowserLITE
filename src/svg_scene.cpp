#include "svg.h"
#include "svg_style.h"
#include <windows.h>
#include <shlwapi.h>
#include <wrl/client.h>
#include <xmllite.h>
#include <algorithm>
#include <charconv>
#include <cmath>
#include <map>
#include <numbers>
#include <string_view>

namespace sbl {
using namespace std::literals;
namespace {
using Microsoft::WRL::ComPtr;

bool number(std::string_view& text, double& value) {
    const auto start = text.find_first_not_of(" \r\n\t,");
    if (start == text.npos) return false;
    text.remove_prefix(start);
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
    if (parsed.ec != std::errc{} || !std::isfinite(value)) return false;
    text.remove_prefix(parsed.ptr - text.data());
    return true;
}

bool intrinsic_length(std::string_view text, double& value) {
    // Relative layout constraints override earlier dimensions, but only the
    // page knows their containing block. Fall back to the viewBox for decoding.
    value = 0;
    if (text == "auto") return true;
    double n = 0;
    if (!number(text, n)) return false;
    if (text == "%") return n >= 0;
    if (n <= 0) return false;
    if (text == "em" || text == "rem") n *= 16;
    else if (text == "pt") n *= 96.0/72;
    else if (text == "cm") n *= 96.0/2.54;
    else if (text == "mm") n *= 96.0/25.4;
    else if (text == "in") n *= 96;
    else if (!text.empty() && text != "px") return false;
    value = n;
    return n <= 8192;
}

bool listed(std::string_view list, std::string_view item) {
    return !item.empty() && item.find(' ') == item.npos && list.find(" " + std::string(item) + " ") != list.npos;
}

std::string ascii(const wchar_t* raw, unsigned size) {
    std::string out;
    out.reserve(size);
    for (unsigned i = 0; i < size; ++i) {
        if (raw[i] > 127) return {};
        out += static_cast<char>(raw[i]);
    }
    return out;
}

}

bool append_svg_attribute(std::string& xml, std::string_view key, std::string_view value) {
    constexpr auto allowed = " id x y x1 x2 y1 y2 cx cy fx fy r rx ry width height viewBox preserveAspectRatio "
        "d points transform opacity fill fill-opacity fill-rule color stroke stroke-width stroke-linecap "
        "stroke-linejoin stroke-miterlimit stroke-dasharray stroke-dashoffset stroke-opacity display visibility "
        "gradientUnits gradientTransform spreadMethod offset stop-color stop-opacity "sv;
    if (!listed(allowed, key)) return true;
    if (value.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789 -+.,()%#_\t\n\r") != value.npos)
        return false;
    // Only local paint servers may reach the native decoder.
    constexpr auto function = "url("sv;
    const auto url = std::search(value.begin(), value.end(), function.begin(), function.end(),
        [](char ch, char lower) { return (ch >= 'A' && ch <= 'Z' ? ch + 32 : ch) == lower; });
    if (url != value.end() && (!(key == "fill" || key == "stroke") ||
        !value.starts_with("url(#") || value.size() < 7 || value.back() != ')' ||
        value.substr(5,value.size()-6).find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-.") != value.npos)) return false;
    xml += ' '; xml += key; xml += "=\""; xml += value; xml += '"';
    return true;
}

namespace {
std::string lower(std::string_view s) {
    std::string value(s);
    for (char& c : value) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    return value;
}

using svg_style::strip;

bool apply_style(std::map<std::string,std::string>& attributes, std::string key, std::string_view value,
                 double width, double height) {
    if (value.empty()) return true;
    if (key == "width" || key == "height") {
        std::string normalized;
        if (svg_style::length(lower(value),key == "width" ? width : height,false,normalized)) attributes[key] = std::move(normalized);
        return true;
    }
    if (key == "d") {
        if (value == "none") { attributes.erase(key); return true; }
        if (value.starts_with("path(") && value.back() == ')') value = strip(value.substr(5, value.size() - 6));
        if (value.size() < 2 || (value.front() != '\'' && value.front() != '"') || value.front() != value.back()) return true;
        value = value.substr(1, value.size() - 2);
        if (svg_style::path(value)) attributes[key] = value;
        return true;
    }
    if (key == "stroke-color" || key == "fill-color") {
        if (lower(value).find("url(") != std::string::npos) return false;
        key.resize(key.size()-6);
    }
    if (key == "flood-color" || key == "lighting-color" || key == "color") {
        const auto token = lower(value);
        SvgColor ink;
        if (token == "currentcolor" || svg_filter_color(token,ink)) attributes[key] = value;
        return true;
    }
    if (key == "color-interpolation-filters") {
        const auto token = lower(value);
        if (listed(" srgb linearrgb auto ",token)) attributes[key] = token;
        return true;
    }
    if (listed(" fill stroke stop-color ", key)) {
        const auto token = lower(value);
        SvgColor ink;
        if (token == "inherit" || token == "currentcolor" || (key != "stop-color" && token == "none") ||
            token.find("url(") != token.npos || svg_filter_color(token,ink)) attributes[key] = value;
        return true;
    }
    if (key == "display" || key == "visibility") {
        attributes[key] = value;
        return true;
    }
    const auto token = lower(value);
    if ((key == "fill-rule" && listed(" nonzero evenodd ", token)) ||
        (key == "stroke-linecap" && listed(" butt square round ", token)) ||
        (key == "stroke-linejoin" && listed(" miter bevel round ", token))) attributes[key] = token;
    else {
        std::string normalized;
        if (svg_style::numeric(key, token, normalized, width, height)) {
            if (normalized.empty()) attributes.erase(key);
            else attributes[key] = std::move(normalized);
        }
    }
    return true;
}

// Static, same-document SVG styling. Keep stylesheet input away from Direct2D.
// Only the presentation attributes accepted by append_svg_attribute can reach it.
struct Node {
    std::string tag;
    std::map<std::string,std::string> attr;
    size_t end = 0; // first node after this subtree, in document order
    std::string_view value(const char* name) const {
        auto it = attr.find(name);
        return it == attr.end() ? std::string_view{} : it->second;
    }
    // Direct2D expects SVG 1.1 paint and opacity separately. Combine the
    // independent winners only after all declarations have cascaded.
    void normalize_paint(const char* paint, const char* opacity) {
        auto it = attr.find(paint);
        if (it == attr.end()) return;
        auto& text = it->second;
        if (text.empty() || (text.front() == '#' && (text.size() == 4 || text.size() == 7))) return;
        SvgColor ink;
        if (!svg_filter_color(lower(text),ink)) return;
        const char digits[] = "0123456789abcdef";
        text = "#";
        for (auto channel : {ink[2],ink[1],ink[0]}) {
            text += digits[channel >> 4]; text += digits[channel & 15];
        }
        if (ink[3] == 255) return;
        auto token = value(opacity);
        double alpha = 1;
        if (!token.empty() && !svg_style::number(token,alpha)) alpha = 1;
        attr[opacity] = svg_style::decimal(alpha*ink[3]/255.);
    }
};

constexpr auto name_chars = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-"sv;
constexpr auto spaces = " \t\r\n\f"sv;

bool identifier(std::string_view name) {
    return !name.empty() && name.size() <= 128 && name.find_first_not_of(name_chars) == name.npos;
}

bool local_ref(std::string_view ref) {
    return ref.starts_with('#') && ref.size() > 1 && ref.size() <= 129 &&
        ref.substr(1).find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-") == ref.npos;
}

// Consume the next word. Empty remainders are always empty views.
std::string_view word(std::string_view& text, std::string_view separators) {
    const auto at = text.find_first_of(separators);
    const auto part = strip(text.substr(0,at));
    text = at == text.npos ? std::string_view{} : strip(text.substr(at+1));
    return part;
}

bool has_word(std::string_view words, std::string_view item) {
    while (!words.empty()) if (word(words,spaces) == item) return true;
    return false;
}

struct Rule {
    std::string_view type, id, body;
    std::array<std::string_view,8> classes{};
    unsigned count = 0;

    bool parse(std::string_view selector) {
        const auto at = selector.find_first_of(".#");
        type = selector.substr(0,at);
        if (!type.empty() && type != "*" && !identifier(type)) return false;
        if (at == selector.npos) return !type.empty();
        selector.remove_prefix(at);
        while (!selector.empty()) {
            const char kind = selector.front();
            selector.remove_prefix(1);
            const auto name = selector.substr(0,selector.find_first_of(".#"));
            if (!identifier(name)) return false;
            if (kind == '#') {
                if (!id.empty()) return false;
                id = name;
            } else {
                if (count == classes.size()) return false;
                classes[count++] = name;
            }
            selector.remove_prefix(name.size());
        }
        return true;
    }
    std::array<unsigned,3> specificity() const { return {!id.empty(),count,!type.empty() && type != "*"}; }
    bool matches(const Node& node) const {
        if ((!type.empty() && type != "*" && type != node.tag) || (!id.empty() && id != node.value("id"))) return false;
        for (unsigned i=0; i<count; ++i) if (!has_word(node.value("class"),classes[i])) return false;
        return true;
    }
};

// Stylesheet rules and keyframes borrow from one immutable string. Unknown
// selectors and at-rules cannot accidentally apply to the entire image.
struct Sheet {
    std::string css;
    std::vector<Rule> rules;
    std::map<std::string_view,std::string_view> ends;
    size_t work = 8u << 20;

    static bool block(std::string_view& text, std::string_view& head, std::string_view& body) {
        const auto open = text.find('{');
        if (open == text.npos) return false;
        head = strip(text.substr(0,open));
        int depth = 1;
        for (size_t j=open+1; j<text.size(); ++j) {
            if (text[j] == '{' && ++depth > 16) return false;
            if (text[j] == '}' && !--depth) {
                body = strip(text.substr(open+1,j-open-1));
                text = strip(text.substr(j+1));
                return true;
            }
        }
        return false;
    }
    bool compile() {
        if (css.empty()) return true;
        if (css.size() > 65536) return false;
        size_t at = 0;
        while ((at = css.find("/*",at)) != css.npos) {
            const auto end = css.find("*/",at+2);
            if (end == css.npos) return false;
            std::fill(css.begin()+at,css.begin()+end+2,' ');
            at = end+2;
        }
        const auto folded = lower(css);
        if (folded.find("@import") != css.npos) return false;
        at = 0;
        while ((at = folded.find("url(",at)) != css.npos) {
            const auto end = folded.find(')',at+4);
            if (end == css.npos || !local_ref(strip(std::string_view(css).substr(at+4,end-at-4)))) return false;
            at = end+1;
        }
        std::string_view input = strip(css), head, body;
        while (block(input,head,body)) {
            if (head.starts_with("@keyframes ")) {
                const auto name = strip(head.substr(11));
                std::string_view step, values;
                if (!identifier(name)) continue;
                while (block(body,step,values)) {
                    if (step == "to" || step == "100%") ends[name] = values;
                }
                if (ends.size()>64) return false;
            } else if (!head.starts_with('@') && body.find('{') == body.npos) {
                while (!head.empty()) {
                    Rule rule;
                    if (!rule.parse(word(head,","))) continue;
                    if (rules.size() >= 256) return false;
                    rule.body = body;
                    rules.push_back(rule);
                }
            }
        }
        return true;
    }
    // A descendant combinator can have several candidate ancestors. Keep a
    // set of candidates at each step so repeated matches never backtrack.
    bool matches(const SvgPageRule& rule, const SvgPageRules& page) {
        const auto equal = [](std::string_view a, std::string_view b, bool fold) {
            if (!fold) return a == b;
            const auto ascii_lower = [](char c) { return c >= 'A' && c <= 'Z' ? c + 32 : int(c); };
            return a.size() == b.size() && std::equal(a.begin(),a.end(),b.begin(),
                [&](char x, char y) { return ascii_lower(x) == ascii_lower(y); });
        };
        const auto compound = [&](const SvgSelectorPart& part, const SvgElementView& el) {
            const auto cost = 1 + part.type.size() + part.id.size() + part.classes.size()*el.classes.size();
            if (cost > work) { work = 0; return false; }
            work -= cost;
            if ((!part.type.empty() && !equal(part.type,el.tag,true)) ||
                (!part.id.empty() && !equal(part.id,el.id,page.quirks))) return false;
            for (const auto name : part.classes) {
                auto classes = el.classes;
                bool found = false;
                while (!classes.empty()) if (equal(name,word(classes,spaces),page.quirks)) { found = true; break; }
                if (!found) return false;
            }
            return true;
        };
        std::array<bool,96> candidates{};
        const auto n = page.ancestors.size();
        if (n > candidates.size() || rule.parts.empty() || rule.parts.size() > n ||
            !compound(rule.parts.front(),page.ancestors.back())) return false;
        candidates[n-1] = true;
        for (size_t i=1; i<rule.parts.size(); ++i) {
            const auto previous = candidates;
            const bool direct = rule.parts[i-1].child;
            bool available = false, any = false;
            for (size_t j=n-i; j-- > 0;) {
                available = previous[j+1] || (!direct && available);
                candidates[j] = available && compound(rule.parts[i],page.ancestors[j]);
                any |= candidates[j];
            }
            if (!any) return false;
        }
        return true;
    }
    bool apply(Node& node, double& width, double& height, double vw, double vh, SvgSource& svg, SvgPageRules* page) {
        const bool root = node.tag == "svg";
        std::string_view animation;
        bool forwards = false, finite = true;
        auto declarations = [&](std::string_view text, bool important, bool keyframe = false) {
            if (text.size() > work) return false;
            work -= text.size();
            while (!text.empty()) {
                auto value = word(text,";");
                const auto key = lower(word(value,":"));
                if (value.empty()) continue;
                const auto bang = value.find('!');
                const bool priority = bang != value.npos && lower(strip(value.substr(bang+1))) == "important";
                if (important != priority) continue;
                if (priority) value = strip(value.substr(0,bang));
                if (key == "animation" || key.starts_with("animation-")) {
                    if (keyframe) continue;
                    if (key == "animation" || key == "animation-name") {
                        animation = {};
                        for (const auto& [name,unused] : ends) if (has_word(value,name)) { animation = name; break; }
                    }
                    if (key == "animation" || key == "animation-fill-mode")
                        forwards = has_word(value,"forwards") || has_word(value,"both");
                    if (key == "animation" || key == "animation-iteration-count") finite = !has_word(value,"infinite");
                } else if (root && (key == "width" || key == "height")) {
                    if (!intrinsic_length(value,key == "width" ? width : height)) return false;
                } else if (root && key == "shape-rendering") {
                    const auto mode = lower(value);
                    if (mode == "crispedges" || mode == "optimizespeed") svg.aliased = true;
                    if (mode == "auto" || mode == "geometricprecision") svg.aliased = false;
                } else if (key == "filter") node.attr[key] = value;
                else if (!apply_style(node.attr,key,value,vw ? vw : width ? width : 300,
                                      vh ? vh : height ? height : 150)) return false;
            }
            return true;
        };
        const auto style = node.value("style");
        if (!style.empty() && lower(style).find("@import") != std::string::npos) return false;
        bool has_important = style.find('!') != style.npos;
        struct Match { std::string_view body; std::array<unsigned,3> specificity; unsigned layer; };
        std::vector<Match> matched;
        if (!root && page) for (const auto& rule : page->rules) {
            if (matches(rule,*page)) {
                page->matched = true;
                matched.push_back({rule.body,rule.specificity,rule.layer});
            }
            if (!work) return false;
        }
        for (const auto& rule : rules) {
            const auto cost = 1 + rule.count * node.value("class").size();
            if (cost > work) return false;
            work -= cost;
            if (rule.matches(node)) matched.push_back({rule.body,rule.specificity(),~0u});
        }
        auto cascade = [&](bool important) {
            std::stable_sort(matched.begin(),matched.end(),[&](const Match& a,const Match& b) {
                if (a.layer != b.layer) return important ? a.layer > b.layer : a.layer < b.layer;
                return a.specificity < b.specificity;
            });
            for (const auto& match : matched) {
                if (!declarations(match.body,important)) return false;
                has_important |= match.body.find('!') != match.body.npos;
            }
            return declarations(style,important);
        };
        if (!cascade(false)) return false;
        // Passive images have no animation clock. Preserve the final painted
        // state of a finite, forwards-filled single animation.
        if (!animation.empty() && forwards && finite && !declarations(ends.at(animation),false,true)) return false;
        return !has_important || cascade(true);
    }
};

bool scalar(const Node& node, const char* key, double& result) {
    auto text = node.value(key);
    return text.empty() || (svg_style::number(text,result) && text.empty() && std::abs(result) <= 1e7);
}

bool lighting(const Node& n, const Node& light, SvgSurface& s) {
    const bool specular = n.tag == "feSpecularLighting";
    s.kind = specular ? SvgSurface::Kind::specular : SvgSurface::Kind::diffuse;
    if (!scalar(n,"surfaceScale",s.scale) || !scalar(n,specular ? "specularConstant" : "diffuseConstant",s.constant) ||
        s.constant < 0 || !n.value("kernelUnitLength").empty()) return false;
    if (specular && (!scalar(n,"specularExponent",s.exponent) || s.exponent < 1 || s.exponent > 128)) return false;
    constexpr double radians = std::numbers::pi/180;
    if (light.tag == "feDistantLight") {
        double a=0, e=0;
        if (!scalar(light,"azimuth",a) || !scalar(light,"elevation",e)) return false;
        a *= radians; e *= radians;
        s.source = {std::cos(a)*std::cos(e),std::sin(a)*std::cos(e),std::sin(e)};
        return true;
    }
    if (!scalar(light,"x",s.source[0]) || !scalar(light,"y",s.source[1]) || !scalar(light,"z",s.source[2])) return false;
    if (light.tag == "fePointLight") { s.light = SvgSurface::Light::point; return true; }
    s.light = SvgSurface::Light::spot;
    double cone = 90;
    if (light.tag != "feSpotLight" || !scalar(light,"pointsAtX",s.target[0]) || !scalar(light,"pointsAtY",s.target[1]) ||
        !scalar(light,"pointsAtZ",s.target[2]) || !scalar(light,"specularExponent",s.focus) || s.focus < 0 ||
        !scalar(light,"limitingConeAngle",cone)) return false;
    s.cone = std::cos(std::min(90.,std::abs(cone))*radians);
    for (int i=0; i<3; ++i) s.target[i] -= s.source[i];
    const double length = std::hypot(s.target[0],s.target[1],s.target[2]);
    if (!length) return false;
    for (auto& component : s.target) component /= length;
    return true;
}

bool surface(const std::vector<Node>& nodes, size_t index, const Node& filter, SvgEffect& out) {
    auto& s = out.surface;
    const auto& node = nodes[index];
    const bool flood = node.tag == "feFlood";
    if (flood) {
        s.kind = SvgSurface::Kind::flood;
        if (!scalar(node,"flood-opacity",s.opacity)) return false;
    } else {
        s.ink = {255,255,255,255};
        if (node.end != index+2 || !lighting(node,nodes[index+1],s)) return false;
    }
    const auto ink = lower(node.value(flood ? "flood-color" : "lighting-color"));
    s.current = ink == "currentcolor";
    if (!s.current) svg_filter_color(ink,s.ink);
    bool interpolation = false;
    // Walk only enclosing subtrees. The first applicable color is inherited
    // from the primitive, its ancestors or ultimately the embedding page.
    for (size_t i=index+1; i && (s.current || !interpolation);) {
        const auto& ancestor = nodes[--i];
        if (ancestor.end <= index) continue;
        if (s.current && svg_filter_color(lower(ancestor.value("color")),s.ink)) s.current = false;
        const auto mode = lower(ancestor.value("color-interpolation-filters"));
        if (!interpolation && listed(" srgb linearrgb auto ",mode)) {
            out.linear = mode != "srgb";
            interpolation = true;
        }
    }
    s.object_box = filter.value("filterUnits") != "userSpaceOnUse";
    if (s.width < 1e-7 || s.height < 1e-7 || s.width > 1e9 || s.height > 1e9 ||
        std::abs(s.left)>1e9 || std::abs(s.top)>1e9) return false;
    constexpr const char* keys[]{"x","y","width","height"};
    for (int i=0; i<4; ++i) {
        const auto fraction = [&](std::string_view text, bool box, double& result) {
            if (!svg_style::number(text,result) || std::abs(result)>1e9) return false;
            if (text == "%") result /= 100;
            else if (text.empty() || (!box && text == "px")) {
                if (!box) result = (result - (i == 0 ? s.left : i == 1 ? s.top : 0)) / (i%2 ? s.height : s.width);
            } else return false;
            return i<2 || result>=0;
        };
        if (auto v = filter.value(keys[i]); !v.empty() && !fraction(v,s.object_box,s.region[i])) return false;
        if (auto v = node.value(keys[i]); !v.empty()) {
            if (!fraction(v,false,s.primitive[i])) return false;
            s.specified |= 1u<<i;
        }
    }
    return true;
}

// Translate the common single-input filter chain without copying any filter
// markup or references to the native image decoder. Other chains fall back to
// their source graphic. Each primitive must consume the preceding result.
bool effect(const std::vector<Node>& nodes, size_t index, SvgEffect& out) {
    const auto& filter = nodes[index];
    if (filter.tag != "filter" || filter.value("primitiveUnits") == "objectBoundingBox") return false;
    out.linear = lower(filter.value("color-interpolation-filters")) != "srgb";
    std::string_view last;
    int stage = 0;
    for (size_t i=index+1; i<filter.end; i=nodes[i].end) {
        const auto& n = nodes[i];
        auto input = n.value("in");
        if (!stage) {
            out.alpha_only = input == "SourceAlpha";
            if (!out.alpha_only && !input.empty() && input != "SourceGraphic") return false;
        } else if (!input.empty() && input != last) return false;
        last = n.value("result");
        if (!stage && n.tag == "feOffset") {
            auto x = n.value("dx"), y = n.value("dy");
            if ((!x.empty() && (!number(x,out.x) || !x.empty())) || (!y.empty() && (!number(y,out.y) || !y.empty()))) return false;
            stage = 1;
        } else if (stage < 2 && n.tag == "feGaussianBlur") {
            auto values = n.value("stdDeviation");
            if (!number(values,out.sigma_x) || out.sigma_x < 0) return false;
            out.sigma_y = out.sigma_x;
            if (!values.empty() && (!number(values,out.sigma_y) || out.sigma_y < 0 || !strip(values).empty())) return false;
            if (!n.value("edgeMode").empty() && n.value("edgeMode") != "none") return false;
            stage = 2;
        } else if (stage < 3 && n.tag == "feColorMatrix") {
            if (!n.value("type").empty() && n.value("type") != "matrix") return false;
            auto values = n.value("values");
            for (auto& v : out.matrix) if (!number(values,v) || std::abs(v)>1e5) return false;
            if (!strip(values).empty()) return false;
            if (!n.value("color-interpolation-filters").empty()) out.linear = lower(n.value("color-interpolation-filters")) != "srgb";
            out.color = true;
            stage = 3;
        } else if ((!stage && n.tag == "feFlood") || (stage<3 && (n.tag == "feDiffuseLighting" || n.tag == "feSpecularLighting"))) {
            if (!surface(nodes,i,filter,out)) return false;
            stage = 4;
        } else if (stage == 4 && n.tag == "feComposite" && n.value("operator") == "in" &&
                   n.value("in2") == "SourceAlpha" && !out.x && !out.y && !out.sigma_x && !out.sigma_y) {
            out.surface.mask = true;
            stage = 5;
        } else return false;
    }
    return stage != 0;
}

struct Scene {
    std::vector<Node> nodes;
    std::map<std::string_view,size_t> ids;
    Sheet sheet;
    double width = 0, height = 0, vx = 0, vy = 0, vw = 0, vh = 0;
    bool stretch = false;
    struct Leaf { size_t begin, end, effect, group; };
    size_t group = 0;
    std::vector<Leaf> leaves;
    static constexpr size_t none = std::string_view::npos;

    // No reference reaches Direct2D except a same-image gradient paint.
    // Resolve uses ourselves so depth, fan-out and output bytes are bounded.
    bool validate(size_t index, unsigned depth, unsigned& budget) const {
        if (depth > 48 || !budget) return false;
        --budget;
        const auto& n = nodes[index];
        if (n.tag == "use") {
            auto ref = n.value("href");
            if (ref.empty()) ref = n.value("xlink:href");
            if (!local_ref(ref)) return false;
            auto it = ids.find(ref.substr(1));
            if (it == ids.end() || !listed(" g use path line polygon polyline rect circle ellipse ",nodes[it->second].tag)) return false;
            if (!validate(it->second,depth+1,budget)) return false;
        }
        for (size_t j=index+1; j<n.end; j=nodes[j].end) if (!validate(j,depth+1,budget)) return false;
        return true;
    }

    bool emit(SvgSource& svg, size_t index, size_t fx = none, bool clone = false, bool defs = false) {
        const auto& n = nodes[index];
        const auto& tag = n.tag;
        if (tag == "style" || tag == "filter" || tag == "title" || tag == "desc" || tag.starts_with("fe")) return true;
        // Use expands a local symbol into a group, including inherited paint.
        // Preserve gradient definitions but never paint definition geometry.
        const bool use = tag == "use";
        const bool shape = listed(" path line polygon polyline rect circle ellipse ",tag);
        defs |= tag == "defs";
        if (defs && (shape || use)) return true;
        auto& xml = svg.xml;
        const auto begin = xml.size();
        const auto name = use ? "g"sv : std::string_view(tag);
        xml += '<'; xml += name;
        if (tag == "svg") {
            xml += " xmlns=\"http://www.w3.org/2000/svg\"";
            if (vw) xml += " preserveAspectRatio=\"none\"";
        }
        if (auto filter = n.value("filter"); !filter.empty() && filter != "none") {
            if (!filter.starts_with("url(") || !filter.ends_with(')')) return false;
            const auto ref = strip(filter.substr(4,filter.size()-5));
            if (!local_ref(ref)) return false;
            if (auto it = ids.find(ref.substr(1)); it != ids.end() && nodes[it->second].tag == "filter") { fx = it->second; ++group; }
        }
        for (const auto& [key,value] : n.attr) {
            if ((clone && key == "id") || (use && listed(" x y width height ",key))) continue;
            if (!append_svg_attribute(xml,key,value)) return false;
            if ((key == "fill" || key == "stroke" || key == "stop-color") && value.size() == 12 &&
                lower(value) == "currentcolor") svg.uses_current_color = true;
        }
        if (xml.size() > (1u<<20)) return false;
        if (use) {
            auto ref = n.value("href");
            if (ref.empty()) ref = n.value("xlink:href");
            std::string x="0", y="0";
            if ((!n.value("x").empty() && !svg_style::length(n.value("x"),vw ? vw : svg.width,true,x)) ||
                (!n.value("y").empty() && !svg_style::length(n.value("y"),vh ? vh : svg.height,true,y))) return false;
            xml += "><g transform=\"translate(" + x + " " + y + ")\">";
            if (!emit(svg,ids.at(ref.substr(1)),fx,true)) return false;
            xml += "</g></g>";
        } else if (n.end == index+1) xml += "/>";
        else {
            xml += '>';
            for (size_t i=index+1; i<n.end; i=nodes[i].end) if (!emit(svg,i,fx,clone,defs)) return false;
            xml += "</"; xml += name; xml += '>';
        }
        if (shape) leaves.push_back({begin,xml.size(),fx,group});
        return xml.size() <= (1u<<20);
    }

    bool finish(SvgSource& svg, SvgPageRules* page) {
        if (nodes.empty() || !sheet.compile()) return false;
        std::vector<size_t> ends;
        const auto outer = page ? page->ancestors.size() : 0;
        for (size_t i=0; i<nodes.size(); ++i) {
            auto& node = nodes[i];
            if (i) {
                svg.tags |= SvgSource::bit(node.tag);
                if (const auto id = node.value("id"); !id.empty()) svg.ids |= SvgSource::bit(id);
                auto classes = node.value("class");
                while (!classes.empty()) svg.classes |= SvgSource::bit(word(classes,spaces));
                if (page) {
                    while (!ends.empty() && ends.back() <= i) ends.pop_back();
                    page->ancestors.resize(outer + ends.size());
                    page->ancestors.push_back({node.tag,node.value("id"),node.value("class")});
                    ends.push_back(node.end);
                }
            }
            if (!sheet.apply(node,width,height,vw,vh,svg,page)) {
                if (page) page->ancestors.resize(outer);
                return false;
            }
            node.normalize_paint("fill","fill-opacity");
            node.normalize_paint("stroke","stroke-opacity");
            node.normalize_paint("stop-color","stop-opacity");
            if (auto id = node.value("id"); !id.empty()) {
                if (id.size()>128 || !ids.emplace(id,i).second) return false;
            }
            if (node.tag == "ellipse") {
                auto& a = node.attr;
                if (a.contains("rx") && !a.contains("ry")) a["ry"] = a["rx"];
                if (a.contains("ry") && !a.contains("rx")) a["rx"] = a["ry"];
            }
            for (const auto& [key,value] : node.attr) {
                if ((key == "href" || key == "xlink:href") && (node.tag != "use" || !local_ref(value))) return false;
                if (key == "filter" && value != "none" && (!value.starts_with("url(") || !value.ends_with(')') ||
                    !local_ref(strip(std::string_view(value).substr(4,value.size()-5))))) return false;
            }
        }
        if (page) page->ancestors.resize(outer);
        if (vw && !stretch) {
            svg.view.ratio = vw/vh;
            if (!std::isfinite(svg.view.ratio) || svg.view.ratio <= 0) return false;
        }
        if (!width) width = vw ? (height ? height*vw/vh : vw) : 300;
        if (!height) height = vh ? width*vh/vw : 150;
        if (!(width > 0 && width <= 8192 && height > 0 && height <= 8192)) return false;
        svg.width = static_cast<unsigned>(std::ceil(width));
        svg.height = static_cast<unsigned>(std::ceil(height));
        unsigned budget = 8192;
        if (!validate(0,0,budget) || !emit(svg,0)) return false;
        if (std::none_of(leaves.begin(),leaves.end(),[](const Leaf& l){return l.effect != none;})) return true;
        // Split at filter boundaries in painter order. Every pass includes the
        // original group transforms, inheritance and gradient definitions. The
        // complete result still shares the original 1 MiB markup ceiling.
        const std::string source = std::move(svg.xml);
        svg.xml.clear();
        for (size_t i=0; i<leaves.size();) {
            if (svg.layers.size() >= 8) return false;
            const auto first = i, filter = leaves[i++].effect;
            while (i<leaves.size() && leaves[i].effect == filter && leaves[i].group == leaves[first].group) ++i;
            size_t offset = 0;
            for (size_t j=0;j<leaves.size();++j) if (j<first || j>=i) {
                svg.xml.append(source,offset,leaves[j].begin-offset);
                offset = leaves[j].end;
            }
            svg.xml.append(source,offset);
            if (svg.xml.size() > (1u<<20)) return false;
            SvgEffect op;
            op.surface.left = vx;
            op.surface.top = vy;
            op.surface.width = vw ? vw : svg.width;
            op.surface.height = vh ? vh : svg.height;
            if (filter != none && !effect(nodes,filter,op)) op = {};
            svg.uses_current_color |= op.surface.current;
            op.end = svg.xml.size();
            op.x /= vw ? vw : svg.width;
            op.y /= vh ? vh : svg.height;
            op.sigma_x /= vw ? vw : svg.width;
            op.sigma_y /= vh ? vh : svg.height;
            svg.layers.push_back(op);
        }
        return true;
    }
};
}

bool parse_svg(std::span<const unsigned char> bytes, SvgSource& svg, SvgPageRules* page) {
    if (bytes.empty() || bytes.size() > (1u<<20)) return false;
    svg = {};
    ComPtr<IStream> stream;
    stream.Attach(SHCreateMemStream(bytes.data(), static_cast<UINT>(bytes.size())));
    ComPtr<IXmlReader> reader;
    if (!stream || FAILED(CreateXmlReader(IID_PPV_ARGS(&reader), nullptr)) ||
        FAILED(reader->SetProperty(XmlReaderProperty_DtdProcessing, DtdProcessing_Prohibit)) ||
        FAILED(reader->SetProperty(XmlReaderProperty_MaxElementDepth, 48)) ||
        FAILED(reader->SetInput(stream.Get()))) return false;

    Scene scene;
    auto& nodes = scene.nodes;
    std::vector<size_t> parents;
    XmlNodeType type{};
    HRESULT status;
    size_t attributes = 0;
    while ((status = reader->Read(&type)) == S_OK) {
        if (type == XmlNodeType_ProcessingInstruction || type == XmlNodeType_DocumentType) return false;
        const wchar_t* name = nullptr;
        UINT size = 0;
        if (type == XmlNodeType_EndElement) {
            if (parents.empty()) return false;
            nodes[parents.back()].end = nodes.size();
            parents.pop_back();
            continue;
        }
        const auto parent = parents.empty() ? ""sv : std::string_view(nodes[parents.back()].tag);
        if (type != XmlNodeType_Element) {
            if (parent == "style" && (type == XmlNodeType_Text || type == XmlNodeType_CDATA || type == XmlNodeType_Whitespace)) {
                if (FAILED(reader->GetValue(&name,&size)) || scene.sheet.css.size()+size > 65536) return false;
                scene.sheet.css += ascii(name,size);
            }
            continue;
        }
        if (FAILED(reader->GetQualifiedName(&name, &size)) || !size || size > 32) return false;
        const auto tag = ascii(name, size);
        if (!listed(" svg g path line polygon polyline rect circle ellipse defs linearGradient radialGradient stop title desc "
                    "style use filter feOffset feGaussianBlur feColorMatrix feFlood feComposite feDiffuseLighting "
                    "feSpecularLighting feDistantLight fePointLight feSpotLight ",tag)) return false;
        const bool root = nodes.empty();
        if (nodes.size() >= 4096 || (root != (tag == "svg")) || (!root && parents.empty())) return false;
        if (parent == "style" || parent == "title" || parent == "desc") return false;
        const bool light = listed(" feDistantLight fePointLight feSpotLight ",tag);
        if (parent.starts_with("fe")) {
            if (!light || (parent != "feDiffuseLighting" && parent != "feSpecularLighting")) return false;
        } else if (light || (parent == "filter") != tag.starts_with("fe")) return false;
        if (listed(" path line polygon polyline rect circle ellipse use ",parent) && tag != "title" && tag != "desc") return false;
        const bool empty = reader->IsEmptyElement();
        if (!empty) parents.push_back(nodes.size());
        Node& node = nodes.emplace_back();
        node.tag = tag;
        node.end = nodes.size();
        if (tag == "style") scene.sheet.css += '\n';
        HRESULT attr = reader->MoveToFirstAttribute();
        for (; attr == S_OK; attr = reader->MoveToNextAttribute()) {
            if (++attributes>32768 || node.attr.size()>=128) return false;
            if (FAILED(reader->GetQualifiedName(&name, &size))) return false;
            if (size > 40) continue;
            const auto key = ascii(name, size);
            if (key.starts_with("on")) return false;
            const wchar_t* raw = nullptr;
            if (FAILED(reader->GetValue(&raw, &size)) || size > 262144) return false;
            const auto value = ascii(raw, size);
            auto v = strip(value);
            if (root && key == "preserveAspectRatio") {
                const auto split = v.find_first_of(spaces);
                const auto align = v.substr(0,split);
                scene.stretch = align == "none";
                if (align.size() == 8 && align.front() == 'x' && align[4] == 'Y') {
                    auto axis = [](std::string_view s) { return s == "Min" ? 0.0 : s == "Max" ? 1.0 : 0.5; };
                    svg.view.align_x = axis(align.substr(1,3));
                    svg.view.align_y = axis(align.substr(5,3));
                    svg.view.slice = split != v.npos && strip(v.substr(split)) == "slice";
                }
                continue;
            }
            if (root && (key == "width" || key == "height")) {
                if (!intrinsic_length(v,key == "width" ? scene.width : scene.height)) return false;
                continue;
            }
            if (root && key == "viewBox") {
                auto view = v;
                if (!number(view,scene.vx) || !number(view,scene.vy) || !number(view,scene.vw) || !number(view,scene.vh) ||
                    !strip(view).empty() || scene.vw <= 0 || scene.vh <= 0) return false;
            }
            if (key == "fill-opacity" || key == "stroke-opacity" || key == "stop-opacity" || key == "flood-opacity" || key == "opacity") {
                std::string normalized;
                if (svg_style::numeric(key,v,normalized)) node.attr[key] = std::move(normalized);
            } else node.attr[key] = v;
        }
        if (FAILED(attr) || FAILED(reader->MoveToElement())) return false;
    }
    return status == S_FALSE && parents.empty() && scene.finish(svg,page);
}
}
