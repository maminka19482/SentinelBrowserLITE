#include "css_border_images.h"
#include "css_images.h"
#include <litehtml/css_parser.h>
#include <litehtml/document.h>
#include <litehtml/html_tag.h>
#include <litehtml/style.h>
#include <algorithm>
#include <cmath>

namespace litehtml {
bool parse_bg_image(const css_token&, image&, document_container*);

namespace {
enum component { shorthand, source_part, slice_part, width_part, outset_part, repeat_part, mode_part };
using repetition = nine_slice::repetition;

bool parse_sides(const css_token_vector& tokens, size_t& index, nine_slice::sides& result, component part) {
    int count = 0;
    while(count < 4 && index < tokens.size()) {
        auto& value = result[count];
        const auto& token = tokens[index];
        if(part == width_part && token.ident() == "auto") value.predef(0);
        else if(!value.from_token(token, f_number | f_positive)) {
            const int flags = part == slice_part ? f_percentage : part == outset_part ? f_length : f_length_percentage;
            if(!value.from_token(token, flags | f_positive)) break;
        }
        ++count;
        ++index;
    }
    if(!count) return false;
    for(int i=count; i<4; ++i) result[i] = result[i == 3 ? 1 : 0];
    return true;
}

bool parse_repetition(const css_token& token, repetition& result) {
    const auto word = token.ident();
    if(word == "stretch") result = repetition::stretch;
    else if(word == "repeat") result = repetition::repeat;
    else if(word == "round") result = repetition::round;
    else if(word == "space") result = repetition::space;
    else return false;
    return true;
}
}

nine_slice::nine_slice(bool mask) {
    slice.fill(mask ? css_length(0,css_units_none) : css_length(100,css_units_percentage));
    width.fill(mask ? css_length::predef_value() : css_length(1,css_units_none));
    outset.fill(css_length(0,css_units_none));
}

void style::parse_nine_slice(string_id name, const css_token_vector& tokens, const std::string& baseurl,
                             bool important, document_container* container) {
    if(tokens.empty() || tokens.size() > 19) return;
    const int key = border_property_index(name);
    const bool mask = key >= image_mask;
    const int requested = key - (mask ? image_mask : image_border);
    auto value = std::make_shared<nine_slice>(mask);
    size_t i = 0;
    if(requested == width_part || requested == outset_part) {
        const bool width = requested == width_part;
        if(!parse_sides(tokens,i,width ? value->width : value->outset,width ? width_part : outset_part)) return;
    } else {
        bool source = false, slice = false, repeat = false, mode = false;
        const auto take = [&](const char* keyword) {
            if(i == tokens.size() || tokens[i].ident() != keyword) return false;
            ++i;
            return true;
        };
        const auto slash = [&]() {
            if(i == tokens.size() || tokens[i].ch != '/') return false;
            ++i;
            return true;
        };
        while(i < tokens.size()) {
            if(!source && (!requested || requested == source_part) && parse_bg_image(tokens[i],value->source,container)) {
                value->baseurl = baseurl;
                source = true;
                ++i;
            } else if(!repeat && (!requested || requested == repeat_part) && parse_repetition(tokens[i],value->x)) {
                ++i;
                repeat = true;
                value->y = value->x;
                if(i < tokens.size() && parse_repetition(tokens[i],value->y)) ++i;
            } else if(mask && !mode && (!requested || requested == mode_part) &&
                      is_one_of(tokens[i].ident(),"alpha","luminance")) {
                value->luminance = tokens[i++].ident() == "luminance";
                mode = true;
            } else if(!slice && (!requested || requested == slice_part)) {
                value->fill = !mask && take("fill");
                if(!parse_sides(tokens,i,value->slice,slice_part)) return;
                if(!value->fill) value->fill = take("fill");
                slice = true;
                if(!requested && slash()) {
                    const bool width = parse_sides(tokens,i,value->width,width_part);
                    if(slash()) {
                        if(!parse_sides(tokens,i,value->outset,outset_part)) return;
                    } else if(!width) return;
                }
            } else return;
        }
    }
    if(i == tokens.size()) wide_property(name,property_value(slice_ptr(value),important));
}

slice_ptr css_properties::compute_nine_slice(const html_tag& el, int family, const slice_ptr& inherited) {
    const bool mask = family == image_mask;
    std::shared_ptr<nine_slice> data;
    for(int part = source_part; part <= (mask ? mode_part : repeat_part); ++part) {
        const auto* declaration = el.specified_property(border_id(family + part));
        if(!declaration) continue;
        const bool inherit_value = declaration->is<inherit>();
        const auto* from = inherit_value ? inherited.get() : declaration->is<slice_ptr>() ? declaration->get<slice_ptr>().get() : nullptr;
        if(!from) continue;
        if(!data) data = std::make_shared<nine_slice>(mask);
        switch(part) {
        case source_part:
            data->source = from->source;
            if(!inherit_value) compute_image(data->source,from->baseurl,el.get_document());
            if(data->source.type == image::type_url && data->source.image_id) {
                background_layer layer;
                data->natural = background_image_size(el,*data->source.image_id,layer,data->source.resolution);
                data->sampling = layer.sampling;
                data->orientation = layer.orientation;
            }
            break;
        case slice_part:
            data->slice = from->slice;
            data->fill = from->fill;
            break;
        case width_part:
        case outset_part: {
            auto& values = part == width_part ? data->width : data->outset;
            values = part == width_part ? from->width : from->outset;
            if(!inherit_value) for(auto& length : values) {
                if(!length.is_predefined() && length.units() != css_units_none)
                    el.get_document()->cvt_units(length,m_font_metrics,0_px);
            }
            break;
        }
        case repeat_part:
            data->x = from->x;
            data->y = from->y;
            break;
        case mode_part:
            data->luminance = from->luminance;
            break;
        }
    }
    return data;
}

margins nine_slice::overhang(const margins& widths) const {
    const auto extend = [&](int i, pixel_t border) {
        const auto& length = outset[i];
        const float distance = length.units() == css_units_none ? border.value()*length.val() : length.val();
        return pixel_t(std::clamp(distance,0.f,css_length::max_math_pixels));
    };
    return {extend(3,widths.left),extend(1,widths.right),extend(0,widths.top),extend(2,widths.bottom)};
}

bool has_mask_border(const css_borders& b) {
    return b.decoration && b.decoration->mask && b.decoration->mask->source.type != image::type_none;
}
bool has_image_border(const css_borders& b) {
    return b.decoration && b.decoration->image && b.decoration->image->source.type != image::type_none;
}
pixel_t image_border_reach(const css_borders& b, const margins& widths) {
    if(!has_image_border(b)) return 0_px;
    const auto outset = b.decoration->image->overhang(widths);
    return std::max({outset.left,outset.top,outset.right,outset.bottom});
}
} // namespace litehtml
