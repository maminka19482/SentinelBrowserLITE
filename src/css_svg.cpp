#include "css_svg.h"
#include <litehtml/css_parser.h>
#include <litehtml/html.h>
#include <array>

namespace litehtml {
// These are the renderer's CSS Images and Backgrounds parsers.
bool parse_bg_image(const css_token&, image&, document_container*);
bool parse_bg_size(const css_token_vector&, int&, css_size&);

namespace {
using Key = Interaction;
using Origin = svg_origin;
using Repeat = svg_repeat;
constexpr Key fill_keys[] = {Key::fill_color, Key::fill_image, Key::fill_origin, Key::fill_position, Key::fill_size, Key::fill_repeat};
constexpr Key stroke_keys[] = {Key::stroke_color, Key::stroke_image, Key::stroke_origin, Key::stroke_position, Key::stroke_size, Key::stroke_repeat};

template<class T, size_t N>
bool choose(const css_token& t, T& out, const char* const (&names)[N]) {
    const auto id = t.ident();
    for(size_t i = 0; i < N; ++i) if(id == names[i]) {
        out = static_cast<T>(i);
        return true;
    }
    return false;
}

bool repetition(const css_token_vector& v, int& at, svg_layer& layer) {
    static constexpr const char* modes[] = {"repeat", "space", "round", "no-repeat"};
    const auto word = v[at].ident();
    if(word == "repeat-x" || word == "repeat-y") {
        layer.x = word == "repeat-x" ? Repeat::repeat : Repeat::none;
        layer.y = word == "repeat-y" ? Repeat::repeat : Repeat::none;
        ++at;
        return true;
    }
    if(!choose(v[at], layer.x, modes)) return false;
    layer.y = layer.x;
    if(++at < int(v.size()) && choose(v[at], layer.y, modes)) ++at;
    return true;
}

bool position(const css_token_vector& v, int& at, object_position_value& result) {
    // Three- and four-component positions give offsets relative to a named
    // edge. Keep the reference edge until the actual tile size is known.
    if(at + 2 < int(v.size())) {
        int i = at;
        bool horizontal = false, vertical = false, center = false;
        object_position_value pos;
        for(int axis = 0; axis < 2 && i < int(v.size()); ++axis) {
            const auto word = v[i++].ident();
            if(word == "center" && !center) { center = true; continue; }
            const bool x = word == "left" || word == "right";
            if(x ? horizontal : vertical || !is_one_of(word, "top", "bottom")) break;
            (x ? horizontal : vertical) = true;
            (x ? pos.right : pos.bottom) = word == "right" || word == "bottom";
            auto& distance = x ? pos.x : pos.y;
            if(i < int(v.size()) && distance.from_token(v[i], f_length_percentage)) ++i;
            else distance = css_length(0);
        }
        if(i - at >= 3 && int(horizontal) + int(vertical) + int(center) == 2) {
            at = i;
            result = pos;
            return true;
        }
    }
    return parse_bg_position(v, at, result.x, result.y, true);
}

bool local_paint(const css_token& t, svg_paint& out) {
    std::string ref;
    if(!parse_url(t, ref) || ref.size() < 2 || ref[0] != '#' ||
       ref.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-.", 1) != ref.npos) return false;
    out = svg_paint::from_url(std::move(ref));
    return true;
}

bool parse_layer(const css_token_vector& v, int field, svg_layer& layer, svg_paint& color, bool last,
                 document_container* container) {
    if(v.empty()) return false;
    constexpr const char* boxes[] = {"match-parent", "fill-box", "stroke-box", "content-box", "padding-box", "border-box"};
    const bool shorthand = field < 0;
    bool image = false, origin = false, clip = false, pos = false, size = false, repeat = false, paint = false;
    for(int i = 0; i < int(v.size());) {
        const auto& token = v[i];
        web_color c;
        if((shorthand || field == 0) && last && !paint && parse_color(token, c, container)) {
            color = svg_paint(c);
            paint = true;
            ++i;
        } else if((shorthand || field == 1) && !image && parse_bg_image(token, layer.source, container)) {
            if(layer.source.type == image::type_url && !layer.source.url.empty() && layer.source.url[0] == '#') return false;
            image = true;
            ++i;
        } else if((shorthand || field == 2) && !origin && choose(token, layer.origin, boxes)) {
            origin = true;
            ++i;
        } else if(shorthand && origin && !clip && choose(token, layer.clip, boxes)) {
            clip = true;
            ++i;
        } else if((shorthand || field == 3) && !pos && position(v, i, layer.position)) {
            pos = true;
            if(shorthand && i < int(v.size()) && v[i].ch == '/') {
                if(!parse_bg_size(v, ++i, layer.size)) return false;
                size = true;
            }
        } else if(field == 4 && !size && parse_bg_size(v, i, layer.size)) size = true;
        else if((shorthand || field == 5) && !repeat && repetition(v, i, layer)) repeat = true;
        else return false;
    }
    return true;
}
}

bool is_svg_paint_property(string_id name) {
    if(name == _fill_) return true;
    const auto key = static_cast<Key>(interaction_property_index(name));
    return key == Key::stroke || key == Key::fill_color || key == Key::stroke_color ||
           (key >= Key::fill_image && key <= Key::stroke_align);
}

void style::parse_svg_paint(string_id name, const css_token_vector& v, const std::string& base,
                            bool important, bool vars, document_container* container) {
    if(v.empty() || v.size() > 256) return;
    const auto key = static_cast<Key>(interaction_property_index(name));
    const bool fill = name == _fill_ || key == Key::fill_color || (key >= Key::fill_image && key <= Key::fill_repeat);
    const bool shorthand = name == _fill_ || key == Key::stroke;
    const auto& keys = fill ? fill_keys : stroke_keys;
    const auto single = v.size() == 1 ? v.front().ident() : std::string();
    const auto emit = [&](string_id id, const property_value& value) {
        add_parsed_property(id, value);
        if(id == interaction_id(Key::fill_color)) add_parsed_property(_fill_, value);
    };
    if(vars || is_one_of(single, "inherit", "initial", "unset")) {
        const auto wide = [&](string_id id) {
            if(vars) {
                property_value pending(v, important, true);
                if(name != id) pending.m_var_shorthand = name;
                emit(id, pending);
            } else if(single == "initial") emit(id, property_value(css_wide::initial, important));
            else emit(id, property_value(inherit{}, important));
        };
        if(shorthand) for(auto k : keys) wide(interaction_id(k));
        else wide(name);
        return;
    }
    if(key == Key::shape_rendering || key == Key::stroke_align) {
        if(key == Key::shape_rendering ? is_one_of(single, "auto", "optimizespeed", "crispedges", "geometricprecision")
                                       : is_one_of(single, "center", "inset", "outset"))
            emit(name, property_value(single, important));
        return;
    }
    if(key == Key::paint_order) {
        if(single == "normal") return emit(name, property_value(single, important));
        unsigned seen = 0;
        for(const auto& t : v) {
            const auto word = t.ident();
            const unsigned part = word == "fill" ? 1 : word == "stroke" ? 2 : word == "markers" ? 4 : 0;
            if(!part || (seen & part)) return;
            seen |= part;
        }
        return emit(name, property_value(lowcase(get_repr(v,0,-1,true)), important));
    }
    int field = -1;
    if(!shorthand) {
        const auto it = std::find(std::begin(keys), std::end(keys), key);
        if(it == std::end(keys)) return;
        field = int(it - keys);
    }
    auto data = std::make_shared<svg_layers>();
    svg_paint color = svg_paint::none();
    if(shorthand && v.size() == 1 && local_paint(v.front(),color)) {
        data->layers.emplace_back();
    } else {
        // A bare stroke URL names an SVG paint server. Only same-document
        // references are available. Explicit CSS image layers use page loading.
        std::string ref;
        if(key == Key::stroke && v.size() == 1 && parse_url(v[0],ref)) return;
        const auto layers = parse_comma_separated_list(v);
        if(layers.empty() || layers.size() > 16 || (field == 0 && layers.size() != 1)) return;
        for(const auto& layer : layers)
            if(!parse_layer(layer, field, data->layers.emplace_back(), color, &layer == &layers.back(), container)) return;
    }
    data->baseurl = base;
    const property_value list(svg_layer_ptr(std::move(data)), important);
    for(int i = 0; i < int(std::size(keys)); ++i) if(shorthand || i == field)
        emit(interaction_id(keys[i]), i ? list : property_value(color,important));
}
}
