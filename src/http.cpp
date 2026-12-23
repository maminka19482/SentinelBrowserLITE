#include "http.h"
#include "navigation.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <limits>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <winhttp.h>

namespace sbl {
namespace {

// Native page fetches go through WinHTTP: HTTP(S) only, no cookies, no stored
// credentials, no automatic redirects and no relaxed certificate checks.
constexpr wchar_t agent[] = L"SentinelBrowserLITE/1.0 (Windows NT 10.0; Win64; x64)";
constexpr wchar_t accept[] = L"text/html,application/xhtml+xml,application/xml;q=0.9,*/*;q=0.8";
constexpr wchar_t message_stopped[] = L"The page load was stopped.";
constexpr wchar_t message_timeout[] = L"The site took too long to respond.";
constexpr wchar_t message_redirects[] = L"The site redirected too many times.";
constexpr wchar_t message_loop[] = L"The site is redirecting in a loop, so the page was not opened.";
constexpr wchar_t message_downgrade[] = L"The site tried to redirect to an insecure address, so it was not opened.";
constexpr wchar_t message_redirect[] = L"The site sent a redirect this browser cannot follow.";
constexpr wchar_t message_scheme[] = L"Only web addresses that begin with http:// or https:// can be opened.";
constexpr wchar_t message_address[] = L"Enter a valid web address.";
constexpr wchar_t message_form[] = L"This form is too large to send.";
constexpr wchar_t message_network[] = L"The browser could not start a network connection.";

constexpr std::size_t max_url_chars = 8192;
constexpr std::size_t max_location_bytes = 8192;
constexpr std::size_t max_type_bytes = 2048;
constexpr std::size_t max_type_chars = 256;
constexpr std::size_t read_chunk = 65536;
constexpr int max_redirects = 6;
constexpr int network_timeout_ms = 5000;
using Clock = std::chrono::steady_clock;
constexpr auto request_timeout = std::chrono::seconds(20);

bool is_space(wchar_t c) {
    return c == L' ' || c == L'\t' || c == L'\r' || c == L'\n' || c == L'\v' || c == L'\f';
}

bool has_control(std::wstring_view text) {
    for (const wchar_t c : text) {
        if (c < 0x20 || c == 0x7F) return true;
    }
    return false;
}

std::wstring trim(std::wstring_view text) {
    std::size_t first = 0;
    std::size_t last = text.size();
    while (first < last && is_space(text[first])) ++first;
    while (last > first && is_space(text[last - 1])) --last;
    return std::wstring(text.substr(first, last - first));
}

wchar_t lower(wchar_t c) {
    return (c >= L'A' && c <= L'Z') ? static_cast<wchar_t>(c - L'A' + L'a') : c;
}

std::wstring lower_ascii(std::wstring_view text) {
    std::wstring out(text);
    for (wchar_t& c : out) c = lower(c);
    return out;
}

bool equals_ci(std::wstring_view a, std::wstring_view b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (lower(a[i]) != lower(b[i])) return false;
    }
    return true;
}

// WinHTTP needs the punycode form; the URL shown to the user keeps the host as typed.
std::wstring idn_host(std::wstring_view host) {
    const std::wstring input(host);
    wchar_t buffer[256] = {};
    const int written = ::IdnToAscii(IDN_USE_STD3_ASCII_RULES, input.c_str(),
                                     static_cast<int>(input.size()), buffer, 256);
    if (written <= 0) return input;
    std::size_t length = 0;
    while (length < 256 && buffer[length] != L'\0') ++length;
    if (length == 0 || length >= 256) return input;
    return std::wstring(buffer, length);
}

bool target_byte(unsigned char c) {
    if (c <= 0x20 || c >= 0x7F) return false;
    switch (c) {
        case '"': case '<': case '>': case '\\': case '^': case '`':
        case '{': case '|': case '}':
            return false;
        default:
            return true;
    }
}

// Origin-form request target: fragment removed, unsafe or non-ASCII bytes escaped.
std::wstring escape_target(std::wstring_view tail) {
    const auto hash = tail.find(L'#');
    const std::wstring_view path = tail.substr(0, hash);
    const std::string bytes = utf8(path);
    constexpr wchar_t hex[] = L"0123456789ABCDEF";
    std::wstring out;
    out.reserve(bytes.size() + 1);
    for (const char raw : bytes) {
        const auto c = static_cast<unsigned char>(raw);
        if (target_byte(c)) {
            out.push_back(static_cast<wchar_t>(c));
        } else {
            out.push_back(L'%');
            out.push_back(hex[static_cast<unsigned>(c) >> 4]);
            out.push_back(hex[static_cast<unsigned>(c) & 0x0Fu]);
        }
    }
    if (out.empty() || out.front() != L'/') out.insert(out.begin(), L'/');
    return out;
}

struct Target {
    bool secure = false;
    unsigned port = 0;
    std::wstring connect_host; // punycode or IPv6 literal for WinHTTP
    std::wstring url;          // normalized, fragment-free
    std::wstring path;         // origin-form request target
    std::wstring fragment;     // includes '#' so an explicit empty fragment can clear an inherited one
};

enum class Address { valid, unsupported, invalid };

Address parse_target(std::wstring_view raw, Target& out) {
    const std::wstring text = trim(raw);
    if (text.empty() || text.size() > max_url_chars || has_control(text)) return Address::invalid;

    const auto scheme_end = text.find(L"://");
    if (scheme_end == std::wstring::npos) return Address::invalid;
    const std::wstring scheme = lower_ascii(std::wstring_view(text).substr(0, scheme_end));
    if (scheme != L"http" && scheme != L"https") return Address::unsupported;

    const std::wstring_view rest(text.data() + scheme_end + 3, text.size() - scheme_end - 3);
    const auto cut = rest.find_first_of(L"/?#");
    const std::wstring_view authority = rest.substr(0, cut);
    const std::wstring_view tail = cut == std::wstring_view::npos ? std::wstring_view{} : rest.substr(cut);
    if (authority.empty()) return Address::invalid;
    if (authority.find_first_of(L"@\\") != std::wstring_view::npos) return Address::invalid;

    bool ipv6 = false;
    bool has_port = false;
    std::wstring_view host;
    std::wstring_view port_text;
    if (authority.front() == L'[') {
        const auto close = authority.find(L']');
        if (close == std::wstring_view::npos) return Address::invalid;
        ipv6 = true;
        host = authority.substr(1, close - 1);
        const auto after = authority.substr(close + 1);
        if (!after.empty()) {
            if (after.front() != L':') return Address::invalid;
            has_port = true;
            port_text = after.substr(1);
        }
    } else {
        const auto colon = authority.find(L':');
        if (colon != std::wstring_view::npos) {
            if (authority.find(L':', colon + 1) != std::wstring_view::npos) return Address::invalid;
            has_port = true;
            host = authority.substr(0, colon);
            port_text = authority.substr(colon + 1);
        } else {
            host = authority;
        }
    }
    if (host.empty() || host.size() > 254) return Address::invalid;
    for (const wchar_t c : host) {
        if (c <= 0x20 || c == 0x7F || c == L'/' || c == L'?' || c == L'#' ||
            c == L'[' || c == L']' || c == L'\\') {
            return Address::invalid;
        }
    }

    unsigned port = scheme == L"https" ? 443u : 80u;
    if (has_port) {
        if (port_text.empty() || port_text.size() > 5) return Address::invalid;
        unsigned value = 0;
        for (const wchar_t c : port_text) {
            if (c < L'0' || c > L'9') return Address::invalid;
            value = value * 10 + static_cast<unsigned>(c - L'0');
        }
        if (!value || value > 65535) return Address::invalid;
        port = value;
    }

    std::wstring url = scheme;
    url += L"://";
    if (ipv6) {
        url += L'[';
        url.append(host.data(), host.size());
        url += L']';
    } else {
        url.append(host.data(), host.size());
    }
    if (has_port) {
        url += L':';
        url.append(port_text.data(), port_text.size());
    }
    std::wstring target = escape_target(tail);
    url += target;

    out = Target{};
    out.secure = scheme == L"https";
    out.port = port;
    out.connect_host = ipv6 ? std::wstring(host) : idn_host(host);
    out.url = std::move(url);
    out.path = std::move(target);
    if (const auto hash = tail.find(L'#'); hash != tail.npos) out.fragment = tail.substr(hash);
    if (out.url.size() + out.fragment.size() > max_url_chars) return Address::invalid;
    return Address::valid;
}

bool same_origin(const Target& a, const Target& b) {
    return a.secure == b.secure && a.port == b.port && equals_ci(a.connect_host, b.connect_host);
}

const wchar_t* describe(DWORD error) {
    switch (error) {
        case ERROR_WINHTTP_TIMEOUT:
            return message_timeout;
        case ERROR_WINHTTP_NAME_NOT_RESOLVED:
            return L"The site's address could not be found. Check it for spelling mistakes.";
        case ERROR_WINHTTP_CANNOT_CONNECT:
        case ERROR_WINHTTP_CONNECTION_ERROR:
            return L"The site could not be reached. Check your connection and try again.";
        case ERROR_WINHTTP_SECURE_FAILURE:
            return L"The site's security certificate could not be verified, so the page was not opened.";
        case ERROR_WINHTTP_CLIENT_AUTH_CERT_NEEDED:
            return L"The site needs a certificate this browser does not have.";
        case ERROR_WINHTTP_INVALID_SERVER_RESPONSE:
            return L"The site sent a response this browser could not read.";
        case ERROR_WINHTTP_OPERATION_CANCELLED:
            return message_stopped;
        case ERROR_WINHTTP_INVALID_URL:
        case ERROR_WINHTTP_UNRECOGNIZED_SCHEME:
            return message_scheme;
        case ERROR_WINHTTP_LOGIN_FAILURE:
            return L"The site needs a sign-in that this browser does not support.";
        default:
            return L"The page could not be loaded. Check the address and try again.";
    }
}

struct Session {
    HINTERNET handle = nullptr;
    Session() {
#if defined(WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY)
        const DWORD access = WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY;
#else
        const DWORD access = WINHTTP_ACCESS_TYPE_DEFAULT_PROXY;
#endif
        handle = ::WinHttpOpen(agent, access, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, WINHTTP_FLAG_ASYNC);
        if (handle) {
            ::WinHttpSetTimeouts(handle, network_timeout_ms, network_timeout_ms, network_timeout_ms,
                                 network_timeout_ms);
        }
    }
    ~Session() {
        if (handle) ::WinHttpCloseHandle(handle);
    }
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;
};

// One shared session keeps idle host connections available across requests.
HINTERNET shared_session() {
    static Session session;
    return session.handle;
}

struct Handle {
    HINTERNET value = nullptr;
    Handle() = default;
    explicit Handle(HINTERNET handle) : value(handle) {}
    ~Handle() {
        if (value) ::WinHttpCloseHandle(value);
    }
    Handle(Handle&& other) noexcept : value(std::exchange(other.value, nullptr)) {}
    Handle& operator=(Handle&& other) noexcept {
        if (this != &other) {
            if (value) ::WinHttpCloseHandle(value);
            value = std::exchange(other.value, nullptr);
        }
        return *this;
    }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    HINTERNET get() const { return value; }
    explicit operator bool() const { return value != nullptr; }
};

// Only the owning worker calls WinHTTP. A tab stop wakes its wait, so it can
// close a pending asynchronous operation without racing a second handle user.
class Transfer {
    Handle& request;
    std::stop_token stop;
    Clock::time_point deadline;
    std::mutex mutex;
    std::condition_variable_any ready;
    DWORD status = 0, count = 0, error = 0;
    bool attached = false, closed = false;

