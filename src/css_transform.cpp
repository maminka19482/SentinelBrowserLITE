#include "css_transform.h"
#include "css_filters.h"
#include "css_offset.h"
#include <litehtml/document.h>
#include <litehtml/document_container.h>
#include <litehtml/html.h>
#include <litehtml/html_tag.h>
#include <litehtml/render_item.h>
#include <litehtml/style.h>

#include <algorithm>
#include <cmath>
#include <variant>

namespace litehtml {
namespace {
using Key = TransformOption;
constexpr double radians = 0.017453292519943295;

// Column-major, in CSS matrix3d() argument order. Postmultiplication gives
// the same right-to-left application order as a CSS transform list.
struct Matrix {
    double m[16]{1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    Matrix operator*(const Matrix& b) const {
        Matrix out;
        for(int i=0; i<16; ++i) {
            const int col = i / 4 * 4, row = i % 4;
            out.m[i] = m[row]*b.m[col] + m[row+4]*b.m[col+1] + m[row+8]*b.m[col+2] + m[row+12]*b.m[col+3];
        }
        return out;
    }
    static Matrix translate(double x, double y, double z = 0) {
        Matrix a;
        a.m[12] = x; a.m[13] = y; a.m[14] = z;
        return a;
    }
    static Matrix perspective(double distance) {
        Matrix a;
        a.m[11] = -1. / std::max(distance, 1.);
        return a;
    }
    bool singular() const {
        // Check the whole 4x4 matrix, including the z axis. A scaleZ(0)
        // still projects a nonempty x/y rectangle but must not be painted.
        const auto minor = [&](int a, int b, int c, int d) {
            return m[a]*m[d] - m[b]*m[c];
        };
        const double det = minor(0,1,4,5)*minor(10,11,14,15)
                         - minor(0,2,4,6)*minor(9,11,13,15)
                         + minor(0,3,4,7)*minor(9,10,13,14)
                         + minor(1,2,5,6)*minor(8,11,12,15)
                         - minor(1,3,5,7)*minor(8,10,12,14)
                         + minor(2,3,6,7)*minor(8,9,12,13);
        return !std::isfinite(det) || det == 0;
    }
    static Matrix rotate(double x, double y, double z, double angle) {
        const double length = std::hypot(x,y,z);
        if(length == 0) return {};
        x /= length; y /= length; z /= length;
        const double s = std::sin(angle), c = std::cos(angle), d = 1-c;
        return {{c+x*x*d, y*x*d+z*s, z*x*d-y*s, 0,
                 x*y*d-z*s, c+y*y*d, z*y*d+x*s, 0,
                 x*z*d+y*s, y*z*d-x*s, c+z*z*d, 0, 0,0,0,1}};
    }
};
struct Translation { css_length x{0}, y{0}, z{0}; };
struct Perspective { css_length distance; };
using Operation = std::variant<Matrix, Translation, Perspective, offset_ptr>;

bool scalar(const css_token& token, double& value, bool percent = false) {
    css_length number;
    if(!number.from_token(token, percent ? f_number | f_percentage : f_number)) return false;
    value = number.val() / (number.units() == css_units_percentage ? 100. : 1.);
    return std::isfinite(value);
}

bool angle(const css_token& token, double& value, bool zero) {
    float degrees;
    if((token.type == NUMBER && (!zero || token.n.number != 0)) || !parse_angle(token, degrees) || !std::isfinite(degrees)) return false;
    value = radians * std::remainder(degrees,360.);
    return true;
}

bool parse_color_filter(const css_token& token, color_filter& effect) {
    if(token.type != CV_FUNCTION || token.value.size() > 1) return false;
    const auto name = lowcase(token.name());
    if(name == "hue-rotate") {
        double theta = 0;
        if(!token.value.empty() && !angle(token.value.front(),theta,true)) return false;
        const float c = float(std::cos(theta)), s = float(std::sin(theta));
        effect = {{{.213f+.787f*c-.213f*s,.715f-.715f*c-.715f*s,.072f-.072f*c+.928f*s},
                   {.213f-.213f*c+.143f*s,.715f+.285f*c+.140f*s,.072f-.072f*c-.283f*s},
                   {.213f-.213f*c-.787f*s,.715f-.715f*c+.715f*s,.072f+.928f*c+.072f*s}}};
        return true;
    }
    double number = 1;
    if(!token.value.empty() && (!scalar(token.value.front(),number,true) || number < 0)) return false;
    const float amount = float(number), limited = std::min(amount,1.f);
    if(name == "opacity") effect.opacity = limited;
    else if(is_one_of(name,"brightness","contrast","invert")) {
        const float gain = name == "invert" ? 1 - 2*limited : amount;
        for(int i=0; i<3; ++i) effect.matrix[i][i] = gain;
        if(name != "brightness") effect.bias = (1 - gain) * .5f;
    } else if(is_one_of(name,"saturate","grayscale","sepia")) {
        // Filter Effects 1 section 14. Grayscale and saturate intentionally
        // use different coefficients in the SVG equivalents.
        constexpr float gray[]{.2126f,.7152f,.0722f}, luma[]{.213f,.715f,.072f};
        constexpr float sepia[3][3]{{.393f,.769f,.189f},{.349f,.686f,.168f},{.272f,.534f,.131f}};
        const float t = name == "saturate" ? 1 - amount : limited;
        for(int i=0; i<3; ++i) for(int j=0; j<3; ++j) {
            const float target = name == "sepia" ? sepia[i][j] : name == "grayscale" ? gray[j] : luma[j];
            effect.matrix[i][j] += t * (target - effect.matrix[i][j]);
        }
    } else return false;
    return true;
}

bool parse_function(std::string name, const css_token_vector& args, bool individual, Operation& operation) {
    if(args.empty()) return false;
    const size_t step = individual ? 1 : 2;
    if(!individual) {
        if(args.size() % 2 == 0) return false;
        for(size_t i=1; i<args.size(); i+=2) if(args[i].type != COMMA) return false;
    }
    const auto count = (args.size()+step-1)/step;
    const auto arg = [&](size_t i) -> const css_token& { return args[i*step]; };
    if(is_one_of(name,"translate","translatex","translatey","translatez","translate3d")) {
        Translation t;
        if(name == "translate" || name == "translate3d") {
            if(name == "translate3d" ? count != 3 : count > (individual ? 3u : 2u)) return false;
            if(!t.x.from_token(arg(0),f_length_percentage) || (count > 1 && !t.y.from_token(arg(1),f_length_percentage)) ||
               (count > 2 && !t.z.from_token(arg(2),f_length))) return false;
        } else if(count != 1 || !(name == "translatex" ? t.x : name == "translatey" ? t.y : t.z)
                   .from_token(arg(0),name == "translatez" ? f_length : f_length_percentage)) return false;
        operation = std::move(t);
    } else if(is_one_of(name,"scale","scalex","scaley","scalez","scale3d")) {
        Matrix a;
        if(name == "scale" || name == "scale3d") {
            if(name == "scale3d" ? count != 3 : count > (individual ? 3u : 2u)) return false;
            if(!scalar(arg(0),a.m[0],true) || (count > 1 && !scalar(arg(1),a.m[5],true)) ||
               (count > 2 && !scalar(arg(2),a.m[10],true))) return false;
            if(count == 1) a.m[5] = a.m[0];
        } else if(count != 1 || !scalar(arg(0),a.m[name == "scalex" ? 0 : name == "scaley" ? 5 : 10],true)) return false;
        operation = a;
    } else if(is_one_of(name,"rotate","rotatex","rotatey","rotatez","rotate3d")) {
        double theta = 0, x = 0, y = 0, z = 1;
        if((individual && count == 4) || name == "rotate3d") {
            if(count != 4) return false;
            const bool first = individual && angle(arg(0),theta,false);
            if((!first && !angle(arg(3),theta,!individual)) || !scalar(arg(first),x) ||
               !scalar(arg(first+1),y) || !scalar(arg(first+2),z)) return false;
        } else {
            if(individual && count == 2) {
                const bool first = angle(arg(0),theta,false);
                if(!first && !angle(arg(1),theta,false)) return false;
                const auto axis = arg(first).ident();
                if(!is_one_of(axis,"x","y","z")) return false;
                name += axis;
            } else if(count != 1 || !angle(arg(0),theta,!individual)) return false;
            if(name == "rotatex") { x = 1; z = 0; }
            if(name == "rotatey") { y = 1; z = 0; }
        }
        operation = Matrix::rotate(x,y,z,theta);
    } else if(is_one_of(name,"skew","skewx","skewy")) {
        double a, b = 0;
        if(count > (name == "skew" ? 2u : 1u) || !angle(arg(0),a,true) || (count == 2 && !angle(arg(1),b,true))) return false;
        if(name == "skewy") std::swap(a,b);
        Matrix m;
        m.m[4] = std::tan(a); m.m[1] = std::tan(b);
        operation = m;
    } else if(name == "matrix" || name == "matrix3d") {
        if(count != (name == "matrix" ? 6u : 16u)) return false;
        Matrix m;
        constexpr int indices[] = {0,1,4,5,12,13};
        for(size_t i=0; i<count; ++i) if(!scalar(arg(i),m.m[count == 6 ? indices[i] : i])) return false;
        operation = m;
    } else if(name == "perspective") {
        if(count != 1) return false;
        if(arg(0).ident() == "none") operation = Matrix{};
        else {
            Perspective p;
            if(!p.distance.from_token(arg(0), f_length | f_positive)) return false;
            operation = std::move(p);
        }
    } else return false;
    return true;
}
}

struct transform_functions {
    std::vector<Operation> functions;
    color_filters filters;
};
struct transform_style {
    std::shared_ptr<const transform_functions> foreground, backdrop;
    int_vector background_modes;
    bool isolate = false;
    std::vector<Operation> functions;
    css_length x{50,css_units_percentage}, y{50,css_units_percentage}, z{0};
    css_length perspective_x{50,css_units_percentage}, perspective_y{50,css_units_percentage};
    double perspective = -1;
    bool content = false, preserve = false, hide_back = false, singular = false;
    unsigned char hints = 0;
};

namespace {
bool preserves_depth(const css_properties& css, const transform_style& style) {
    // Grouping properties require the children to be composited together
    // before applying the parent's transform, even with preserve-3d.
    return style.preserve && !style.isolate && !style.foreground && !style.backdrop && css.get_opacity() == 1 && !css.has_clip_path() &&
           !css.contains_paint() && css.get_mask().is_empty() &&
           css.get_mix_blend_mode() == mix_blend_mode_normal &&
           is_one_of(css.get_overflow_x(),overflow_visible,overflow_clip) &&
           is_one_of(css.get_overflow_y(),overflow_visible,overflow_clip);
}
}
bool transforms_geometry(const transform_style& t, const render_item* item) {
    if(!t.functions.empty() || t.perspective >= 0 || t.preserve) return true;
    if(!t.hide_back || !item) return t.hide_back;
    // Backface visibility alone only establishes a containing block in a
    // 3D rendering context. During style collection the tree may not exist.
    const auto parent = item->parent();
    const auto* style = parent ? parent->css().get_transform() : nullptr;
    return style && preserves_depth(parent->css(),*style) && parent->has_transform();
}
bool has_change_hint(const transform_style* t, ChangeHint flag) { return t && (t->hints & flag); }

void style::parse_transform(string_id name, const css_token_vector& tokens, bool important, bool vars) {
    if(tokens.empty()) return;
    const auto key = static_cast<Key>(transform_property_index(name));
    const auto id = tokens.size() == 1 ? tokens.front().ident() : std::string();
    const auto store = [&](const property_value& value) {
        if(key==Key::offset) {
            for(auto longhand : {Key::offset_position,Key::offset_path,Key::offset_distance,Key::offset_rotate,Key::offset_anchor})
                add_parsed_property(transform_id(longhand),value);
        } else add_parsed_property(name,value);
    };
    if(vars) {
        property_value pending(tokens,important,true);
        if(key==Key::offset) pending.m_var_shorthand=name;
        return store(pending);
    }
    const auto emit = [&](const auto& value) { store(property_value(value,important)); };
    if(id == "inherit") return emit(inherit{});
    if(is_one_of(id,"initial","unset","revert","revert-layer")) return emit(invalid{});
    if(key>=Key::offset && key<=Key::offset_anchor) {
        auto path=parse_offset(key,tokens);
        if(!path) return;
        auto value=std::make_shared<transform_functions>();
        value->functions.emplace_back(std::move(path));
        return emit(std::shared_ptr<const transform_functions>(std::move(value)));
    }
    if(key == Key::isolation) {
        if(is_one_of(id,"auto","isolate")) emit(id);
        return;
    }
    if(key == Key::background_blend) {
        if(tokens.size()%2 != 1) return;
        int_vector modes;
        const css_values allowed(mix_blend_mode_strings);
        for(size_t i=0; i<tokens.size(); i+=2) {
            if(i && tokens[i-1].type != COMMA) return;
            const auto mode = allowed.value_index(tokens[i].ident());
            // plus-lighter and plus-darker are compositing operators, usable
            // with mix-blend-mode but outside the background <blend-mode> list.
            if(!mode || *mode > mix_blend_mode_luminosity) return;
            modes.push_back(*mode);
        }
        return emit(modes);
    }
    if(key == Key::will_change) {
        if(id == "auto") return emit(invalid{});
        if(tokens.size() % 2 == 0) return;
        int flags = 0;
        for(size_t i=0; i<tokens.size(); i+=2) {
            if((i && tokens[i-1].type != COMMA) || tokens[i].type != IDENT) return;
            const auto feature = tokens[i].ident();
            if(is_one_of(feature,"none","all","auto","will-change","default","initial","inherit","unset","revert","revert-layer")) return;
            if(is_one_of(feature,"transform","translate","rotate","scale","perspective","transform-style","filter",
                         "backdrop-filter","contain","offset-path","offset")) flags |= hint_stack | hint_absolute | hint_fixed;
            else if(is_one_of(feature,"opacity","isolation","mix-blend-mode","mask","mask-image","clip-path")) flags |= hint_stack;
            else if(feature == "position") flags |= hint_absolute | hint_stack;
        }
        // Other valid hints (including contents and scroll-position) need no
        // extra resources on the bounded, immediate-mode paint path.
        return emit(flags);
    }
    if(key == Key::origin || key == Key::perspective_origin) {
        if(tokens.size() > (key == Key::origin ? 3u : 2u)) return;
        length_vector coordinates{0,0,0};
        int i=0;
        if(!parse_bg_position(tokens,i,coordinates[0],coordinates[1],true)) return;
        if(i != int(tokens.size()) && !(i == 2 && tokens.size() == 3 && coordinates[2].from_token(tokens[2],f_length))) return;
        return emit(coordinates);
    }
    if(key == Key::box || key == Key::style || key == Key::backface) {
        if((key == Key::box && is_one_of(id,"border-box","content-box","fill-box","stroke-box","view-box")) ||
           (key == Key::style && is_one_of(id,"flat","preserve-3d")) ||
           (key == Key::backface && is_one_of(id,"visible","hidden"))) emit(id);
        return;
    }
    if(id == "none") return emit(invalid{});
    if(key == Key::perspective) {
        css_length distance;
        if(tokens.size() == 1 && distance.from_token(tokens.front(),f_length | f_positive)) emit(distance);
        return;
    }
    auto value = std::make_shared<transform_functions>();
    if(key == Key::filter || key == Key::backdrop_filter) {
        if(tokens.size() > 32) return;
        value->filters.reserve(tokens.size());
        for(const auto& fn : tokens) if(!parse_color_filter(fn,value->filters.emplace_back())) return;
    } else if(key == Key::list) {
        for(const auto& token : tokens) {
            if(token.type != CV_FUNCTION || !parse_function(lowcase(token.name()),token.value,false,value->functions.emplace_back())) return;
        }
    } else if(!parse_function(_s(name),tokens,true,value->functions.emplace_back())) return;
    emit(std::shared_ptr<const transform_functions>(std::move(value)));
}
std::shared_ptr<const transform_style> compute_transform(const html_tag* el, const font_metrics& metrics) {
    const auto property = [&](Key key) -> const property_value* {
        const auto id = transform_id(key);
        for(auto tag = el; tag; tag = dynamic_cast<const html_tag*>(tag->parent().get())) {
            const auto* value = tag->specified_property(id);
            if(!value || value->m_has_var || value->is<invalid>()) break;
            if(!value->is<inherit>()) return value;
        }
        return nullptr;
    };
    const auto keyword = [&](Key key) -> std::string_view {
        const auto* value = property(key);
        return value && value->is<std::string>() ? std::string_view(value->get<std::string>()) : std::string_view{};
    };
    // Do not allocate storage for elements with default transforms. Origin and
    // reference box only affect an element with an actual transform.
    using List = std::shared_ptr<const transform_functions>;
    const property_value* parts[]{property(Key::translate),property(Key::rotate),property(Key::scale),property(Key::list)};
    const auto* path = property(Key::offset_path);
    offset_ptr offset;
    if(path) {
        const auto get=[](const property_value* value) -> const offset_values* {
            if(!value || !value->is<List>()) return nullptr;
            const auto& ops=value->get<List>()->functions;
            if(ops.empty()) return nullptr;
            const auto* p=std::get_if<offset_ptr>(&ops.front());
            return p ? p->get() : nullptr;
        };
        offset=compute_offset(el,metrics,{get(property(Key::offset_position)),get(path),get(property(Key::offset_distance)),
                                           get(property(Key::offset_rotate)),get(property(Key::offset_anchor))});
    }
    const auto* depth = property(Key::perspective);
    const auto* change = property(Key::will_change);
    const auto filter = [&](Key key) -> List {
        const auto* value = property(key);
        return value && value->is<List>() ? value->get<List>() : nullptr;
    };
    const auto* modes = property(Key::background_blend);
    const bool has_modes = modes && modes->is<int_vector>() &&
        std::any_of(modes->get<int_vector>().begin(),modes->get<int_vector>().end(),[](int m) { return m != mix_blend_mode_normal; });
    const bool isolate = keyword(Key::isolation) == "isolate";
    auto foreground = filter(Key::filter), backdrop = filter(Key::backdrop_filter);
    int hints = change && change->is<int>() ? change->get<int>() : 0;
    if(isolate) hints |= hint_stack;
    if(foreground || backdrop) {
        hints |= hint_stack;
        if(!el->is_root()) hints |= hint_absolute | hint_fixed;
    }
    const bool preserve = keyword(Key::style) == "preserve-3d", hide = keyword(Key::backface) == "hidden";
    if(!parts[0] && !parts[1] && !parts[2] && !parts[3] && !depth && !preserve && !hide && !hints && !offset && !has_modes) return {};
    const auto doc = el->get_document();
    auto result = std::make_shared<transform_style>();
    result->isolate = isolate;
    if(has_modes) result->background_modes = modes->get<int_vector>();
    result->foreground = std::move(foreground);
    result->backdrop = std::move(backdrop);
    result->content = is_one_of(keyword(Key::box),"content-box","fill-box");
    result->preserve = preserve;
    result->hide_back = hide;
    result->hints = static_cast<unsigned char>(hints);
    const auto resolve = [&](css_length& length) { doc->cvt_units(length,metrics,0_px); };
    const auto origin = [&](Key key, css_length& x, css_length& y, css_length* z) {
        const auto* value = property(key);
        if(!value || !value->is<length_vector>()) return;
        const auto& v = value->get<length_vector>();
        x = v[0]; y = v[1];
        resolve(x); resolve(y);
        if(z) { *z = v[2]; resolve(*z); }
    };
    origin(Key::origin,result->x,result->y,&result->z);
    if(depth && depth->is<css_length>()) {
        auto length = depth->get<css_length>();
        resolve(length);
        result->perspective = length.calc_percent(0_px).value();
        origin(Key::perspective_origin,result->perspective_x,result->perspective_y,nullptr);
    }
    for(size_t i=0; i<std::size(parts); ++i) {
        if(i==3 && offset) result->functions.emplace_back(std::move(offset));
        auto* part=parts[i];
        if(!part || !part->is<List>()) continue;
        for(auto op : part->get<List>()->functions) {
            if(auto* t = std::get_if<Translation>(&op)) {
                resolve(t->x); resolve(t->y); resolve(t->z);
            } else if(auto* p = std::get_if<Perspective>(&op)) {
                resolve(p->distance);
                op = Matrix::perspective(p->distance.calc_percent(0_px).value());
            }
            if(!result->functions.empty() && std::holds_alternative<Matrix>(op)) {
                if(auto* last = std::get_if<Matrix>(&result->functions.back())) {
                    *last = *last * std::get<Matrix>(op);
                    continue;
                }
            }
            result->functions.push_back(std::move(op));
        }
    }
    for(const auto& op : result->functions)
        if(const auto* matrix = std::get_if<Matrix>(&op); matrix && matrix->singular()) result->singular = true;
    return result;
}

std::string transform_signature(const transform_style& style) {
    std::string out;
    const auto add = [&](const css_length& v) { out += v.to_string(); out += ' '; };
    add(style.x); add(style.y); add(style.z); add(style.perspective_x); add(style.perspective_y);
    out += std::to_string(style.perspective);
    out += char('0' + style.content + 2*style.preserve + 4*style.hide_back);
    out += char('0' + style.hints);
    out += char('0' + style.isolate);
    for(int mode : style.background_modes) out += char('A'+mode);
    out += ';';
    for(const auto* list : {style.foreground.get(),style.backdrop.get()}) {
        out += char(list ? list->filters.size() : 0);
        if(list) for(const auto& f : list->filters) {
            out.append(reinterpret_cast<const char*>(f.matrix),sizeof(f.matrix));
            out.append(reinterpret_cast<const char*>(&f.bias),sizeof(f.bias));
            out.append(reinterpret_cast<const char*>(&f.opacity),sizeof(f.opacity));
        }
    }
    for(const auto& op : style.functions) {
        if(const auto* t = std::get_if<Translation>(&op)) {
            out += 'T'; add(t->x); add(t->y); add(t->z);
        } else if(const auto* p = std::get_if<offset_ptr>(&op)) {
            append_offset_signature(out,**p);
        } else {
            const auto& m = std::get<Matrix>(op).m;
            out += 'M'; out.append(reinterpret_cast<const char*>(m), sizeof(m));
        }
    }
    return out;
}

namespace {
Matrix local_matrix(const render_item& item, const transform_style& style, pixel_t left, pixel_t top, bool camera) {
    position ref = style.content ? item.pos() : position(item.content_left(),item.content_top(),item.content_width(),item.content_height());
    const double x = left.value() + ref.x.value() + (camera ? style.perspective_x : style.x).calc_percent(ref.width).value();
    const double y = top.value() + ref.y.value() + (camera ? style.perspective_y : style.y).calc_percent(ref.height).value();
    if(camera) return Matrix::translate(x,y) * Matrix::perspective(style.perspective) * Matrix::translate(-x,-y);
    const double z = style.z.calc_percent(0_px).value();
    Matrix m = Matrix::translate(x,y,z);
    for(const auto& op : style.functions) {
        if(const auto* t = std::get_if<Translation>(&op)) {
            m = m * Matrix::translate(t->x.calc_percent(ref.width).value(),t->y.calc_percent(ref.height).value(),
                                      t->z.calc_percent(0_px).value());
        } else if(const auto* p = std::get_if<offset_ptr>(&op)) {
            const auto ox=x-left.value(), oy=y-top.value();
            const auto point=sample_offset(item,ref,ox,oy,**p);
            m=m * Matrix::translate(point.x-ox,point.y-oy) * Matrix::rotate(0,0,1,point.angle)
                * Matrix::translate(ox-point.anchor_x,oy-point.anchor_y);
        } else m = m * std::get<Matrix>(op);
    }
    return m * Matrix::translate(-x,-y,-z);
}
}

projection project_item(const render_item& item, pixel_t x, pixel_t y, bool ancestors) {
    Matrix result;
    const double center_x = x.value()+item.content_left().value()+item.content_width().value()*.5;
    const double center_y = y.value()+item.content_top().value()+item.content_height().value()*.5;
    bool hide_back = false, visible = true;
    for(const render_item* node=&item; node; ) {
        const auto* style = node->has_transform() ? node->css().get_transform() : nullptr;
        if(node != &item) {
            // A parent's perspective acts on its children before flattening.
            if(style && style->perspective >= 0) result = local_matrix(*node,*style,x,y,true) * result;
            if(!ancestors) break;
            if(!style || !preserves_depth(node->css(),*style)) {
                if(hide_back && result.m[10] < 0) visible = false;
                hide_back = false;
                result.m[2] = result.m[6] = result.m[14] = 0;
                result.m[10] = 1;
            }
        }
        if(style) {
            if(style->singular) visible = false;
            hide_back |= style->hide_back;
            result = local_matrix(*node,*style,x,y,false) * result;
        }
        if(node->is_viewport_fixed()) break;
        node = node->parent().get();
        if(node) {
            x -= node->pos().x - node->get_scroll_left();
            y -= node->pos().y - node->get_scroll_top();
        }
    }
    const auto& m = result.m;
    projection plane{{m[0],m[4],m[12], m[1],m[5],m[13], m[3],m[7],m[15]}};
    plane.center_x = center_x; plane.center_y = center_y;
    plane.visible = visible && !(hide_back && m[10] < 0);
    return plane;
}

bool projection::map(double& x, double& y) const {
    const double w = m[6]*x + m[7]*y + m[8];
    if(!(w > 0)) return false;
    const double px = (m[0]*x + m[1]*y + m[2])/w;
    y = (m[3]*x + m[4]*y + m[5])/w;
    x = px;
    return std::isfinite(x) && std::isfinite(y);
}

bool projection::invert(projection& result) const {
    if(!visible) return false;
    const auto [a,b,c,d,e,f,g,h,i] = m;
    const double det = a*(e*i-f*h) + b*(f*g-d*i) + c*(d*h-e*g);
    if(!std::isfinite(det) || std::abs(det) < 1e-14) return false;
    result.m = {e*i-f*h, c*h-b*i, b*f-c*e, f*g-d*i, a*i-c*g, c*d-a*f, d*h-e*g, b*g-a*h, a*e-b*d};
    for(auto& v : result.m) v /= det;
    return true;
}

position projection::bounds(const position& box) const {
    constexpr double limit = css_length::max_math_pixels;
    double left=limit, top=limit, right=-limit, bottom=-limit;
    int seen = 0;
    for(auto a : {box.left(),box.right()}) for(auto b : {box.top(),box.bottom()}) {
        double x=a.value(), y=b.value();
        if(!map(x,y)) continue;
        ++seen;
        x = std::clamp(x,-limit,limit); y = std::clamp(y,-limit,limit);
        left = std::min(left,x); right = std::max(right,x);
        top = std::min(top,y); bottom = std::max(bottom,y);
    }
    if(!seen) return {};
    // When an edge crosses w=0 the projected plane is unbounded. Raster clips
    // to the active strip and inverse mapping rejects pixels behind the viewer.
    if(seen < 4) return {float(-limit),float(-limit),float(2*limit),float(2*limit)};
    return {float(left),float(top),float(right-left),float(bottom-top)};
}

bool unproject_point(const render_item& item, pixel_t& x, pixel_t& y) {
    const auto p = item.get_placement();
    projection inverse;
    if(!project_item(item,p.x-item.pos().x,p.y-item.pos().y).invert(inverse)) return false;
    double px=x.value(), py=y.value();
    if(!inverse.map(px,py) || std::abs(px)>css_length::max_math_pixels || std::abs(py)>css_length::max_math_pixels) return false;
    x=float(px); y=float(py);
    return true;
}

transform_scope::transform_scope(document_container* container, uint_ptr hdc, const render_item& item,
                                 pixel_t x, pixel_t y, const clipping* clip) : dc(hdc) {
    if(!item.has_transform()) return;
    const auto plane = project_item(item,x,y);
    projection inverse;
    visible = plane.invert(inverse);
    if(!visible) return;
    auto* target = dynamic_cast<transform_host*>(container);
    if(target && target->push_transform(dc,plane,inverse,clip)) host = target;
    else visible = false;
}
transform_scope::~transform_scope() { if(host) host->pop_transform(dc); }

filter_scope::filter_scope(document_container* container, uint_ptr hdc, const render_item& item,
                           pixel_t x, pixel_t y, const clipping* clip) : dc(hdc) {
    const auto* style = item.css().get_transform();
    if(!style || (!style->foreground && !style->backdrop &&
                  (!style->isolate || item.css().get_mix_blend_mode() != mix_blend_mode_normal))) return;
    auto* target = dynamic_cast<filter_host*>(container);
    if(!target) return;
    // Backdrop pixels and the element's content share a single isolated
    // group. A foreground filter then applies to both before masking.
    static const color_filters identity;
    target->push_filter(dc,style->foreground ? style->foreground->filters : identity);
    host = target;
    if(style->backdrop && item.is_visible()) {
        const auto draw = [&](position box) {
            box.x += x;
            box.y += y;
            const auto radius = item.css().get_borders().radius.calc_percents(box.width,box.height);
            target->paint_backdrop(dc,style->backdrop->filters,box,radius,clip);
        };
        if(item.css().get_display() == display_inline) {
            item.for_inline_boxes([&](const position& fragment, bool, bool) { draw(fragment); return true; });
        } else draw({item.content_left(),item.content_top(),item.content_width(),item.content_height()});
    }
}
filter_scope::~filter_scope() { if(host) host->pop_filter(dc); }

background_blend_scope::background_blend_scope(document_container* container, uint_ptr hdc,
                                                       const render_item& item, const background& bg) : dc(hdc) {
    if(bg.m_image.empty()) return;
    const auto* style = item.css().get_transform();
    if(item.is_root() && &item.css().get_bg() != &bg) {
        // The root canvas may be painting a propagated body background.
        for(const auto& child : item.src_el()->children()) if(&child->css().get_bg() == &bg) {
            style = child->css().get_transform();
            break;
        }
    }
    if(!style || style->background_modes.empty()) return;
    images = static_cast<int>(bg.m_image.size());
    modes = &style->background_modes;
    host = container;
    host->push_blend(dc,mix_blend_mode_normal);
}
background_blend_scope::~background_blend_scope() {
    end();
    if(host) host->pop_blend(dc);
}
void background_blend_scope::begin(int index) {
    if(!host || index >= images) return;
    const auto mode = static_cast<mix_blend_mode>((*modes)[index%modes->size()]);
    if(mode != mix_blend_mode_normal) {
        host->push_blend(dc,mode);
        active = true;
    }
}
void background_blend_scope::end() {
    if(active) host->pop_blend(dc);
    active = false;
}

void composite_filtered(unsigned char* pixel, const unsigned char* backdrop, const color_filters& filters) {
    // GDI solid fills clear the unused high byte, so use zero for opaque
    // pixels and 255 for untouched transparent pixels inside filter groups.
    const unsigned coverage = 255 - pixel[3];
    if(!coverage) {
        std::copy_n(backdrop,4,pixel);
        return;
    }
    float r = float(pixel[2])/coverage, g = float(pixel[1])/coverage, b = float(pixel[0])/coverage;
    float alpha = float(coverage);
    for(const auto& f : filters) {
        const auto apply = [&](int i) {
            const auto& m = f.matrix[i];
            return std::clamp(m[0]*r + m[1]*g + m[2]*b + f.bias,0.f,1.f);
        };
        const float red = apply(0), green = apply(1), blue = apply(2);
        r = red; g = green; b = blue;
        alpha *= f.opacity;
    }
    const float remaining = 1 - alpha/255;
    const auto composite = [&](int channel, float value) {
        return static_cast<unsigned char>(std::lround(value*alpha + backdrop[channel]*remaining));
    };
    pixel[0] = composite(0,b);
    pixel[1] = composite(1,g);
    pixel[2] = composite(2,r);
    pixel[3] = composite(3,0);
}
}

