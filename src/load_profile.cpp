#include "load_profile.h"
#include <windows.h>
#include <psapi.h>
#include <chrono>
#include <cstdio>
#include <mutex>

namespace sbl::load_profile {
using Clock = std::chrono::steady_clock;
std::int64_t time_us() noexcept {
    static const auto base = Clock::now();
    return std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - base).count() + 1;
}

namespace {
struct Trace {
    HANDLE file = INVALID_HANDLE_VALUE;
    std::mutex mutex;
    Trace() noexcept {
        wchar_t path[4096];
        const auto n = GetEnvironmentVariableW(L"SBL_LOAD_TRACE", path, 4096);
        if (!n || n >= 4096) return;
        file = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE) return;
        constexpr char header[] = "us,thread,event,durationUs,bytes,workingSet,privateBytes,peakWorkingSet,peakCommit\n";
        DWORD written;
        WriteFile(file, header, sizeof(header) - 1, &written, nullptr);
    }
    ~Trace() { if (file != INVALID_HANDLE_VALUE) CloseHandle(file); }
};
}

void mark(const char* event, std::uint64_t bytes, std::int64_t start) noexcept {
    static Trace trace;
    if (trace.file == INVALID_HANDLE_VALUE) return;
    std::lock_guard lock(trace.mutex);
    const auto now = time_us();
    PROCESS_MEMORY_COUNTERS_EX p{};
    p.cb = sizeof(p);
    if (!GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&p), sizeof(p))) return;
    char row[256];
    const int n = std::snprintf(row, sizeof(row), "%lld,%lu,%s,%lld,%llu,%zu,%zu,%zu,%zu\n",
        now, GetCurrentThreadId(), event, start ? now - start : 0, bytes,
        p.WorkingSetSize, p.PrivateUsage, p.PeakWorkingSetSize, p.PeakPagefileUsage);
    DWORD written;
    if (n > 0 && n < int(sizeof(row))) WriteFile(trace.file, row, DWORD(n), &written, nullptr);
}
}
