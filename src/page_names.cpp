#include "page_names.h"

#include <algorithm>
#include <stdexcept>
#include <string_view>

namespace {
using litehtml::string_id;
constexpr int builtins = litehtml::_text_shadow_ + 1;
constexpr int first_local = builtins + 2; // The empty and universal selectors are also shared.

struct BuiltinNames {
    std::vector<std::string> names;
    std::unordered_map<std::string_view, string_id> ids;

    BuiltinNames() {
        names.reserve(first_local);
        std::string_view list(litehtml::initial_string_ids);
        while (!list.empty()) {
            const auto comma = list.find(',');
            auto token = list.substr(0, comma);
            const auto begin = token.find('_'), end = token.rfind('_');
            if (begin != token.npos && begin < end) {
                auto& name = names.emplace_back(token.substr(begin + 1, end - begin - 1));
                std::replace(name.begin(), name.end(), '_', '-');
            }
            if (comma == list.npos) break;
            list.remove_prefix(comma + 1);
        }
        if (names.size() != builtins) throw std::logic_error("litehtml string_id table changed");
        names.emplace_back("");
        names.emplace_back("*");
        ids.reserve(names.size());
        for (int i = 0; i < first_local; ++i) ids.emplace(names[i], static_cast<string_id>(i));
    }
};

const BuiltinNames& shared() {
    static const BuiltinNames table;
    return table;
}
}

namespace sbl {
thread_local PageNames* PageNames::current = nullptr;

void PageNames::reset() {
    decltype(names){}.swap(names);
    decltype(ids){}.swap(ids);
}

string_id PageNames::intern(const std::string& name) {
    const auto& fixed = shared().ids;
    const auto found = fixed.find(name);
    if (found != fixed.end()) return found->second;
    if (!current) throw std::logic_error("litehtml name outside a document");
    auto& table = *current;
    const auto id = static_cast<string_id>(first_local + table.names.size());
    const auto [it, inserted] = table.ids.try_emplace(name, id);
    // Rehashing preserves references to the keys, including short strings.
    if (inserted) {
        try { table.names.push_back(&it->first); }
        catch (...) {
            table.ids.erase(it);
            throw;
        }
    }
    return it->second;
}

const std::string& PageNames::lookup(string_id id) {
    if (id < first_local) return shared().names.at(id);
    if (!current) throw std::logic_error("litehtml lookup outside a document");
    return *current->names.at(id - first_local);
}
}

namespace litehtml {
const string_id empty_id = static_cast<string_id>(builtins);
const string_id star_id = static_cast<string_id>(builtins + 1);
string_id _id(const std::string& name) { return sbl::PageNames::intern(name); }
const std::string& _s(string_id id) { return sbl::PageNames::lookup(id); }
}
