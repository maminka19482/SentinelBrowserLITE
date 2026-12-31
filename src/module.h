#pragma once
#include <functional>
#include <string>
#include <vector>

namespace sbl {
// A URL can be requested with different import attributes. Keep the type
// separate from the address used for network requests and import.meta.url.
enum class ModuleType : unsigned char { JavaScript, Json };
struct ModuleKey {
    std::string url;
    ModuleType type = ModuleType::JavaScript;
    bool operator==(const ModuleKey&) const = default;
    struct Hash {
        std::size_t operator()(const ModuleKey& key) const noexcept {
            return std::hash<std::string>{}(key.url) ^ static_cast<std::size_t>(key.type);
        }
    };
};
using ModuleImports = std::vector<ModuleKey>;
}
