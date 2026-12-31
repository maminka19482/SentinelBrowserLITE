#include "css_fonts.h"
#include <litehtml/css_parser.h>
#include <litehtml/html.h>
#include <litehtml/html_tag.h>
#include <litehtml/style.h>
#include <algorithm>
#include <array>
#include <cmath>

namespace litehtml {
bool script_generic(std::string_view name) {
    return name == "fangsong" || name == "kai" || name == "khmer-mul" || name == "nastaliq";
}

namespace {
using Key = FontOption;
using Metric = FontOptions::Metric;
using Synthesis = FontOptions::Synthesis;
using Features = FontOptions::Features;
struct Variant {
    std::string_view name;
    Key property;
    int group;
    std::string_view tag;
    std::string_view second = {};
    int value = 1;
};
// Keywords belonging to one group are mutually exclusive. The order of
// independent groups in the declaration has no effect on shaping.
constexpr Variant variants[] = {
    {"super", Key::position, 0, "sups"}, {"sub", Key::position, 0, "subs"},
    {"common-ligatures", Key::ligatures, 1, "liga", "clig"},
    {"no-common-ligatures", Key::ligatures, 1, "liga", "clig", 0},
    {"discretionary-ligatures", Key::ligatures, 2, "dlig"},
    {"no-discretionary-ligatures", Key::ligatures, 2, "dlig", {}, 0},
    {"historical-ligatures", Key::ligatures, 3, "hlig"},
    {"no-historical-ligatures", Key::ligatures, 3, "hlig", {}, 0},
    {"contextual", Key::ligatures, 4, "calt"}, {"no-contextual", Key::ligatures, 4, "calt", {}, 0},
    {"small-caps", Key::caps, 5, "smcp"}, {"all-small-caps", Key::caps, 5, "smcp", "c2sc"},
    {"petite-caps", Key::caps, 5, "pcap"}, {"all-petite-caps", Key::caps, 5, "pcap", "c2pc"},
    {"titling-caps", Key::caps, 5, "titl"}, {"unicase", Key::caps, 5, "unic"},
    {"lining-nums", Key::numeric, 6, "lnum"}, {"oldstyle-nums", Key::numeric, 6, "onum"},
    {"proportional-nums", Key::numeric, 7, "pnum"}, {"tabular-nums", Key::numeric, 7, "tnum"},
    {"diagonal-fractions", Key::numeric, 8, "frac"}, {"stacked-fractions", Key::numeric, 8, "afrc"},
    {"ordinal", Key::numeric, 9, "ordn"}, {"slashed-zero", Key::numeric, 10, "zero"},
    {"jis78", Key::east_asian, 11, "jp78"}, {"jis83", Key::east_asian, 11, "jp83"},
    {"jis90", Key::east_asian, 11, "jp90"}, {"jis04", Key::east_asian, 11, "jp04"},
    {"simplified", Key::east_asian, 11, "smpl"}, {"traditional", Key::east_asian, 11, "trad"},
    {"full-width", Key::east_asian, 12, "fwid"}, {"proportional-width", Key::east_asian, 12, "pwid"},
    {"ruby", Key::east_asian, 13, "ruby"}, {"historical-forms", Key::alternates, 14, "hist"}
};
constexpr Key variant_keys[] = {Key::position, Key::ligatures, Key::caps, Key::numeric, Key::east_asian, Key::alternates, Key::emoji};
constexpr Key synthesis_keys[] = {Key::weight_synthesis, Key::style_synthesis, Key::caps_synthesis, Key::position_synthesis};

const Variant* find_variant(std::string_view name) {
    for(const auto& item : variants) if(item.name == name) return &item;
    return nullptr;
}

// Each function is a separate, mutually exclusive variant group. An
// inherited name is looked up only once the child font family is known.
bool alternate(const css_token& t, unsigned& seen, FontOptions* target = nullptr) {
    constexpr std::string_view names[] = {"styleset", "character-variant", "stylistic", "swash", "ornaments", "annotation"};
    const auto name = lowcase(t.name());
    const auto at = std::find(std::begin(names), std::end(names), name);
    if(at == std::end(names) || t.value.empty() || t.value.size() > 127) return false;
    const auto index = at - names;
    const unsigned bit = 1u << (15+index);
    if((seen & bit) || (index >= 2 && t.value.size() != 1) || !(t.value.size() & 1)) return false;
    seen |= bit;
    for(size_t i = 0; i < t.value.size(); ++i) {
        const auto& item = t.value[i];
        if(i & 1) { if(item.type != COMMA) return false; continue; }
        if(item.type != IDENT || item.name().size() > 128 || is_one_of(item.ident(),"inherit","unset","initial","revert","revert-layer","default"))
            return false;
        if(target) target->alternates.emplace_back(name,item.name());
    }
    return true;
}

bool valid_tag(const css_token& token, size_t minimum) {
    if(token.type != STRING || token.str().size() < minimum || token.str().size() > 4) return false;
    return std::all_of(token.str().begin(), token.str().end(), [](unsigned char c) { return c >= 32 && c <= 126; });
}

bool apply_option(FontOptions& result, Key key, const css_token_vector& value) {
    const auto& first = value.front();
    const auto id = first.ident();
    const bool single = value.size() == 1;
    const bool normal = single && id == "normal";
    if(key == Key::palette) {
        if(!single || first.type != IDENT) return false;
        if(is_one_of(id,"normal","light","dark")) result.palette = _id(id);
        else if(first.name().compare(0,2,"--") == 0 && first.name().size() > 2 && first.name().size() <= 128)
            result.palette = _id(first.name());
        else return false;
        return true;
    }
    if(key == Key::emoji) {
        using Emoji = FontOptions::Emoji;
        if(!single) return false;
        if(normal) result.emoji = Emoji::normal;
        else if(id == "text") result.emoji = Emoji::text;
        else if(id == "emoji") result.emoji = Emoji::emoji;
        else if(id == "unicode") result.emoji = Emoji::unicode;
        else return false;
        return true;
    }
    if(key == Key::rendering) {
        using Rendering = FontOptions::Rendering;
        if(!single) return false;
        if(id == "auto") result.rendering = Rendering::automatic;
        else if(id == "optimizespeed") result.rendering = Rendering::speed;
        else if(id == "optimizelegibility") result.rendering = Rendering::legibility;
        else if(id == "geometricprecision") result.rendering = Rendering::precision;
        else return false;
        return true;
    }
    if(key == Key::stretch) {
        if(!single) return false;
        if(first.type == PERCENTAGE && first.n.number >= 0 && std::isfinite(first.n.number)) {
            result.stretch = first.n.number / 100;
            return true;
        }
        constexpr std::string_view widths[] = {"ultra-condensed", "extra-condensed", "condensed", "semi-condensed",
            "normal", "semi-expanded", "expanded", "extra-expanded", "ultra-expanded"};
        constexpr float ratios[] = {.5f, .625f, .75f, .875f, 1, 1.125f, 1.25f, 1.5f, 2};
        for(size_t i = 0; i < std::size(widths); ++i) if(id == widths[i]) {
            result.stretch = ratios[i];
            return true;
        }
        return false;
    }
    if(key == Key::size_adjust) {
        result.metric = Metric::ex;
        if(single && id == "none") { result.adjust = -1; return true; }
        if(value.size() == 2) {
            if(id == "cap-height") result.metric = Metric::cap;
            else if(id == "ch-width") result.metric = Metric::ch;
            else if(id == "ic-width") result.metric = Metric::ic;
            else if(id == "ic-height") result.metric = Metric::ic_height;
            else if(id != "ex-height") return false;
        } else if(!single) return false;
        const auto& amount = value.back();
        if(amount.ident() == "from-font") result.adjust = -2;
        else if(amount.type == NUMBER && std::isfinite(amount.n.number) && amount.n.number >= 0) result.adjust = amount.n.number;
        else return false;
        return true;
    }
    if(key >= Key::weight_synthesis && key <= Key::position_synthesis) {
        if(!single || (!is_one_of(id, "auto", "none") && !(key == Key::style_synthesis && id == "oblique-only"))) return false;
        const auto synthesis = id == "auto" ? Synthesis::automatic : id == "none" ? Synthesis::none : Synthesis::oblique_only;
        if(key == Key::weight_synthesis) result.weight = synthesis;
        if(key == Key::style_synthesis) result.style = synthesis;
        if(key == Key::caps_synthesis) result.synthesize_caps = id == "auto";
        if(key == Key::position_synthesis) result.synthesize_position = id == "auto";
        return true;
    }
    if(key == Key::language) {
        if(!single || (!normal && !valid_tag(first, 1))) return false;
        result.language = normal ? 0 : font_tag(first.str());
        return true;
    }
    if(key == Key::variations) result.axes.clear();
    else result.groups.erase(key);
    if(key == Key::alternates) result.alternates.clear();
    if(key == Key::kerning) {
        if(!single || !is_one_of(id, "auto", "normal", "none")) return false;
        if(id != "auto") result.groups[key] = {{font_tag("kern"), id == "normal"}};
        return true;
    }
    if(normal) return true;
    if(key == Key::features || key == Key::variations) {
        for(size_t i = 0; i < value.size();) {
            if(i && (value[i++].type != COMMA || i == value.size())) return false;
            if(!valid_tag(value[i], 4)) return false;
            const auto tag = font_tag(value[i++].str());
            if(key == Key::variations) {
                if(i >= value.size() || value[i].type != NUMBER || !std::isfinite(value[i].n.number)) return false;
                result.axes[tag] = value[i++].n.number;
            } else {
                int parameter = 1;
                if(i < value.size() && value[i].type != COMMA) {
                    const auto& arg = value[i++];
                    if(is_one_of(arg.ident(), "on", "off")) parameter = arg.ident() == "on";
                    else if(arg.type == NUMBER && arg.n.number_type == css_number_integer && arg.n.number >= 0 &&
                            std::isfinite(arg.n.number)) parameter = static_cast<int>(std::min(arg.n.number, 2147483520.f));
                    else return false;
                }
                result.groups[key].emplace_back(tag, parameter);
            }
        }
        return true;
    }
    auto& features = result.groups[key];
    if(key == Key::ligatures && single && id == "none") {
        for(auto tag : {"liga", "clig", "dlig", "hlig", "calt"}) features.emplace_back(font_tag(tag), 0);
        return true;
    }
    unsigned seen = 0;
    for(const auto& token : value) {
        if(key == Key::alternates && token.type == CV_FUNCTION) {
            if(!alternate(token,seen,&result)) return false;
            continue;
        }
        const auto* item = find_variant(token.ident());
        if(!item || item->property != key || (seen & (1u << item->group))) return false;
        seen |= 1u << item->group;
        features.emplace_back(font_tag(item->tag), item->value);
        if(!item->second.empty()) features.emplace_back(font_tag(item->second), item->value);
    }
    return true;
}
}

void style::parse_font_option(string_id name, const css_token_vector& value, bool important, bool vars) {
    if(value.empty() || value.size() > 256) return;
    const auto id = value.front().ident();
    const bool wide = value.size() == 1 && is_one_of(id, "initial", "inherit", "unset", "revert", "revert-layer");
    const auto emit = [&](Key key, const css_token_vector& tokens) {
        if(vars) {
            property_value pending(value, important, true);
            if(font_id(key) != name) pending.m_var_shorthand = name;
            add_parsed_property(font_id(key), pending);
        } else if(wide && id != "initial") add_parsed_property(font_id(key), property_value(inherit{}, important));
        else add_parsed_property(font_id(key), property_value(wide ? css_token_vector{} : tokens, important));
    };
    if(name == font_id(Key::synthesis)) {
        constexpr std::string_view options[] = {"weight", "style", "small-caps", "position"};
        std::array<bool, std::size(options)> found{};
        if(!vars && !wide && !(value.size() == 1 && id == "none")) {
            for(const auto& token : value) {
                const auto it = std::find(std::begin(options), std::end(options), token.ident());
                if(it == std::end(options) || found[it - options]) return;
                found[it - options] = true;
            }
        }
        for(size_t i = 0; i < found.size(); ++i) emit(synthesis_keys[i], {css_token(IDENT, found[i] ? "auto" : "none")});
    } else if(name == _font_variant_) {
        std::map<Key, css_token_vector> groups;
        if(!vars && !wide) {
            if(value.size() == 1 && id == "none") groups[Key::ligatures] = value;
            else if(value.size() != 1 || id != "normal") {
                unsigned seen = 0;
                for(const auto& token : value) {
                    if(is_one_of(token.ident(),"text","emoji","unicode")) {
                        if(!groups[Key::emoji].empty()) return;
                        groups[Key::emoji].push_back(token);
                        continue;
                    }
                    if(token.type == CV_FUNCTION) {
                        if(!alternate(token,seen)) return;
                        groups[Key::alternates].push_back(token);
                        continue;
                    }
                    const auto* item = find_variant(token.ident());
                    if(!item || (seen & (1u << item->group))) return;
                    seen |= 1u << item->group;
                    groups[item->property].push_back(token);
                }
            }
        }
        for(auto key : variant_keys) emit(key, groups[key]);
    } else {
        const auto key = static_cast<Key>(font_property_index(name));
        FontOptions parsed;
        if(vars || wide || apply_option(parsed, key, value)) emit(key, value);
    }
}

bool apply_font_descriptor(FontOptions& options, FontOption key, const std::string& value) {
    auto tokens = normalize(value, f_componentize | f_remove_whitespace);
    return !tokens.empty() && tokens.size() <= 256 && apply_option(options, key, tokens);
}

void compute_font_options(const html_tag& el, font_description& descr) {
    if(auto parent = el.parent()) descr.options = parent->css().get_font_description().options;
    std::shared_ptr<FontOptions> changed;
    if(const auto* style = el.specified_property(_font_style_)) {
        if(style->is<float>() || ((style->is<int>() || (style->is<css_wide>() && style->get<css_wide>() == css_wide::initial))
                               && descr.options && descr.options->slant)) {
            changed = descr.options ? std::make_shared<FontOptions>(*descr.options) : std::make_shared<FontOptions>();
            if(style->is<float>()) changed->slant = style->get<float>();
            else changed->slant.reset();
        }
    }
    for(int i = 0; i < static_cast<int>(Key::synthesis); ++i) {
        const auto key = static_cast<Key>(i);
        const auto* specified = el.specified_property(font_id(key));
        if(!specified) continue;
        const auto* tokens = specified->is<css_token_vector>() ? &specified->get<css_token_vector>() : nullptr;
        if(!tokens && (!specified->is<css_wide>() || specified->get<css_wide>() != css_wide::initial)) continue;
        const bool reset = !tokens || tokens->empty();
        if(reset && !descr.options && !changed) continue;
        if(!changed) changed = descr.options ? std::make_shared<FontOptions>(*descr.options) : std::make_shared<FontOptions>();
        if(reset) {
            auto initial = key == Key::size_adjust ? "none" : key == Key::kerning || (key >= Key::weight_synthesis && key <= Key::rendering) ? "auto" : "normal";
            apply_option(*changed, key, {css_token(IDENT, initial)});
        } else apply_option(*changed, key, *tokens);
    }
    if(changed) descr.options = std::move(changed);
}

void append_font_hash(std::string& hash, const FontOptions& options) {
    // Binary, fixed-width fields preserve fractional settings in the font cache.
    const auto add = [&hash](auto value) { hash.append(reinterpret_cast<const char*>(&value), sizeof(value)); };
    hash += ":options=";
    add(options.language); add(options.stretch); add(options.metric); add(options.adjust);
    add(options.letters); add(options.words);
    const auto& decoration = options.decoration;
    add(decoration.trim_start); add(decoration.trim_end); add(decoration.offset);
    add(decoration.position); add(decoration.skip); add(decoration.suppressed);
    add(decoration.skip_ink); add(decoration.offset_auto); add(decoration.offset_percent);
    add(options.weight); add(options.style); add(options.synthesize_caps); add(options.synthesize_position);
    add(options.rendering); add(options.emoji); add(options.palette);
    add(options.slant.has_value());
    if(options.slant) add(*options.slant);
    add(options.alternates.size());
    for(const auto& [kind, name] : options.alternates) {
        add(kind.size()); hash.append(kind);
        add(name.size()); hash.append(name);
    }
    add(options.axes.size());
    for(const auto& [tag, value] : options.axes) { add(tag); add(value); }
    for(const auto& [key, features] : options.groups) {
        add(key); add(features.size());
        for(const auto& [tag, value] : features) { add(tag); add(value); }
    }
}
}
