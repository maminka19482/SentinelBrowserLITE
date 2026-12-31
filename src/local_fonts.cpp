#include "local_fonts.h"
#include "css_rules.h"
#include "page_names.h"
#include <litehtml/html.h>
#include <windows.h>
#include <algorithm>
#include <tuple>

namespace sbl {
namespace {
using namespace litehtml;

std::string family_name(const css_token_vector& tokens) {
    if(tokens.size() == 1 && tokens.front().type == STRING) return tokens.front().str();
    std::string name;
    for(const auto& t : tokens) {
        if(!name.empty()) name += ' ';
        name += t.name();
    }
    return name;
}

// A quoted keyword is a literal family name, even when it looks like a
// generic. Script-specific generics can be absent on English-only systems.
std::vector<std::string> generic_families(const css_token_vector& tokens) {
    if(tokens.size() != 1) return {};
    const auto& token = tokens.front();
    if(token.type == CV_FUNCTION && equal_i(token.name(),"generic") && token.value.size() == 1) {
        const auto script = token.value.front().ident();
        if(script == "fangsong") return {"FangSong", "FangSong_GB2312", "STFangsong"};
        if(script == "kai") return {"KaiTi", "DFKai-SB", "KaiTi_GB2312", "STKaiti"};
        if(script == "khmer-mul") return {"Khmer Mool", "Khmer OS Muol", "Moul"};
        if(script == "nastaliq") return {"Urdu Typesetting", "Noto Nastaliq Urdu"};
        return {};
    }
    const auto name = token.ident();
    if(is_one_of(name,"sans-serif","system-ui","ui-sans-serif","-webkit-body")) return {"Segoe UI"};
    if(name == "ui-rounded") return {"Arial Rounded MT Bold", "Segoe UI"};
    if(name == "math") return {"Cambria Math"};
    if(name == "emoji") return {"Segoe UI Emoji", "Segoe UI Symbol"};
    if(is_one_of(name,"monospace","ui-monospace")) return {"Consolas"};
    if(is_one_of(name,"serif","ui-serif","cursive","fantasy")) return {"Georgia"};
    return {};
}

std::vector<std::string> local_sources(const css_token_vector& tokens) {
    std::vector<std::string> names;
    for(const auto& item : parse_comma_separated_list(tokens)) {
        const auto& first = item.front();
        if(first.type == CV_FUNCTION && equal_i(first.name(),"local")) names.push_back(family_name(first.value));
        if(names.size() == 16) break;
    }
    return names;
}

struct FamilyQuery {
    LOGFONTW font{};
    bool found = false;
};
int CALLBACK found_family(const LOGFONTW* font, const TEXTMETRICW*, DWORD, LPARAM context) {
    auto* target = reinterpret_cast<FamilyQuery*>(context);
    if(CompareStringOrdinal(font->lfFaceName,-1,target->font.lfFaceName,-1,TRUE) != CSTR_EQUAL) return 1;
    target->found = true;
    return 0;
}

std::wstring installed_font(const std::vector<std::string>& names, std::string* selected = nullptr) {
    if(names.empty()) return {};
    auto dc = GetDC(nullptr);
    if(!dc) return {};
    FamilyQuery query;
    const std::string* hit = nullptr;
    for(const auto& name : names) {
        if(name.empty() || name.size() > 4*LF_FACESIZE || name.find('\0') != name.npos) continue;
        query = {};
        query.font.lfCharSet = DEFAULT_CHARSET;
        if(!MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,name.data(),int(name.size()),query.font.lfFaceName,LF_FACESIZE-1)) continue;
        EnumFontFamiliesExW(dc,&query.font,found_family,reinterpret_cast<LPARAM>(&query),0);
        if(query.found) { hit = &name; break; }
    }
    ReleaseDC(nullptr,dc);
    if(!hit) return {};
    if(selected) *selected = *hit;
    return query.font.lfFaceName;
}

float width_value(const css_token& t) {
    FontOptions option;
    apply_font_descriptor(option,FontOption::stretch,t.get_repr());
    return option.stretch;
}
int weight_value(const css_token& t) {
    return t.type == NUMBER ? int(t.n.number) : t.ident() == "bold" ? 700 : 400;
}

FontOptions::Features alternate_features(const std::string& kind, const css_token_vector& tokens) {
    FontOptions::Features features;
    const auto argument = [](const css_token& t) { return int(std::min(t.n.number,2147483520.f)); };
    const auto numbered = [&](std::string name, int index, int value) {
        if(index < 1 || index > 99) return;
        name[2] = char('0' + index/10);
        name[3] = char('0' + index%10);
        features.emplace_back(font_tag(name),value);
    };
    const auto first = argument(tokens.front());
    if(kind == "styleset") {
        for(const auto& t : tokens) numbered("ss00",argument(t),1);
    } else if(kind == "character-variant") {
        numbered("cv00",first,tokens.size() == 2 ? argument(tokens.back()) : 1);
    } else if(kind == "swash") {
        features = {{font_tag("swsh"),first},{font_tag("cswh"),first}};
    } else {
        const auto tag = kind == "stylistic" ? "salt" : kind == "annotation" ? "nalt" : "ornm";
        features.emplace_back(font_tag(tag),first);
    }
    return features;
}
}

