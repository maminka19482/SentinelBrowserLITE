#pragma once
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace sbl {
std::wstring wide(std::string_view input);
std::string utf8(std::wstring_view input);
std::wstring destination(std::wstring_view text);
std::wstring resolve_link(std::wstring_view base, std::wstring_view link);
std::wstring form_query(std::wstring_view url, std::string_view encoded);

struct Entry { std::wstring url, title; };
class Library {
public:
    explicit Library(std::filesystem::path directory);
    const std::vector<Entry>& bookmarks() const { return bookmarks_; }
    const std::vector<Entry>& history() const { return history_; }
    bool bookmarked(std::wstring_view url) const;
    void toggle(const Entry& page);
    void visit(const Entry& page);
    void clear_history();
private:
    std::filesystem::path dir_;
    std::vector<Entry> bookmarks_, history_;
};
}
