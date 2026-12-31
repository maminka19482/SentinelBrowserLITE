#include <litehtml/style.h>
#include <algorithm>
#include <set>

namespace litehtml {
namespace {
// Presentational hints, author rules and style attributes share an origin.
// They retain separate precedence within that origin.
std::uint32_t origin(const property_value& value) {
    if (value.m_cascade_scope == cascade_scope_user_agent || value.m_cascade_scope == cascade_scope_user)
        return value.m_cascade_scope;
    return cascade_scope_author;
}
}

void style::save_fallback(string_id name, const property_value& candidate) {
    if (!m_fallbacks) m_fallbacks = std::make_shared<fallback_list>();
    else if (m_fallbacks.use_count() > 1) m_fallbacks = std::make_shared<fallback_list>(*m_fallbacks);
    for (auto& [key, old] : *m_fallbacks) {
        if (key == name && old.m_cascade_scope == candidate.m_cascade_scope &&
            old.m_cascade_rank == candidate.m_cascade_rank) {
            if (cascade_wins(candidate, old)) old = candidate;
            return;
        }
    }
    m_fallbacks->emplace_back(name, candidate);
}

const property_value* style::rollback(string_id name, string_id alias, bool all) const {
    // Restrictions accumulate when the previous layer itself requests rollback.
    // Sort just this property's candidates, only when a rollback actually wins.
    const auto all_id = _id("all");
    std::vector<const property_value*> candidates;
    const auto add = [&](const auto& entries) {
        for (const auto& [key, value] : entries)
            if (key == name || key == alias || (all && key == all_id)) candidates.push_back(&value);
    };
    add(m_properties);
    if (m_fallbacks) add(*m_fallbacks);
    std::sort(candidates.begin(), candidates.end(), [](const auto* a, const auto* b) {
        return cascade_wins(*a, *b) && !cascade_wins(*b, *a);
    });
    unsigned excluded_origins = 0;
    std::set<std::pair<std::uint32_t, std::uint32_t>> excluded_layers;
    for (const auto* value : candidates) {
        const unsigned bit = 1u << origin(*value);
        const auto layer = std::make_pair(value->m_cascade_scope, value->m_cascade_rank);
        if ((excluded_origins & bit) || excluded_layers.count(layer)) continue;
        if (!value->is<css_wide>() || value->get<css_wide>() < css_wide::revert) return value;
        if (value->get<css_wide>() == css_wide::revert) excluded_origins |= bit;
        else excluded_layers.insert(layer);
    }
    return nullptr;
}
}
