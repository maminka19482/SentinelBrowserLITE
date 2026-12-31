#pragma once
#include <atomic>
#include <chrono>
#include <functional>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>

namespace sbl {
struct Reply {
    std::wstring url, type, error;
    std::string body;
    unsigned status = 0;
    bool blocked = false;
    std::chrono::steady_clock::time_point headers_received{};
};
using Permit = std::function<bool(std::wstring_view)>;
class SiteData;
struct CookieContext {
    SiteData* data = nullptr;
    std::wstring_view initiator;
    bool navigation = false;
};
// Only script-initiated requests carry author headers. Keep the browser's
// navigation, cookie and authentication policy independent of this input.
struct FetchOptions {
    enum class Redirect { Follow, Error, Manual };
    bool omit_credentials = false;
    Redirect redirect = Redirect::Follow;
    std::string headers{};
};
struct FetchMetadata {
    std::string status_text{}, headers{};
    bool opaque_redirect = false;
};
// Module GETs use CORS, with no author-controlled headers or request body.
// Ordinary fetch/XHR keeps its separate, currently same-origin policy.
struct CorsOptions {
    bool include_credentials = false;
};
struct WebAddress {
    std::wstring origin, host, path;
    bool secure;
};
std::optional<WebAddress> web_address(std::wstring_view url);
bool same_web_origin(std::wstring_view a, std::wstring_view b);
// Only HTTP(S). Check permission before every hop, including redirects.
Reply request(std::wstring url, std::size_t cap, std::stop_token cancel,
              const Permit& permit, std::optional<std::string_view> post = {}, std::atomic_size_t* remaining = nullptr,
              bool head_only = false, CookieContext cookies = {}, const FetchOptions* fetch = nullptr,
              FetchMetadata* metadata = nullptr, const CorsOptions* cors = nullptr);
}
