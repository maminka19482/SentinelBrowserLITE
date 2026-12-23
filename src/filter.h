#pragma once
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>
#include <cstdint>

namespace sbl {
class SiteFilter {
public:
    SiteFilter(const std::filesystem::path& list, const std::filesystem::path& profile);
    static std::string host(std::wstring_view url);
    bool enabled(std::string_view site) const;
    bool toggle(std::string_view site);
    bool blocks(std::string_view site, std::wstring_view resource) const;
    std::size_t size() const { return index_.size(); }
private:
    std::filesystem::path exceptions_;
    std::string data_;
    std::vector<std::uint32_t> index_;
    std::vector<std::string> allowed_;
};
}
