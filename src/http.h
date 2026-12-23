#pragma once
#include <atomic>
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
};
using Permit = std::function<bool(std::wstring_view)>;
bool same_web_origin(std::wstring_view a, std::wstring_view b);
// Only HTTP(S). Check permission before every hop, including redirects.
Reply request(std::wstring url, std::size_t cap, std::stop_token cancel,
              const Permit& permit, std::optional<std::string_view> post = {}, std::atomic_size_t* remaining = nullptr,
              bool head_only = false);
}