    static void CALLBACK notify(HINTERNET, DWORD_PTR context, DWORD event, void* info, DWORD length) noexcept {
        if (!context) return;
        auto& state = *reinterpret_cast<Transfer*>(context);
        std::lock_guard lock(state.mutex);
        switch (event) {
        case WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING: state.closed = true; break;
        case WINHTTP_CALLBACK_STATUS_REQUEST_ERROR:
            state.error = static_cast<WINHTTP_ASYNC_RESULT*>(info)->dwError; break;
        case WINHTTP_CALLBACK_STATUS_DATA_AVAILABLE: state.count = *static_cast<DWORD*>(info); break;
        case WINHTTP_CALLBACK_STATUS_READ_COMPLETE: state.count = length; break;
        case WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE:
        case WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE: break;
        default: return;
        }
        state.status = event;
        state.ready.notify_one();
    }

public:
    Transfer(Handle& handle, std::stop_token token, Clock::time_point until)
        : request(handle), stop(std::move(token)), deadline(until) {}

    DWORD_PTR context() const { return reinterpret_cast<DWORD_PTR>(this); }
    bool attach() {
        DWORD_PTR value = context();
        if (!WinHttpSetOption(request.get(), WINHTTP_OPTION_CONTEXT_VALUE, &value, sizeof(value))) return false;
        attached = WinHttpSetStatusCallback(request.get(), notify,
            WINHTTP_CALLBACK_FLAG_ALL_COMPLETIONS | WINHTTP_CALLBACK_FLAG_HANDLES, 0) != WINHTTP_INVALID_STATUS_CALLBACK;
        return attached;
    }

