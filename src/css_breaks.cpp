#include <litehtml/html_tag.h>
#include <litehtml/render_item.h>
#include <algorithm>
#include <string_view>

namespace litehtml {
namespace {
// Break controls are needed only for a print job or a multicolumn flow. Keep
// them in the cascaded style instead of enlarging every computed style.
const property_value* declaration(const render_item& item, string_id id, bool inherited = false) {
    for (auto el = item.src_el(); el; el = el->parent()) {
        const auto* tag = dynamic_cast<const html_tag*>(el.get());
        const auto* value = tag ? tag->specified_property(id) : nullptr;
        if (!value && !inherited) return nullptr;
        if (value && !value->is<inherit>()) return value;
    }
    return nullptr;
}

std::string_view keyword(const render_item& item, string_id id) {
    const auto* value = declaration(item, id);
    if (value && value->is<std::string>()) return value->get<std::string>();
    return "auto";
}

size_t line_limit(const render_item& item, string_id id) {
    const auto* value = declaration(item, id, true);
    return value && value->is<int>() ? static_cast<size_t>(value->get<int>()) : 2;
}

struct Range {
    const render_item* owner;
    size_t start;
    std::string_view page;
};
}

void annotate_breaks(std::vector<fragment_atom>& atoms, const render_item* root, bool paged) {
    if (atoms.empty()) return;
    static const auto before = _id("break-before"), after = _id("break-after"), inside = _id("break-inside");
    static const auto page = _id("page"), orphans = _id("orphans"), widows = _id("widows");
    const bool rtl = root->css().get_direction() == css_direction_rtl;
    const auto avoids = [paged](std::string_view value) {
        return value == "avoid" || value == (paged ? "avoid-page" : "avoid-column");
    };
    const auto edge = [&](size_t i, std::string_view value) {
        if (i >= atoms.size() || value == "auto") return;
        auto& atom = atoms[i];
        if (avoids(value)) atom.avoid_before = true;
        else if (value == "always" || value == (paged ? "page" : "column")) atom.before = forced_break::always;
        else if (paged && (value == "left" || value == (rtl ? "recto" : "verso"))) atom.before = forced_break::left;
        else if (paged && (value == "right" || value == (rtl ? "verso" : "recto"))) atom.before = forced_break::right;
    };
    // Contiguous atom ranges correspond to subtrees. Resolve a boundary only
    // when entering or leaving that subtree, including boxes with many lines.
    std::vector<Range> open;
    std::vector<const render_item*> path;
    std::string_view last_page = "auto";
    for (size_t i = 0; i <= atoms.size();) {
        path.clear();
        if (i < atoms.size()) {
            for (auto* item = atoms[i].owner; item && item != root; item = item->parent().get()) path.push_back(item);
            std::reverse(path.begin(), path.end());
        }
        size_t common = 0;
        while (common < open.size() && common < path.size() && open[common].owner == path[common]) ++common;
        while (open.size() > common) {
            const auto box = open.back();
            open.pop_back();
            if (avoids(keyword(*box.owner, inside))) {
                auto& end = atoms[box.start].keep_until;
                end = std::max(end, atoms[i-1].bottom);
            }
            edge(i, keyword(*box.owner, after));
        }
        if (i == atoms.size()) break;
        for (size_t j = common; j < path.size(); ++j) {
            auto name = paged ? keyword(*path[j], page) : std::string_view("auto");
            if (name == "auto" && !open.empty()) name = open.back().page;
            open.push_back({path[j], i, name});
            edge(i, keyword(*path[j], before));
        }
        const auto name = open.empty() ? std::string_view("auto") : open.back().page;
        if (i && name != last_page && atoms[i].before == forced_break::none) atoms[i].before = forced_break::always;
        last_page = name;
        const auto& owner = *atoms[i].owner;
        const size_t start = i++;
        while (i < atoms.size() && atoms[i].owner == &owner) ++i;
        if (i - start > 1 && owner.fragments_into_lines()) {
            const size_t first = line_limit(owner, orphans), last = line_limit(owner, widows);
            for (size_t j = start + 1; j < i; ++j)
                if (j - start < first || i - j < last) atoms[j].avoid_before = true;
        }
    }
    // Move an avoid group only when it fits on a fresh sheet. A forced
    // boundary inside the group always takes precedence over avoiding it.
    pixel_t forced_top = atoms.back().bottom;
    for (size_t i = atoms.size(); i-- > 0;) {
        auto& atom = atoms[i];
        if (atom.keep_until > forced_top) atom.keep_until = forced_top;
        if (atom.before != forced_break::none) forced_top = atom.top;
        else if (i && atom.avoid_before) {
            auto& end = atoms[i-1].keep_until;
            end = std::max(end, std::max(atom.bottom, atom.keep_until));
        }
    }
}
}
