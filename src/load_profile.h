#pragma once

#include <cstdint>

// Opt-in diagnostics for a single foreground navigation. Only fixed event names,
// counters and timings go to disk. Never pass URLs, page contents or user data.
namespace sbl::load_profile {
#ifdef SBL_TRACE_LOAD
std::int64_t time_us() noexcept;
void mark(const char* event, std::uint64_t bytes = 0, std::int64_t start = 0) noexcept;
struct Span {
    const char* name;
    std::int64_t start;
    std::uint64_t bytes = 0;
    explicit Span(const char* event) noexcept : name(event), start(time_us()) {}
    void size(std::uint64_t n) noexcept { bytes = n; }
    ~Span() { mark(name, bytes, start); }
};
#else
inline void mark(const char*, std::uint64_t = 0) noexcept {}
struct Span {
    explicit Span(const char*) noexcept {}
    void size(std::uint64_t) noexcept {}
};
#endif
}