    ~Transfer() {
        if (!attached) return;
        // HANDLE_CLOSING is the last callback. Keep this context and the caller's
        // POST and read buffers alive through cancellation as well as success.
        WinHttpCloseHandle(std::exchange(request.value, nullptr));
        std::unique_lock lock(mutex);
        ready.wait(lock, [&] { return closed; });
    }

    DWORD finish(BOOL started, DWORD expected, DWORD* bytes = nullptr) {
        if (!started) return GetLastError();
        std::unique_lock lock(mutex);
        const bool complete = ready.wait_until(lock, stop, deadline, [&] { return status != 0; });
        if (stop.stop_requested()) return ERROR_WINHTTP_OPERATION_CANCELLED;
        if (!complete) return ERROR_WINHTTP_TIMEOUT;
        if (error) return error;
        if (std::exchange(status, 0) != expected) return ERROR_WINHTTP_INTERNAL_ERROR;
        if (bytes) *bytes = count;
        return ERROR_SUCCESS;
    }
};

// Header text is server supplied, so it is bounded and stripped of controls.
std::wstring query_header(HINTERNET request, DWORD name, std::size_t limit) {
    DWORD bytes = 0;
    ::SetLastError(ERROR_SUCCESS);
    if (::WinHttpQueryHeaders(request, name, WINHTTP_HEADER_NAME_BY_INDEX, WINHTTP_NO_OUTPUT_BUFFER,
                              &bytes, WINHTTP_NO_HEADER_INDEX)) {
        return {};
    }
    if (::GetLastError() != ERROR_INSUFFICIENT_BUFFER) return {};
    if (bytes == 0 || bytes > limit || bytes % sizeof(wchar_t) != 0) return {};
    std::wstring value(static_cast<std::size_t>(bytes) / sizeof(wchar_t), L'\0');
    if (!::WinHttpQueryHeaders(request, name, WINHTTP_HEADER_NAME_BY_INDEX, value.data(), &bytes,
                               WINHTTP_NO_HEADER_INDEX)) {
        return {};
    }
    const auto end = value.find(L'\0');
    if (end != std::wstring::npos) value.resize(end);
    return value;
}

std::wstring clean_type(std::wstring value) {
    for (wchar_t& c : value) {
        if (c < 0x20 || c == 0x7F) c = L' ';
    }
    std::size_t first = 0;
    std::size_t last = value.size();
    while (first < last && value[first] == L' ') ++first;
    while (last > first && value[last - 1] == L' ') --last;
    value = value.substr(first, last - first);
    if (value.size() > max_type_chars) value.resize(max_type_chars);
    return value;
}

Reply decline(std::wstring_view target, const wchar_t* message) {
    Reply reply;
    reply.url.assign(target.data(), target.size());
    reply.error = message;
    return reply;
}

Reply denied(std::wstring_view target) {
    Reply reply;
    reply.url.assign(target.data(), target.size());
    reply.blocked = true;
    return reply;
}

}  // namespace

