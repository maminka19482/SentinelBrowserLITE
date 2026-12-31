#include "css_controls.h"
#include "css_interaction.h"
#include "css_selectors.h"
#include "css_sharing.h"
#include <litehtml/document_container.h>
#include <litehtml/el_input.h>
#include <litehtml/el_option.h>
#include <litehtml/el_select.h>
#include <litehtml/el_textarea.h>
#include <algorithm>
#include <charconv>
#include <cmath>
#include <map>
#include <optional>
#include <unordered_map>
#include <unordered_set>

namespace litehtml {
namespace {
using View = std::string_view;

bool letter(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
bool digit(char c) { return c >= '0' && c <= '9'; }

bool any_step(View text) {
    return text.size() == 3 && (text[0] == 'a' || text[0] == 'A') &&
           (text[1] == 'n' || text[1] == 'N') && (text[2] == 'y' || text[2] == 'Y');
}

std::string field_type(const element& node) {
    if(node.tag() == _textarea_) return "textarea";
    const View type(node.get_attr("type", "text"));
    return type.size() > 14 ? "text" : lowcase(std::string(type));
}

std::optional<double> number(View text) {
    if(text.empty() || text.back() == '.' || text.front() == '+') return {};
    double value;
    const auto end = text.data() + text.size();
    const auto parsed = std::from_chars(text.data(), end, value);
    if(parsed.ec != std::errc{} || parsed.ptr != end || !std::isfinite(value)) return {};
    return value;
}

bool mailbox(View value) {
    const auto at = value.find('@');
    if(!at || at == View::npos) return false;
    for(char c : value.substr(0, at))
        if(!letter(c) && !digit(c) && View(".!#$%&'*+/=?^_`{|}~-").find(c) == View::npos) return false;
    value.remove_prefix(at + 1);
    for(;;) {
        const auto dot = value.find('.');
        const auto label = value.substr(0, dot);
        if(label.empty() || label.size() > 63 || label.front() == '-' || label.back() == '-') return false;
        for(char c : label) if(!letter(c) && !digit(c) && c != '-') return false;
        if(dot == View::npos) return true;
        value.remove_prefix(dot + 1);
    }
}

bool email(View text, bool multiple) {
    constexpr View spaces = " \r\t\n\f";
    for(;;) {
        const auto end = multiple ? text.find(',') : View::npos;
        auto address = text.substr(0, end);
        const auto first = address.find_first_not_of(spaces);
        if(first == View::npos) return false;
        address = address.substr(first, address.find_last_not_of(spaces) - first + 1);
        if(!mailbox(address)) return false;
        if(end == View::npos) return true;
        text.remove_prefix(end + 1);
    }
}

bool absolute_url(View text) {
    if(text.empty() || !letter(text.front())) return false;
    const auto sep = text.find(':');
    if(sep == View::npos) return false;
    const auto scheme = text.substr(0, sep);
    for(char c : scheme) if(!letter(c) && !digit(c) && c != '+' && c != '-' && c != '.') return false;
    if(scheme.size() <= 5 && is_one_of(lowcase(std::string(scheme)), "http", "https", "ws", "wss", "ftp")) {
        text.remove_prefix(sep + 1);
        while(!text.empty() && (text.front() == '/' || text.front() == '\\')) text.remove_prefix(1);
        auto host = text.substr(0, text.find_first_of("/?#\\"));
        if(host.empty() || host.find_first_of(" <>\n\t\r") != View::npos) return false;
    }
    return true;
}

std::optional<size_t> length_limit(View attr) {
    if(attr.empty()) return {};
    size_t length;
    const auto parsed = std::from_chars(attr.data(), attr.data() + attr.size(), length);
    if(parsed.ec != std::errc{} || parsed.ptr != attr.data() + attr.size()) return {};
    return length;
}

} // namespace

bool matches_meter(View selector, View raw_value, View raw_min, View raw_max, View raw_low, View raw_high, View raw_optimum) {
    const auto min = number(raw_min).value_or(0);
    const auto max = std::max(min, number(raw_max).value_or(1));
    const auto low = std::clamp(number(raw_low).value_or(min), min, max);
    const auto high = std::clamp(number(raw_high).value_or(max), low, max);
    const auto value = std::clamp(number(raw_value).value_or(0), min, max);
    const auto optimum = std::clamp(number(raw_optimum).value_or(min / 2 + max / 2), min, max);
    if(selector == "low-value") return value < low;
    if(selector == "high-value") return value > high;
    if(optimum < low) return value < low;
    if(optimum > high) return value > high;
    return value >= low && value <= high;
}

bool defined_name(View tag) {
    if(tag.empty() || tag.front() < 'a' || tag.front() > 'z' || tag.find('-') == View::npos) return true;
    // Reserved names, including
    // the hyphenated SVG and MathML names, are never autonomous custom elements.
    for(char c : tag)
        if(c >= 0 && !letter(c) && !digit(c) && c != '-' && c != '_' && c != '.') return true;
    return tag == "annotation-xml" || tag == "color-profile" || tag == "font-face" ||
           tag == "font-face-src" || tag == "font-face-uri" || tag == "font-face-format" ||
           tag == "font-face-name" || tag == "missing-glyph";
}

unsigned field_validity(const field_constraints& f) {
    unsigned status = 0;
    if(f.type == "number" || f.type == "range") {
        auto lower = number(f.min), upper = number(f.max);
        auto value = number(f.value);
        if(f.type == "range") {
            lower = lower.value_or(0);
            upper = std::max(*lower, upper.value_or(100));
            value = std::clamp(value.value_or(*lower / 2 + *upper / 2), *lower, *upper);
        }
        if(lower || upper) status |= range_applies;
        if(!value) {
            if(!f.value.empty()) status |= bad_input;
            if(f.required) status |= missing;
            return status;
        }
        if(lower && *value < *lower) status |= too_low;
        if(upper && *value > *upper) status |= too_high;
        // A range control snaps to its allowed values before validation.
        if(f.type != "range" && !any_step(f.step)) {
            auto step = number(f.step).value_or(1);
            if(step <= 0) step = 1;
            const double base = lower.value_or(number(f.initial).value_or(0));
            const double steps = (*value - base) / step;
            if(std::isfinite(steps) && std::abs(steps - std::round(steps)) > 1e-7) status |= wrong_step;
        }
        return status;
    }
    if(f.value.empty()) return f.required ? unsigned(missing) : 0;
    if((f.type == "email" && !email(f.value, f.multiple)) || (f.type == "url" && !absolute_url(f.value)))
        status |= wrong_type;
    if(f.edited && (!f.min_length.empty() || !f.max_length.empty())) {
        size_t units = 0;
        for(unsigned char c : f.value) if((c & 0xc0) != 0x80) units += c >= 0xf0 ? 2 : 1;
        if(const auto min = length_limit(f.min_length); min && units < *min) status |= too_short;
        if(const auto max = length_limit(f.max_length); max && units > *max) status |= too_long;
    }
    return status;
}


bool control_state::restore(const element& node, bool initial) {
    *this = {};
    if(const auto* value = node.get_attr("data-sbl-control")) {
        for(const auto& token : split_string(value)) {
            if(token == "on") initial = true;
            else if(token == "off") initial = false;
            else if(token == "mixed") mixed = true;
            else if(token == "edited") edited = true;
            else if(token == "committed") committed = true;
        }
    }
    return initial;
}

bool commit_control(element& node) {
    control_state* state = nullptr;
    if(auto* input = dynamic_cast<el_input*>(&node)) state = &input->user_state;
    else if(auto* area = dynamic_cast<el_textarea*>(&node)) state = &area->user_state;
    if(!state || !state->edited || state->committed) return false;
    state->committed = true;
    return value_affects_selectors(node);
}

bool value_affects_selectors(const element& node) {
    const auto* state = dynamic_cast<const location_state*>(node.get_document()->container());
    return !state || state->watches_control_values;
}

bool content_sized_field(const element* node) {
    return node && is_one_of(node->tag(), _input_, _textarea_, _select_) &&
           interaction_keyword(node, Interaction::field_sizing) == "content";
}

namespace {
void watch_values(const element& node) {
    if(auto* state = dynamic_cast<location_state*>(node.get_document()->container()))
        state->watches_control_values = true;
}

const element* ancestor_form(const element& node) {
    for(auto* p = node.parent().get(); p; p = p->parent().get()) if(p->tag() == _form_) return p;
    return nullptr;
}

template<class Visit> void visit_tree(const element& node, const Visit& visit) {
    if(node.is_text() || node.is_comment() || is_one_of(node.tag(), __tag_before_, __tag_after_)) return;
    visit(node);
    for(const auto& child : node.children()) visit_tree(*child, visit);
}

bool missing_selection(const element& node, bool placeholder_only) {
    const bool dropdown = !node.get_attr("multiple") && length_limit(node.get_attr("size", "")).value_or(1) <= 1;
    bool first = true;
    for(const auto& child : node.children()) {
        if(child->tag() == _optgroup_) {
            for(const auto& option : child->children()) if(option->tag() == _option_) {
                if(option->is_checked()) return false;
                first = false;
            }
        } else if(child->tag() == _option_) {
            if(child->is_checked()) {
                const auto* option = dynamic_cast<const el_option*>(child.get());
                return option && option->value().empty() && (!placeholder_only || (first && dropdown));
            }
            first = false;
        }
    }
    return true;
}

bool candidate(const element& node) {
    if(!is_one_of(node.tag(), _input_, _select_, _textarea_, _button_) || node.is_disabled()) return false;
    if(node.tag() == _button_) return node.is_submit_control();
    if(node.tag() == _input_) {
        const auto type = node.get_control_type();
        if(is_one_of(type, control_type::none, control_type::button, control_type::reset)) return false;
    }
    if(node.tag() != _select_ && node.get_attr("readonly")) return false;
    for(auto p = node.parent(); p; p = p->parent()) if(p->tag() == _datalist_) return false;
    return true;
}

struct radio_group {
    bool checked = false;
    bool required = false;
};
} // namespace

// Allocate this lookup only for selectors that depend on other controls. IDs,
// names and element pointers refer to the document during this style pass.
class form_index {
    std::unordered_map<View, const element*> forms;
    std::unordered_map<const element*, const element*> submit;
    std::map<std::pair<const element*, View>, radio_group> radios;
    std::unordered_set<const element*> invalid;
    bool validated = false;
    const element& root;
public:
    explicit form_index(const element& doc_root) : root(doc_root) {
        visit_tree(root, [&](const element& node) {
            if(node.tag() == _form_) if(const auto* id = node.get_attr("id"); id && *id) forms.emplace(id, &node);
        });
        visit_tree(root, [&](const element& node) {
            if(node.is_submit_control()) {
                if(const auto* form = owner(node)) submit.emplace(form, &node);
            } else if(node.get_control_type() == control_type::radio) {
                const View name(node.get_attr("name", ""));
                if(name.empty()) return;
                auto& group = radios[{owner(node), name}];
                group.checked |= node.is_checked();
                group.required |= node.get_attr("required") != nullptr;
            }
        });
    }
    const element* owner(const element& node) const {
        const auto* id = node.get_attr("form");
        if(!id) return ancestor_form(node);
        const auto it = forms.find(id);
        return it == forms.end() ? nullptr : it->second;
    }
    bool first_submit(const element& node) const {
        const auto it = submit.find(owner(node));
        return it != submit.end() && it->second == &node;
    }
    radio_group group(const element& node) const {
        const View name(node.get_attr("name", ""));
        if(!name.empty()) {
            const auto it = radios.find({owner(node),name});
            if(it != radios.end()) return it->second;
        }
        return {node.is_checked(),node.get_attr("required") != nullptr};
    }
    bool has_invalid(const element& node);
};

namespace {
std::shared_ptr<form_index> index_for(const element& node) {
    auto doc = node.get_document();
    if(!doc->sharing) return std::make_shared<form_index>(*doc->root());
    auto& index = doc->sharing->forms;
    if(!index) index = std::make_shared<form_index>(*doc->root());
    return index;
}

unsigned issues(const element& node, const form_index* index = nullptr) {
    bool required = node.get_attr("required") != nullptr;
    if(node.tag() == _select_) return required && missing_selection(node, true) ? unsigned(missing) : 0;
    if(node.tag() == _button_ || node.is_submit_control()) return 0;
    View value;
    bool edited;
    if(auto* input = dynamic_cast<const el_input*>(&node)) {
        if(input->type() == input_type::checkbox) return required && !input->is_checked() ? unsigned(missing) : 0;
        if(input->type() == input_type::radio) {
            const auto group = index ? index->group(node) : index_for(node)->group(node);
            return group.required && !group.checked ? unsigned(missing) : 0;
        }
        value = input->field_value();
        edited = input->user_state.edited;
    } else if(auto* area = dynamic_cast<const el_textarea*>(&node)) {
        value = area->field_value();
        edited = area->user_state.edited;
    } else return 0;
    const auto type = field_type(node);
    if(type == "color") return 0;
    return field_validity({type,value,node.get_attr("min", ""),node.get_attr("max", ""),node.get_attr("step", ""),
        node.get_attr("value", ""),node.get_attr("minlength", ""),node.get_attr("maxlength", ""),required,
        node.get_attr("multiple") != nullptr,edited});
}

bool user_committed(const element& node) {
    if(auto* input = dynamic_cast<const el_input*>(&node)) return input->user_state.committed;
    if(auto* area = dynamic_cast<const el_textarea*>(&node)) return area->user_state.committed;
    if(auto* select = dynamic_cast<const el_select*>(&node)) return select->user_state.committed;
    return false;
}
} // namespace

bool same_form(const element& lhs, const element& rhs) {
    if(!lhs.get_attr("form") && !rhs.get_attr("form")) return ancestor_form(lhs) == ancestor_form(rhs);
    const auto index = index_for(lhs);
    return index->owner(lhs) == index->owner(rhs);
}

bool form_index::has_invalid(const element& node) {
    if(!validated) {
        validated = true;
        visit_tree(root, [&](const element& field) {
            if(!candidate(field) || !(issues(field, this) & ~range_applies)) return;
            if(const auto* form = owner(field)) invalid.insert(form);
            for(auto p = field.parent(); p; p = p->parent()) if(p->tag() == _fieldset_) invalid.insert(p.get());
        });
    }
    return invalid.count(&node) != 0;
}

bool matches_control(const html_tag& node, View selector) {
    const auto tag = node.tag();
    if(selector == "defined") {
        const auto* name = node.get_tagName();
        return name && !node.is_text() && !node.is_comment() && !is_one_of(tag, __tag_before_, __tag_after_) &&
               (defined_name(name) || View(node.get_attr("data-sbl-control", "")) == "defined");
    }
    if(selector == "low-value" || selector == "high-value" || selector == "optimal-value")
        return tag == _meter_ && matches_meter(selector,node.get_attr("value", ""),node.get_attr("min", ""),
            node.get_attr("max", ""),node.get_attr("low", ""),node.get_attr("high", ""),node.get_attr("optimum", ""));
    if(selector == "default") {
        if(tag == _option_) return node.get_attr("selected") != nullptr;
        if(node.is_submit_control()) return index_for(node)->first_submit(node);
        return is_one_of(node.get_control_type(), control_type::checkbox, control_type::radio) && node.get_attr("checked");
    }
    if(selector == "indeterminate") {
        if(tag == _progress_) return !node.get_attr("value");
        if(auto* input = dynamic_cast<const el_input*>(&node)) {
            if(input->type() == input_type::checkbox) return input->user_state.mixed && !node.get_attr("switch");
            if(input->type() == input_type::radio) return !index_for(node)->group(node).checked;
        }
        return false;
    }
    if(selector == "blank") {
        if(tag == _select_) return missing_selection(node, false);
        if(auto* input = dynamic_cast<const el_input*>(&node)) {
            if(is_one_of(input->type(),input_type::checkbox,input_type::radio)) return !node.is_checked();
            if(!input->is_text_control() || is_one_of(field_type(node),"range","color")) return false;
            watch_values(node);
            return input->field_value().empty();
        }
        if(auto* area = dynamic_cast<const el_textarea*>(&node)) {
            watch_values(node);
            return area->field_value().empty();
        }
        return false;
    }
    if(selector != "valid" && selector != "invalid" && selector != "in-range" && selector != "out-of-range" &&
       selector != "user-valid" && selector != "user-invalid") return false;
    if(is_one_of(tag, _form_, _fieldset_)) {
        if(selector != "valid" && selector != "invalid") return false;
        watch_values(node);
        return index_for(node)->has_invalid(node) == (selector == "invalid");
    }
    if(!candidate(node)) return false;
    watch_values(node);
    if(selector.substr(0, 5) == "user-" && !user_committed(node)) return false;
    const auto state = issues(node);
    if(selector == "in-range" || selector == "out-of-range")
        return (state & range_applies) && bool(state & (too_low | too_high)) == (selector == "out-of-range");
    return bool(state & ~range_applies) == (selector == "invalid" || selector == "user-invalid");
}
} // namespace litehtml