// Share the CSS tokenizer, descriptor validation and font shorthand grammar
// between the DOM, the stylesheet parser and native layout.
std::vector<std::string> css_font_values(const std::string& kind, const std::string& text) {
    using namespace litehtml;
    if(is_one_of(kind,"features","variations","palettes")) return font_metadata(installed_font({text}),kind);
    if(!complete_css_query(text)) return {};
    PageNames names;
    PageNames::Scope scope(names);
    auto tokens = normalize(text,f_componentize | f_remove_whitespace);
    if(kind == "font") {
        style s;
        s.add_property(_font_,tokens,"",false,nullptr);
        const auto& families = s.get_property(_font_family_);
        const auto& weight = s.get_property(_font_weight_);
        const auto& shape = s.get_property(_font_style_);
        if(!families.is<std::string>() || !weight.is<css_length>() || (!shape.is<int>() && !shape.is<float>())) return {};
        const auto& w = weight.get<css_length>();
        const auto numeric = !w.is_predefined() ? int(w.val()) :
            (w.predef() == font_weight_bold || w.predef() == font_weight_bolder ? 700 : 400);
        const bool upright = shape.is<float>() ? shape.get<float>() == 0 : shape.get<int>() == font_style_normal;
        std::vector<std::string> result{std::to_string(numeric),upright ? "normal" : "italic"};
        const auto list = normalize(families.get<std::string>(),f_componentize | f_remove_whitespace);
        for(const auto& family : parse_comma_separated_list(list))
            if(generic_families(family).empty()) result.push_back(family_name(family));
        return result;
    }
    if(!valid_font_descriptor(kind,tokens)) return {};
    if(kind == "font-family") return {family_name(tokens)};
    if(kind == "src") {
        std::string resolved;
        installed_font(local_sources(tokens),&resolved);
        if(!resolved.empty()) return {std::move(resolved)};
    }
    return {};
}

bool PaletteValues::parse(const litehtml::css_token_vector& prelude, const litehtml::css_token_vector& body) {
    using namespace litehtml;
    if(prelude.size() > 128 || body.size() > 1024) return false;
    const auto head = normalize(prelude,f_componentize | f_remove_whitespace);
    if(head.size() != 1 || head.front().type != IDENT || !head.front().name().starts_with("--") ||
       head.front().name().size() <= 2 || head.front().name().size() > 128) return false;
    name = _id(head.front().name());
    raw_declaration::vector declarations;
    raw_rule::vector rules;
    css_parser::borrow_tokens(body).consume_style_block_contents(declarations,rules);
    auto values = std::make_shared<FontPalette>();
    for(auto& d : declarations) {
        const auto key = lowcase(d.name);
        auto& t = d.value;
        remove_whitespace(t);
        if(d.important || !valid_palette_descriptor(key,t)) continue;
        if(key == "font-family") {
            families.clear();
            for(const auto& family : parse_comma_separated_list(t)) {
                if(families.size() >= 16) break;
                auto target = family_name(family);
                if(target.size() <= 256) families.push_back(std::move(target));
            }
        } else if(key == "base-palette") {
            const auto& first = t.front();
            values->base = first.type == NUMBER ? int(std::min(first.n.number,65535.f)) :
                           first.ident() == "light" ? FontPalette::light : FontPalette::dark;
        } else if(key == "override-colors") {
            values->colors.clear();
            for(const auto& pair : parse_comma_separated_list(t)) {
                web_color color;
                if(pair.front().n.number < 65535 && parse_color(pair.back(),color,nullptr))
                    values->colors[unsigned(pair.front().n.number)] = color;
            }
        }
    }
    palette = std::move(values);
    return !families.empty();
}