bool same_web_origin(std::wstring_view a, std::wstring_view b) {
    Target first, second;
    return parse_target(a, first) == Address::valid && parse_target(b, second) == Address::valid &&
           same_origin(first, second);
}

Reply request(std::wstring url, std::size_t cap, std::stop_token cancel,
              const Permit& permit, std::optional<std::string_view> post, std::atomic_size_t* remaining, bool head_only) {
    Target current;
    switch (parse_target(url, current)) {
        case Address::unsupported:
            return decline(url, message_scheme);
        case Address::invalid:
            return decline(url, message_address);
        case Address::valid:
            break;
    }

    if (post && post->size() > static_cast<std::size_t>(std::numeric_limits<DWORD>::max())) {
        return decline(current.url, message_form);
    }
    bool send_body = post.has_value() && !head_only;
    int redirects = 0;
    const auto deadline = Clock::now() + request_timeout;

    for (;;) {
        if (cancel.stop_requested()) return decline(current.url, message_stopped);
        if (permit && !permit(current.url)) return denied(current.url);
        if (Clock::now() >= deadline) {
            return decline(current.url, message_timeout);
        }

        const HINTERNET session = shared_session();
        if (!session) return decline(current.url, message_network);

        Handle connection(::WinHttpConnect(session, current.connect_host.c_str(),
                                           static_cast<INTERNET_PORT>(current.port), 0));
        if (!connection) return decline(current.url, describe(::GetLastError()));

        const wchar_t* verb = head_only ? L"HEAD" : send_body ? L"POST" : L"GET";
        const DWORD flags = static_cast<DWORD>(current.secure ? WINHTTP_FLAG_SECURE : 0);
        Handle handle(::WinHttpOpenRequest(connection.get(), verb, current.path.c_str(), nullptr,
                                           WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags));
        if (!handle) return decline(current.url, describe(::GetLastError()));

        ::WinHttpSetTimeouts(handle.get(), network_timeout_ms, network_timeout_ms, network_timeout_ms,
                             network_timeout_ms);
        DWORD disabled = WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_REDIRECTS |
                         WINHTTP_DISABLE_AUTHENTICATION;
        if (!::WinHttpSetOption(handle.get(), WINHTTP_OPTION_DISABLE_FEATURE, &disabled, sizeof(disabled)))
            return decline(current.url, message_network);
        DWORD logon = WINHTTP_AUTOLOGON_SECURITY_LEVEL_HIGH;  // never use stored credentials
        if (!::WinHttpSetOption(handle.get(), WINHTTP_OPTION_AUTOLOGON_POLICY, &logon, sizeof(logon)))
            return decline(current.url, message_network);

        std::wstring headers;
        headers.append(L"Accept: ");
        headers.append(accept);
        headers.append(L"\r\n");
        DWORD encoding = WINHTTP_DECOMPRESSION_FLAG_ALL;
        if (::WinHttpSetOption(handle.get(), WINHTTP_OPTION_DECOMPRESSION, &encoding, sizeof(encoding))) {
            headers.append(L"Accept-Encoding: gzip, deflate\r\n");
        }
        if (send_body) headers.append(L"Content-Type: application/x-www-form-urlencoded\r\n");

        if (cancel.stop_requested()) return decline(current.url, message_stopped);
        std::string body;
        Transfer transfer(handle, cancel, deadline);
        if (!transfer.attach()) return decline(current.url, message_network);
        const DWORD length = send_body ? static_cast<DWORD>(post->size()) : 0;
        LPVOID data = length ? const_cast<char*>(post->data()) : WINHTTP_NO_REQUEST_DATA;
        if (const auto error = transfer.finish(WinHttpSendRequest(handle.get(), headers.c_str(),
                static_cast<DWORD>(headers.size()), data, length, length, transfer.context()),
                WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE)) return decline(current.url, describe(error));
        if (const auto error = transfer.finish(WinHttpReceiveResponse(handle.get(), nullptr),
                WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE)) return decline(current.url, describe(error));

        DWORD status = 0;
        DWORD status_size = static_cast<DWORD>(sizeof(status));
        if (!::WinHttpQueryHeaders(handle.get(),
                                   static_cast<DWORD>(WINHTTP_QUERY_STATUS_CODE) |
                                       static_cast<DWORD>(WINHTTP_QUERY_FLAG_NUMBER),
                                   WINHTTP_HEADER_NAME_BY_INDEX, &status, &status_size,
                                   WINHTTP_NO_HEADER_INDEX)) {
            return decline(current.url, describe(::GetLastError()));
        }

        if (status == 301 || status == 302 || status == 303 || status == 307 || status == 308) {
            const std::wstring location = query_header(handle.get(), static_cast<DWORD>(WINHTTP_QUERY_LOCATION),
                                                       max_location_bytes);
            if (!location.empty()) {
                if (redirects >= max_redirects) return decline(current.url, message_redirects);
                Target next;
                const std::wstring resolved = resolve_link(current.url, location);
                if (resolved.empty() || parse_target(resolved, next) != Address::valid) {
                    return decline(current.url, message_redirect);
                }
                if (current.secure && !next.secure) return decline(current.url, message_downgrade);
                if (next.fragment.empty()) next.fragment = std::move(current.fragment);
                if (next.url.size() + next.fragment.size() > max_url_chars) return decline(current.url, message_redirect);
                // Only a repeat of the same method and target is a loop; a 303 from a POST is not.
                const bool repeats = !send_body || status == 307 || status == 308;
                if (repeats && same_origin(current, next) && current.path == next.path) {
                    return decline(current.url, message_loop);
                }
                // A POST body is dropped on 301/302/303 and on any cross-origin 307/308 hop.
                if (status == 301 || status == 302 || status == 303) {
                    send_body = false;
                } else if (send_body && !same_origin(current, next)) {
                    send_body = false;
                }
                ++redirects;
                current = std::move(next);
                continue;
            }
        }

        std::wstring type = query_header(handle.get(), static_cast<DWORD>(WINHTTP_QUERY_CONTENT_TYPE),
                                         max_type_bytes);

        if (head_only) return {current.url + current.fragment, clean_type(std::move(type)), {}, {}, status};
        body.reserve(std::min<std::size_t>(cap, 8192));
        for (;;) {
            if (cancel.stop_requested()) return decline(current.url, message_stopped);
            if (Clock::now() >= deadline) {
                return decline(current.url, message_timeout);
            }
            DWORD available = 0;
            if (const auto error = transfer.finish(WinHttpQueryDataAvailable(handle.get(), nullptr),
                    WINHTTP_CALLBACK_STATUS_DATA_AVAILABLE, &available)) return decline(current.url, describe(error));
            if (available == 0) break;
            if (body.size() >= cap) return decline(current.url, L"This response exceeds the browser's size limit.");
            std::size_t want =
                std::min<std::size_t>({static_cast<std::size_t>(available), read_chunk, cap - body.size()});
            if (remaining) {
                auto left = remaining->load();
                do {
                    if (!left) return decline(current.url, L"This page exceeds the download limit.");
                    want = std::min(want, left);
                } while (!remaining->compare_exchange_weak(left, left - want));
            }
            const auto old_size = body.size();
            body.resize(old_size + want);
            DWORD received = 0;
            if (const auto error = transfer.finish(WinHttpReadData(handle.get(), body.data() + old_size,
                    static_cast<DWORD>(want), nullptr), WINHTTP_CALLBACK_STATUS_READ_COMPLETE, &received))
                return decline(current.url, describe(error));
            if (remaining && received < want) *remaining += want - received;
            body.resize(old_size + received);
            if (received == 0) break;
        }

        Reply reply;
        reply.url = current.url + current.fragment;
        reply.type = clean_type(std::move(type));
        reply.body = std::move(body);
        reply.status = static_cast<unsigned>(status);
        return reply;
    }
}

}  // namespace sbl
