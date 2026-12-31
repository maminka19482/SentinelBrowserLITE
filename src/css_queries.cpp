#include "css_queries.h"
#include <litehtml/css_parser.h>
#include <litehtml/document.h>
#include <litehtml/html.h>
#include <litehtml/html_tag.h>
#include <litehtml/render_item.h>
#include <algorithm>
#include <optional>
#include <string>
#include <vector>

namespace litehtml {
bool is_container_name(const css_token& token) {
    return token.type == IDENT && !is_one_of(token.ident(), "none", "and", "or", "not", "default", "initial",
                                              "inherit", "unset", "revert", "revert-layer");
}

bool container_has_name(const element& candidate, string_id name) {
    if (name == empty_id) return true;
    // Container names are case-sensitive. The cascaded list already lives in the
    // element's shared style, so ordinary boxes need no additional name storage.
    const auto* tag = dynamic_cast<const html_tag*>(&candidate);
    while (tag) {
        const auto* value = tag->specified_property(_id("container-name"));
        if (!value) break;
        if (value->is<string_vector>()) {
            const auto& names = value->get<string_vector>();
            return std::find(names.begin(), names.end(), _s(name)) != names.end();
        }
        if (!value->is<inherit>()) break;
        tag = dynamic_cast<const html_tag*>(tag->parent().get());
    }
    return false;
}

namespace {
enum query_axes { no_axis = 0, inline_axis = 1, block_axis = 2 };
struct predicate {
    enum kind { all, any, negate, dimension, custom } operation = all;
    std::vector<predicate> children;
    media_feature feature;
    length_vector lengths;
    string_id property = empty_id;
    std::optional<std::string> expected;

    bool matches(const element& box, const media_features& dimensions) const {
        switch (operation) {
        case all:
            return std::all_of(children.begin(), children.end(), [&](const auto& item) { return item.matches(box, dimensions); });
        case any:
            return std::any_of(children.begin(), children.end(), [&](const auto& item) { return item.matches(box, dimensions); });
        case negate:
            return !children.front().matches(box, dimensions);
        case custom: {
            css_token_vector tokens;
            if (!box.get_custom_property(property, tokens)) return false;
            if (!expected) return true;
            remove_whitespace(tokens);
            return !tokens.empty() && get_repr(tokens, 0, -1, true) == *expected;
        }
        case dimension: {
            if (lengths.empty()) return feature.check(dimensions);
            auto used = feature;
            const auto resolve = [&](const css_length& length) {
                return box.get_document()->to_pixels(length, box.css().get_font_metrics(), 0_px).value();
            };
            used.value = resolve(lengths.front());
            if (lengths.size() == 2) used.value2 = resolve(lengths.back());
            return used.check(dimensions);
        }
        }
        return false;
    }
};

struct condition {
    string_id name = empty_id;
    unsigned axes = no_axis;
    predicate expression;

    bool matches(element& subject, bool pseudo) const {
        // Determine one eligible ancestor for all features in the condition.
        // Nested rules and alternatives in a query list select independently.
        for (auto parent = pseudo ? subject.shared_from_this() : subject.parent(); parent; parent = parent->parent()) {
            const auto& style = parent->css();
            if (axes && (!style.has_size_container() || !style.contains_size(!(axes & block_axis)) ||
                         ((axes & block_axis) && style.get_container_type() != container_type_size))) continue;
            if (!container_has_name(*parent, name)) continue;
            media_features dimensions{};
            if (axes) {
                auto item = parent->get_render_item();
                if (!item) return false;
                dimensions.width = item->pos().width;
                dimensions.height = item->pos().height;
            }
            return expression.matches(*parent, dimensions);
        }
        return false;
    }
};

// Parse Boolean combinations from component values. The renderer's existing
// media feature parser handles ranges, orientation, ratios and min/max syntax.
struct query_parser {
    const std::shared_ptr<document>& doc;
    unsigned& axes;

    bool style_feature(const css_token_vector& items, predicate& out) {
        if (items.empty() || items.front().type != IDENT || items.front().name().compare(0, 2, "--") != 0 ||
            items.front().name().size() == 2) return false;
        if (items.size() != 1) {
            if (items[1].ch != ':' || !is_declaration_value(items, 2)) return false;
            out.expected = get_repr(items, 2, -1, true);
        }
        out.operation = predicate::custom;
        out.property = _id(items.front().name());
        return true;
    }