std::shared_ptr<const FontPalette> PaletteValues::resolve(const std::vector<PaletteValues>& rules,
        const std::string& family, litehtml::string_id name) {
    if(name == litehtml::empty_id) return {};
    const auto& key = litehtml::_s(name);
    if(key == "light" || key == "dark") {
        auto result = std::make_shared<FontPalette>();
        result->base = key == "light" ? FontPalette::light : FontPalette::dark;
        return result;
    }
    for(auto i = rules.rbegin(); i != rules.rend(); ++i) {
        if(i->name != name || (i->media && !i->media->is_used())) continue;
        for(const auto& target : i->families) if(litehtml::equal_i(target,family)) return i->palette;
    }
    return {};
}

bool FontFeatureValues::parse(const litehtml::css_token_vector& prelude, const litehtml::css_token_vector& body) {
    using namespace litehtml;
    if(prelude.size() > 128 || body.size() > 1024) return false;
    const auto names = normalize(prelude,f_componentize | f_remove_whitespace);
    for(const auto& t : parse_comma_separated_list(names)) {
        if(!valid_font_descriptor("font-family",t) || families.size() == 16) return false;
        auto name = family_name(t);
        if(name.size() > 256) return false;
        families.push_back(std::move(name));
    }
    if(families.empty()) return false;
    raw_declaration::vector descriptors;
    raw_rule::vector blocks;
    css_parser::borrow_tokens(body).consume_style_block_contents(descriptors,blocks);
    for(const auto& rule : blocks) {
        if(rule->type != raw_rule::at || rule->block.type != CURLY_BLOCK || rule->block.value.size() > 1024 ||
           !normalize(rule->prelude,f_componentize | f_remove_whitespace).empty()) continue;
        const auto kind = lowcase(rule->name);
        raw_declaration::vector values;
        raw_rule::vector ignored;
        css_parser::borrow_tokens(rule->block.value).consume_style_block_contents(values,ignored);
        for(auto& d : values) {
            if(d.important || d.value.size() > 256) continue;
            remove_whitespace(d.value);
            if(!valid_feature_value(kind,d.name,d.value)) continue;
            if(entries.size() >= 128) return true;
            entries[{kind,d.name}] = alternate_features(kind,d.value);
        }
    }
    return !entries.empty();
}

void FontFeatureValues::resolve(const std::vector<FontFeatureValues>& rules, const std::string& family,
                                litehtml::FontOptions& options) {
    for(const auto& name : options.alternates) {
        for(auto i = rules.rbegin(); i != rules.rend(); ++i) {
            if(i->media && !i->media->is_used()) continue;
            const auto found = i->entries.find(name);
            if(found == i->entries.end() || std::none_of(i->families.begin(),i->families.end(),
                [&](const auto& target) { return litehtml::equal_i(family,target); })) continue;
            auto& group = options.groups[litehtml::FontOption::alternates];
            group.insert(group.end(),found->second.begin(),found->second.end());
            break;
        }
    }
}

bool LocalFont::parse(const litehtml::css_token_vector& body) {
    using namespace litehtml;
    if(body.size() > 1024) return false;
    raw_declaration::vector declarations;
    raw_rule::vector rules;
    css_parser::borrow_tokens(body).consume_style_block_contents(declarations,rules);
    for(auto& d : declarations) {
        const auto name = lowcase(d.name);
        auto& t = d.value;
        remove_whitespace(t);
        if(d.important || !valid_font_descriptor(name,t)) continue;
        const auto& first = t.front();
        if(name == "src") sources = local_sources(t);
        else if(name == "font-family") family = family_name(t);
        else if(name == "unicode-range") {
            auto ranges = std::make_shared<std::vector<UnicodeRange>>();
            for(const auto& part : parse_comma_separated_list(t)) {
                UnicodeRange range;
                if(font_unicode_range(part,range)) ranges->push_back(range);
            }
            std::sort(ranges->begin(),ranges->end());
            size_t n = 0;
            for(const auto& [lo,hi] : *ranges) {
                if(n && lo <= (*ranges)[n-1].second + 1) (*ranges)[n-1].second = std::max((*ranges)[n-1].second,hi);
                else (*ranges)[n++] = {lo,hi};
            }
            ranges->resize(n);
            if(n == 1 && ranges->front() == UnicodeRange{0,0x10ffff}) coverage.reset();
            else coverage = std::move(ranges);
        } else if(name == "font-weight") {
            light = weight_value(first);
            heavy = weight_value(t.back());
            if(light > heavy) std::swap(light,heavy);
        } else if(name == "font-width" || name == "font-stretch") {
            narrow = width_value(first);
            wide = width_value(t.back());
            if(narrow > wide) std::swap(narrow,wide);
        } else if(name == "font-style") italic = !is_one_of(first.ident(),"normal","auto");
        else if(name == "font-feature-settings" || name == "font-variation-settings") {
            if(!options) options = std::make_unique<FontOptions>();
            apply_font_descriptor(*options,name == "font-feature-settings" ? FontOption::features : FontOption::variations,
                                  get_repr(t,0,-1,true));
        } else if(name == "font-variant") {
            if(!options) options = std::make_unique<FontOptions>();
            options->alternates.clear();
            style s;
            s.add_property(_font_variant_,t,"",false,nullptr);
            for(auto key : {FontOption::ligatures, FontOption::caps, FontOption::numeric, FontOption::east_asian,
                            FontOption::position, FontOption::alternates}) {
                options->groups.erase(key);
                const auto& value = s.get_property(font_id(key));
                if(value.is<css_token_vector>()) apply_font_descriptor(*options,key,get_repr(value.get<css_token_vector>(),0,-1,true));
            }
        } else {
            const auto scale = first.type == PERCENTAGE ? std::clamp(first.n.number/100.f,0.f,64.f) : -1.f;
            if(name == "size-adjust") size = scale;
            if(name == "ascent-override") ascent = scale;
            if(name == "descent-override") descent = scale;
            if(name == "line-gap-override") gap = scale;
            const float metric = first.ident() == "from-font" ? ScriptMetric::from_font : scale;
            if(name == "subscript-size-override") subscript.size = metric;
            if(name == "subscript-position-override") subscript.position = metric;
            if(name == "superscript-size-override") superscript.size = metric;
            if(name == "superscript-position-override") superscript.position = metric;
        }
    }
    return !family.empty() && family.size() <= 256 && !sources.empty();
}

