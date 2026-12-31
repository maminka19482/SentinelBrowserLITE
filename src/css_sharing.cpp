#include "css_sharing.h"
#include <litehtml/css_parser.h>
#include <litehtml/document_container.h>
#include <algorithm>

namespace litehtml {
namespace {
// Use the same case folding and low bits as the passive SVG index. A hash
// collision can only keep an extra rule in the ordinary selector parser.
std::uint16_t name_hash(std::string_view word) {
    std::uint32_t hash = 2166136261u;
    for (unsigned char c : word) hash = (hash ^ (c >= 'A' && c <= 'Z' ? c + 32 : c)) * 16777619u;
    return static_cast<std::uint16_t>(hash);
}

bool depends_on_element(const css_token_vector& tokens) {
    for (const auto& token : tokens) {
        if (!token.is_component_value()) continue;
        if (token.type == CV_FUNCTION) {
            const auto name = lowcase(token.name());
            if (name == "attr" || name == "sibling-index" || name == "sibling-count" ||
                name == "random" || name == "random-item" || name == "if" || name == "anchor" ||
                name == "anchor-size" || name == "container-progress") return true;
        }
        if (depends_on_element(token.value)) return true;
    }
    return false;
}
}

void style_sharing::index_snapshot(const element& root) {
    snapshot = dynamic_cast<const sbl::SelectorSnapshot*>(doc.container());
    if (snapshot) index_elements(root);
    if (snapshot) for (const auto* group : {&tags, &classes, &ids})
        for (const auto& entry : *group) name_bits.set(name_hash(_s(entry.first)));
}

bool style_sharing::absent(std::string_view name) const {
    const auto hash = name_hash(name);
    const auto svg = snapshot->svg_tags | snapshot->svg_classes | snapshot->svg_ids;
    return !name_bits.test(hash) && !(svg & (std::uint64_t{1} << (hash % 64)));
}

// Skip a flat rule only when a required name is absent. Leave comments,
// escapes, selector lists, nested rules, strings and URL syntax to the full
// tokenizer. A rejected fast path leaves the input completely untouched.
void css_parser::skip_absent_rules(const style_sharing& pass) {
    if (!m_stream || m_index != static_cast<int>(m_tokens.size())) return;
    const std::string_view text = m_stream->str;
    if (text.size() < 32768) return;
    auto at = static_cast<size_t>(m_stream->index);
    const auto ident = [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
               (c >= '0' && c <= '9') || c == '-' || c == '_';
    };
    while (at < text.size()) {
        while (at < text.size() && (text[at] == ' ' || text[at] == '\n' || text[at] == '\t')) ++at;
        if (at == text.size() || text.substr(at, 3) == "-->") return;
        for (;;) {
            if (text[at] == '.' || text[at] == '#') ++at;
            const auto start = at;
            while (at < text.size() && ident(text[at])) ++at;
            if (at == start || at == text.size() || static_cast<unsigned char>(text[at]) >= 128 ||
                text[at] == '\\' || text[at] == '|') return;
            if (pass.absent(text.substr(start, at - start))) break;
            if (text[at] != '.' && text[at] != '#') return;
        }
        for (; at < text.size() && text[at] != '{'; ++at) {
            const char c = text[at];
            if (!ident(c) && c != ' ' && c != '.' && c != '#' && c != ':' &&
                c != '>' && c != '+' && c != '~' && c != '*' && c != '\n' && c != '\t') return;
        }
        if (at == text.size()) return;
        unsigned depth = 0;
        for (++at; at < text.size() && text[at] != '}'; ++at) {
            switch (text[at]) {
            case '{': case '[': case ']': case '\\': case '"': case '\'': return;
            case '/': if (at+1 < text.size() && text[at+1] == '*') return; break;
            case '(':
                if (at >= 3 && (text[at-3] | 32) == 'u' && (text[at-2] | 32) == 'r' && (text[at-1] | 32) == 'l') return;
                ++depth;
                break;
            case ')': if (!depth) return; --depth; break;
            }
        }
        if (depth || at == text.size()) return;
        m_stream->index = static_cast<int>(++at);
        m_stream->current_char = '}';
    }
}

void style_sharing::index_elements(const element& node) {
    if (const auto* tag = dynamic_cast<const html_tag*>(&node)) {
        terms += 2 + tag->classes().size();
        if (terms > 65536) {
            // Never turn a pathological class list into an unbounded side table.
            snapshot = nullptr;
            finish_index();
            return;
        }
        tags[tag->tag()].push_back(tag);
        if (tag->id() != empty_id) ids[tag->id()].push_back(tag);
        for (auto name : tag->classes()) classes[name].push_back(tag);
    }
    for (const auto& child : node.children()) {
        if (!snapshot) break;
        index_elements(*child);
    }
}

namespace {
// This is a negative filter over immutable names, never a positive match.
// State, structural pseudos, attributes and sibling relationships can change.
// Unknown alternatives and exhausted budgets must keep the rule alive.
bool possible_path(const css_selector&, const html_tag&, unsigned&, unsigned);

bool possible_subject(const css_element_selector& compound, const html_tag& tag, unsigned& budget, unsigned depth) {
    if (compound.m_tag != star_id && compound.m_tag != tag.tag()) return false;
    for (const auto& attr : compound.m_attrs) {
        if (!budget) return true;
        --budget;
        if (attr.type == select_class && std::find(tag.classes().begin(), tag.classes().end(), attr.name) == tag.classes().end())
            return false;
        if (attr.type == select_id && attr.name != tag.id()) return false;
        if (attr.type == select_nesting || (attr.type == select_pseudo_class && (attr.name == _is_ || attr.name == _where_))) {
            if (std::none_of(attr.selector_list.begin(), attr.selector_list.end(), [&](const auto& branch) {
                return possible_path(*branch, tag, budget, depth + 1);
            })) return false;
        }
    }
    return true;
}

bool possible_path(const css_selector& selector, const html_tag& tag, unsigned& budget, unsigned depth) {
    if (!budget || depth > 12) return true;
    --budget;
    if (!possible_subject(selector.m_right, tag, budget, depth)) return false;
    auto* node = &tag;
    for (auto* part = &selector; part->m_left; part = part->m_left.get()) {
        if (part->m_combinator != combinator_descendant && part->m_combinator != combinator_child) return true;
        // Treat a child as a descendant too. Taking the nearest possible
        // ancestor then leaves a superset of the paths for the next test.
        do {
            if (!budget) return true;
            --budget;
            auto parent = node->parent();
            if (!parent) return false;
            node = dynamic_cast<const html_tag*>(parent.get());
            if (!node) return true;
        } while (!possible_subject(part->m_left->m_right, *node, budget, depth));
    }
    return true;
}
}

bool style_sharing::may_match(const css_selector& selector) const {
    // Probe the least frequent required name. In particular, several common
    // classes may never occur together, or below the required ancestor.
    const subjects* smallest = nullptr;
    const css_selector* start = nullptr;
    bool svg = snapshot->svg_tags != 0;
    for (auto* part = &selector; part; part = part->m_left.get()) {
        const auto probe = [&](const occurrences& names, std::uint64_t svg_names, string_id name) {
            const auto found = names.find(name);
            const bool in_svg = svg_names && (svg_names & sbl::SelectorSnapshot::bit(_s(name)));
            if (part == &selector && !in_svg) svg = false;
            if (found == names.end()) return in_svg;
            if (!smallest || found->second.size() < smallest->size()) {
                smallest = &found->second;
                start = part;
            }
            return true;
        };
        const auto& compound = part->m_right;
        if (compound.m_tag != star_id && !probe(tags, snapshot->svg_tags, compound.m_tag)) return false;
        for (const auto& attr : compound.m_attrs) {
            if (attr.type == select_class && !probe(classes, snapshot->svg_classes, attr.name)) return false;
            if (attr.type == select_id && !probe(ids, snapshot->svg_ids, attr.name)) return false;
            // Passive SVG descendants only accept direct ID, class and tag tests.
            if (attr.type != select_id && attr.type != select_class) svg = false;
        }
    }
    if (svg || !smallest) return true;
    unsigned budget = 4096;
    for (auto* tag : *smallest) if (possible_path(*start, *tag, budget, 0)) return true;
    return false;
}

void style_sharing::share_branches(css_selector& selector, unsigned depth) {
    // Only the rule root receives source order, media, layer and declarations.
    // Its ancestors and functional pseudo arguments are immutable after parsing.
    if (depth == 32) return;
    if (selector.m_left) share_branch(selector.m_left, depth + 1);
    for (auto& attr : selector.m_right.m_attrs)
        for (auto& child : attr.selector_list) share_branch(child, depth + 1);
}

void style_sharing::share_branch(css_selector::ptr& branch, unsigned depth) {
    // Nested rules already share their parent. Do not walk it again for each &.
    if (branch.use_count() != 1) return;
    share_branches(*branch, depth);
    const auto& right = branch->m_right;
    auto hash = static_cast<size_t>(right.m_tag);
    const auto mix = [&](size_t v) { hash ^= v + 0x9e3779b9u + (hash << 6) + (hash >> 2); };
    mix(branch->m_combinator);
    mix(reinterpret_cast<size_t>(branch->m_left.get()) >> 4);
    for (const auto& attr : right.m_attrs) {
        mix(attr.name);
        mix(attr.type);
        for (const auto& child : attr.selector_list) mix(reinterpret_cast<size_t>(child.get()) >> 4);
    }

    // A collision can only evict an entry. Compare the whole compound, including
    // argument order and the leading relation on a relative :has() selector.
    if (branches.empty()) branches.resize(2048);
    auto& cached = branches[hash % branches.size()];
    const auto equal = [](const css_attribute_selector& a, const css_attribute_selector& b) {
        return a.type == b.type && a.prefix == b.prefix && a.name == b.name && a.value == b.value &&
            a.matcher == b.matcher && a.caseless_match == b.caseless_match && a.a == b.a && a.b == b.b &&
            a.selector_list == b.selector_list;
    };
    if (cached && cached->m_left == branch->m_left && cached->m_combinator == branch->m_combinator &&
        cached->m_right.m_tag == right.m_tag && cached->m_right.m_prefix == right.m_prefix &&
        std::equal(right.m_attrs.begin(), right.m_attrs.end(), cached->m_right.m_attrs.begin(),
                   cached->m_right.m_attrs.end(), equal)) {
        branch = cached;
    } else {
        cached = branch;
    }
}

const style_sharing::positions* style_sharing::candidates(const css& sheet, const html_tag& tag) {
    const auto& selectors_in_sheet = sheet.selectors();
    if (selectors_in_sheet.size() < 48 || selectors_in_sheet.size() > 65536 || tag.classes().size() > 64) return nullptr;
    if (index.sheet != &sheet) {
        index = {};
        index.sheet = &sheet;
        for (unsigned i = 0; i < selectors_in_sheet.size(); ++i) {
            const auto& subject = selectors_in_sheet[i]->m_right;
            positions* bucket = nullptr;
            for (const auto& attr : subject.m_attrs) {
                if (attr.type == select_id) { bucket = &index.ids[attr.name]; break; }
                if (!bucket && attr.type == select_class) bucket = &index.classes[attr.name];
            }
            if (!bucket) bucket = subject.m_tag == star_id ? &index.other : &index.tags[subject.m_tag];
            bucket->push_back(i);
        }
    }
    // Restore the original sorted cascade order across buckets. Repeating a
    // class in HTML must not replay a declaration or a generated pseudo twice.
    auto& selected = index.candidates;
    selected = index.other;
    const auto append = [&](const auto& buckets, string_id name) {
        const auto entry = buckets.find(name);
        if (entry != buckets.end()) selected.insert(selected.end(), entry->second.begin(), entry->second.end());
    };
    append(index.tags, tag.tag());
    if (tag.id() != empty_id) append(index.ids, tag.id());
    const auto& names = tag.classes();
    for (auto it = names.begin(); it != names.end(); ++it)
        if (std::find(names.begin(), it, *it) == it) append(index.classes, *it);
    if (selected.size() > index.other.size()) std::sort(selected.begin(), selected.end());
    return &selected;
}

bool style::has_substitutions() const {
    return std::any_of(m_properties.begin(), m_properties.end(), [](const auto& p) { return p.second.m_has_var; });
}

bool style::element_dependent(bool& inherited) const {
    bool dependent = false;
    for (const auto& [name, value] : m_properties) {
        if (name == _container_type_) dependent = true;
        if (value.is<css_token_vector>() && depends_on_element(value.get<css_token_vector>())) {
            dependent = true;
            if (_s(name).compare(0, 2, "--") == 0) inherited = true;
        }
    }
    return dependent;
}

void style_sharing::combine(cascaded_style& current, std::vector<const style*> matched) {
    // A private starting point (typically a presentation hint) cannot recur.
    // Combine those rules in place, without pinning another copy of the map.
    if (current.storage().use_count() == 1) {
        for (auto* rule : matched) current.combine(*rule);
        return;
    }
    rule_key key{current.storage(), std::move(matched)};
    if (auto it = rules.find(key); it != rules.end()) {
        current.replace(it->second);
        return;
    }
    for (auto* rule : key.second) current.combine(*rule);
    if (rules.size() >= max_entries || rule_count + key.second.size() > 32768) return;
    rule_count += key.second.size();
    rules.emplace(std::move(key), current.storage());
}

bool style_sharing::match_order::operator()(const matches& a, const matches& b) const {
    if (a->size() != b->size()) return a->size() < b->size();
    return std::lexicographical_compare(a->begin(), a->end(), b->begin(), b->end(),
        [](const used_selector& left, const used_selector& right) {
            // css_selector::ptr orders by specificity, which is insufficient
            // here. Both the rule identity and its current match state matter.
            if (left.m_selector.get() != right.m_selector.get())
                return std::less<const css_selector*>{}(left.m_selector.get(), right.m_selector.get());
            return std::tie(left.m_used, left.m_query_matches) < std::tie(right.m_used, right.m_query_matches);
        });
}

void style_sharing::share(selector_matches& list) {
    if (!list.data || list.data->empty() || list.data.use_count() != 1) return;
    if (auto found = matched_rules.find(list.data); found != matched_rules.end()) {
        list.data = *found;
    } else if (matched_rules.size() < max_entries && selectors + list.data->size() <= 65536) {
        selectors += list.data->size();
        matched_rules.insert(list.data);
    }
}

namespace {
auto metrics_key(const font_metrics& m) {
    return std::make_tuple(m.font_size.value(), m.height.value(), m.ascent.value(), m.descent.value(), m.x_height.value(),
        m.ch_width.value(), m.cap_height.value(), m.ic_width.value(), m.line_height.value(), m.draw_spaces,
        m.math_script, m.math_script_script, m.sub_shift.value(), m.super_shift.value());
}
auto layout_key(const text_layout& t) {
    return std::make_tuple(t.tab_size, t.line_step, t.line_padding, t.whitespace, t.trim, t.wrap, t.align_last,
        t.justify, t.word_space, t.word_break, t.overflow_wrap, t.line_break, bool(t.nowrap), bool(t.tab_number),
        bool(t.hanging), bool(t.each_line), bool(t.decoration_edges), bool(t.no_hyphens), t.hyphen_character);
}
bool same_text(const css_properties& a, const css_properties& b) {
    const auto& x = a.line_height().css_value;
    const auto& y = b.line_height().css_value;
    return a.get_white_space() == b.get_white_space() && a.get_text_transform() == b.get_text_transform() &&
        a.get_visibility() == b.get_visibility() && a.line_height().computed_value.value() == b.line_height().computed_value.value() &&
        x.is_predefined() == y.is_predefined() && x.predef() == y.predef() && x.units() == y.units() && x.val() == y.val() &&
        layout_key(a.text()) == layout_key(b.text()) && metrics_key(a.get_font_metrics()) == metrics_key(b.get_font_metrics());
}
}

style_sharing::computed_style* style_sharing::text_for(const element::ptr& parent) {
    // el_text copies just these values from its parent. Color, borders and
    // background need not keep thousands of otherwise identical styles alive.
    const auto& css = parent->css();
    if (css.line_height().css_value.is_expression()) return nullptr;
    for (auto p = parent; p && p->css().get_display() == display_inline; p = p->parent())
        if (p->css().get_position() == element_position_relative) return nullptr;
    const auto range = text_styles.equal_range(css.get_font());
    for (auto it = range.first; it != range.second; ++it)
        if (it->second && same_text(*it->second, css)) return &it->second;
    if (text_styles.size() >= max_entries) return nullptr;
    return &text_styles.emplace_hint(range.second, css.get_font(), nullptr)->second;
}

void style_sharing::add_inline(cascaded_style& current, const char* text) {
    auto it = inline_styles.find(text);
    if (it == inline_styles.end()) {
        style parsed;
        parsed.m_cascade_scope = cascade_scope_inline;
        parsed.add(text, "", doc.container());
        if (inline_styles.size() >= 512) return current.combine(parsed);
        it = inline_styles.emplace(text, std::move(parsed)).first;
    }
    combine(current, it->second);
}

style_sharing::result* style_sharing::computed(const cascaded_style& current, const computed_style& parent,
                                               string_id tag, bool replaced) {
    if (inherited_dependency && current.read().has_substitutions()) return nullptr;
    const compute_key key{current.storage(), parent, tag, replaced};
    if (auto it = computed_styles.find(key); it != computed_styles.end()) return &it->second;
    if (computed_styles.size() >= max_entries) return nullptr;
    if (current.read().element_dependent(inherited_dependency)) return nullptr;
    if (current.storage() && current.storage().use_count() == 2) return nullptr; // current and key only
    return &computed_styles[key];
}
}