    bool size_feature(const css_token& item, predicate& out) {
        auto leaf = item;
        for (auto& token : leaf.value) {
            if (token.type != IDENT) continue;
            const auto keyword = token.ident();
            const auto prefix = is_one_of(keyword.substr(0, 4), "min-", "max-") ? keyword.substr(0, 4) : "";
            const auto key = keyword.substr(prefix.size());
            if (key == "inline-size") token.name() = prefix + "width";
            if (key == "block-size") token.name() = prefix + "height";
        }
        if (!parse_media_feature(leaf, out.feature, doc, &out.lengths)) return false;
        const auto& key = out.feature.name;
        if (key == "width") axes |= inline_axis;
        else if (key == "height") axes |= block_axis;
        else if (key == "orientation" || key == "aspect-ratio") axes |= inline_axis | block_axis;
        else return false;
        out.operation = predicate::dimension;
        return true;
    }

    bool parse(const css_token_vector& items, size_t i, bool styles, predicate& result, unsigned depth = 0) {
        if (depth >= 32 || i == items.size()) return false;
        if (styles && items.front().ident().compare(0, 2, "--") == 0) return style_feature(items, result);
        if (items[i].ident() == "not") {
            if (items.size() != i + 2) return false;
            result.operation = predicate::negate;
            ++i;
        } else if (items.size() > i + 1) {
            const auto op = items[i + 1].ident();
            if (!is_one_of(op, "and", "or")) return false;
            result.operation = op == "and" ? predicate::all : predicate::any;
        }
        while (i < items.size()) {
            auto& child = result.children.emplace_back();
            const auto& tok = items[i++];
            if (tok.type == CV_FUNCTION && !styles && equal_i(tok.name(), "style")) {
                if (!parse(tok.value, 0, true, child, depth + 1)) return false;
            } else if (tok.type == ROUND_BLOCK && !tok.value.empty()) {
                const auto& first = tok.value.front();
                if (first.type == ROUND_BLOCK || first.ident() == "not" ||
                    (first.type == CV_FUNCTION && equal_i(first.name(), "style"))) {
                    if (!parse(tok.value, 0, styles, child, depth + 1)) return false;
                } else if (styles ? !style_feature(tok.value, child) : !size_feature(tok, child)) return false;
            } else return false;
            if (i == items.size()) break;
            if (items[i++].ident() != (result.operation == predicate::all ? "and" : "or") || i == items.size())
                return false;
        }
        return true;
    }
};
} // namespace

struct container_query {
    std::vector<condition> alternatives;
    std::shared_ptr<const container_query> outer;
    unsigned depth = 0;
};

std::shared_ptr<const container_query> parse_container_query(const css_token_vector& input,
    const std::shared_ptr<document>& doc, const std::shared_ptr<const container_query>& outer) {
    if (!doc || (outer && outer->depth >= 32)) return nullptr;
    auto tokens = normalize(input, f_componentize | f_remove_whitespace, [](const auto& a, const auto& b) {
        return is_one_of(a.ch, '<', '>') && b.ch == '=';
    });
    if (tokens.empty()) return nullptr;
    auto query = std::make_shared<container_query>();
    query->outer = outer;
    query->depth = outer ? outer->depth + 1 : 1;
    for (const auto& items : parse_comma_separated_list(tokens)) {
        if (items.empty()) return nullptr;
        auto& entry = query->alternatives.emplace_back();
        size_t index = 0;
        if (is_container_name(items.front())) entry.name = _id(items[index++].name());
        if (index == items.size()) continue;
        query_parser parser{doc, entry.axes};
        if (!parser.parse(items, index, false, entry.expression)) return nullptr;
    }
    return query;
}

bool matches_container_query(const container_query& query, element& subject, bool pseudo) {
    for (auto part = &query; part; part = part->outer.get()) {
        if (!std::any_of(part->alternatives.begin(), part->alternatives.end(),
                         [&](const auto& item) { return item.matches(subject, pseudo); })) return false;
    }
    return true;
}
} // namespace litehtml
