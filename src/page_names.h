#pragma once

#include <litehtml/string_id.h>
#include <optional>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace sbl {
// litehtml's _id and _s have no document argument. Scope the lookup table to
// each call into the engine, including nested calls made from window messages.
class PageNames {
    std::unordered_map<std::string, litehtml::string_id> ids;
    std::vector<const std::string*> names;
    static thread_local PageNames* current;

public:
    PageNames() = default;
    PageNames(const PageNames&) = delete;
    PageNames& operator=(const PageNames&) = delete;

    class Scope {
        PageNames* previous;
    public:
        explicit Scope(PageNames& table) noexcept : previous(current) { current = &table; }
        ~Scope() { current = previous; }
        Scope(const Scope&) = delete;
        Scope& operator=(const Scope&) = delete;
    };

    void reset();
    bool contains(const std::string& name) const { return ids.find(name) != ids.end(); }
    static std::optional<litehtml::string_id> builtin(std::string_view name);
    static litehtml::string_id intern(const std::string& name);
    static const std::string& lookup(litehtml::string_id id);
};
}
