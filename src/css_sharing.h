#pragma once

#include <litehtml/document.h>
#include <litehtml/html_tag.h>
#include "selector_snapshot.h"
#include <bitset>
#include <map>
#include <set>
#include <tuple>
#include <unordered_map>
#include <utility>

namespace litehtml {
// Local to one application of the document stylesheets. The key retains the
// input style, so a recycled allocation can never stand for an earlier chain.
class style_sharing {
    using computed_style = std::shared_ptr<css_properties>;
    using rule_key = std::pair<style::ptr, std::vector<const style*>>;
    using compute_key = std::tuple<style::ptr, computed_style, string_id, bool>;
    struct result {
        style::ptr resolved;
        computed_style computed;
    };
    using matches = std::shared_ptr<used_selector::vector>;
    struct match_order { bool operator()(const matches& a, const matches& b) const; };
    document& doc;
    style_sharing* previous;
    std::map<rule_key, style::ptr> rules;
    std::map<std::string, style, std::less<>> inline_styles;
    std::map<compute_key, result> computed_styles;
    std::multimap<uint_ptr, computed_style> text_styles;
    std::set<matches, match_order> matched_rules;
    // Unique inputs should not retain a succession of intermediate maps.
    static constexpr size_t max_entries = 2048;
    size_t rule_count = 0, selectors = 0;
    bool inherited_dependency = false;
    using subjects = std::vector<const html_tag*>;
    using occurrences = std::unordered_map<string_id, subjects>;
    occurrences tags, classes, ids;
    size_t terms = 0;
    const sbl::SelectorSnapshot* snapshot = nullptr;
    std::bitset<65536> name_bits;
    void index_elements(const element& node);
    css_selector::vector branches;
    void share_branch(css_selector::ptr& branch, unsigned depth);

    using positions = std::vector<unsigned>;
    struct rule_index {
        const css* sheet = nullptr;
        std::unordered_map<string_id, positions> tags, classes, ids;
        positions other, candidates;
    } index;

public:
    // Built only for group-dependent form selectors, once per style pass.
    std::shared_ptr<class form_index> forms;
    // Substitution can depend on an inherited custom value. Track this along
    // the active ancestor chain, so a dynamic subtree cannot disable sharing
    // for every element encountered later in the document.
    class scope {
        style_sharing* pass;
        bool previous;
    public:
        explicit scope(style_sharing* p) : pass(p), previous(p && p->inherited_dependency) {}
        ~scope() { if (pass) pass->inherited_dependency = previous; }
    };
    explicit style_sharing(document& d) : doc(d), previous(d.sharing) { doc.sharing = this; }
    ~style_sharing() { finish(); }
    void finish() {
        if (doc.sharing != this) return;
        doc.sharing = previous;
        forms.reset();
        computed_styles.clear();
        text_styles.clear();
        matched_rules.clear();
        rules.clear();
        inline_styles.clear();
    }
    void combine(cascaded_style& current, std::vector<const style*> rules);
    void combine(cascaded_style& current, const style& rule) { combine(current, std::vector<const style*>{&rule}); }
    // Only ordinary rules on the same element are batched. Generated content
    // and selection styles have their own targets and are still applied in place.
    class cascade {
        style_sharing* pass;
        cascaded_style& current;
        std::vector<const style*> matched;
    public:
        cascade(style_sharing* p, cascaded_style& target) : pass(p), current(target) {}
        void append(const style& rule) {
            if (!pass) current.combine(rule);
            else if (!rule.empty()) matched.push_back(&rule);
        }
        void apply() {
            if (!matched.empty()) pass->combine(current, std::exchange(matched, {}));
        }
    };
    void index_snapshot(const element& root);
    bool indexed() const { return snapshot != nullptr; }
    bool absent(std::string_view name) const;
    bool may_match(const css_selector& selector) const;
    void share_branches(css_selector& selector, unsigned depth = 0);
    void finish_parsing() { css_selector::vector().swap(branches); }
    // The result is scratch space for just the current element. A null
    // pointer requests the original linear walk over the sorted sheet.
    const positions* candidates(const css& sheet, const html_tag& tag);
    void finish_index() { index = {}; tags = {}; classes = {}; ids = {}; }
    void share(selector_matches& list);
    computed_style* text_for(const element::ptr& parent);
    void add_inline(cascaded_style& current, const char* text);
    result* computed(const cascaded_style& declarations, const computed_style& parent, string_id tag, bool replaced);
};
}
