#pragma once
#include <filesystem>
#include <chrono>
#include <stop_token>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace sbl {
struct TabSession;
using StorageSession = std::shared_ptr<TabSession>;

// One store per profile, shared by the UI and network workers. A null session selects localStorage.
class SiteData {
public:
    explicit SiteData(const std::filesystem::path& profile = {});
    ~SiteData();
    StorageSession new_session();
    bool clear(std::wstring_view url);
    std::wstring cookies(std::wstring_view url, bool http, bool cross_site = false);
    void set_cookie(std::wstring_view url, std::wstring_view line, bool http);
    void set_cookies(std::wstring_view url, const std::vector<std::wstring>& lines, bool http,
                     std::stop_token stop, std::chrono::steady_clock::time_point deadline);

    std::vector<std::wstring> keys(const StorageSession& session, const std::wstring& origin);
    std::optional<std::wstring> get(const StorageSession& session, const std::wstring& origin, std::wstring_view key);
    // Missing key clears the area. Missing value removes just that key.
    bool update(const StorageSession& session, const std::wstring& origin, std::optional<std::wstring> key,
                std::optional<std::wstring> value);
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