std::vector<SelectedFace> LocalFonts::select(const std::string& families, int weight, bool slanted, float stretch) {
    // CSS Fonts selects width before style and weight. At normal width search
    // narrower widths first. Weights from 400 to 500 favor the opposite end
    // of that interval before falling back to lighter or heavier faces.
    const auto rank = [&](const LocalFont& f) {
        const float width = std::clamp(stretch,f.narrow,f.wide);
        const int w = std::clamp(weight,f.light,f.heavy);
        const bool opposite = stretch <= 1 ? width > stretch : width < stretch;
        const int group = weight < 400 ? int(w > weight) : weight > 500 ? int(w < weight) :
            w > 500 ? 2 : int(w < weight);
        return std::tuple(opposite,std::abs(stretch-width),slanted != f.italic,group,std::abs(weight-w));
    };
    const auto lookup = [&](const std::string& name) -> std::wstring {
        if(name.empty() || name.size() > 4*LF_FACESIZE) return {};
        auto key = litehtml::lowcase(name);
        if(auto found = installed.find(key); found != installed.end()) return found->second;
        auto value = installed_font({name});
        if(installed.size() < 128) installed.emplace(std::move(key),value);
        return value;
    };
    std::vector<SelectedFace> result;
    const auto tokens = litehtml::normalize(families,litehtml::f_componentize | litehtml::f_remove_whitespace);
    constexpr size_t limit = 16;
    size_t count = 0;
    for(const auto& part : litehtml::parse_comma_separated_list(tokens)) {
        if(++count > 32 || result.size() >= limit) break;
        auto generics = generic_families(part);
        const auto family = family_name(part);
        const size_t start = result.size();
        if(generics.empty()) {
            for(auto i = entries.rbegin(); i != entries.rend(); ++i) {
                if((i->media && !i->media->is_used()) || !litehtml::equal_i(family,i->family)) continue;
                const auto* best = result.size() == start ? nullptr : result[start].local;
                if(best && rank(*best) < rank(*i)) continue;
                if(!i->resolved) i->resolved = installed_font(i->sources);
                if(i->resolved->empty()) continue;
                if(best && rank(*i) < rank(*best)) result.resize(start);
                // Equal faces form a composite font. Later declarations win
                // where ranges overlap, and an unrestricted face ends it.
                if(result.size() < limit && (result.size() == start || result.back().local->coverage))
                    result.push_back({family,*i->resolved,&*i});
            }
            if(result.size() != start) continue;
            generics.push_back(family);
        }
        for(const auto& name : generics) {
            auto actual = lookup(name);
            if(actual.empty()) continue;
            if(std::none_of(result.begin(),result.end(),[&](const auto& face) {
                return !face.local && face.face == actual;
            })) result.push_back({name,std::move(actual)});
            break;
        }
    }
    if(result.empty() || (result.back().local && result.back().local->coverage))
        result.push_back({"Georgia",L"Georgia"});
    return result;
}
}
