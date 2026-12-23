#pragma once
#include "document.h"
#include "filter.h"
#include "http.h"
#include "page_data.h"
#include <windows.h>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>

namespace sbl {
inline constexpr UINT LoadReady = WM_APP + 2;

// A new token replaces the previous one on every navigation. Workers never own a tab or a window object.
struct Load {
    unsigned tab;
    std::stop_source stop;
    std::atomic_size_t remaining{12 * 1024 * 1024};
    std::mutex decoding;
    std::size_t pixels = 0;
    explicit Load(unsigned id) : tab(id) {}
};

enum class Kind { Page, Style, Code, Image, Frame, Fetch };
struct Job {
    std::shared_ptr<Load> load;
    Kind kind;
    std::wstring url, origin;
    unsigned index = 0;
    std::optional<std::string> post;
    bool head_only = false;
};
struct Result {
    Job job;
    Reply reply;
    Document document;
    Raster image;
};

class Loader {
public:
    Loader(HWND window, const std::filesystem::path& profile);
    ~Loader();
    bool submit(Job job);
    bool take(Result& result);
    bool toggle(std::string_view site);
    bool enabled(std::string_view site);
private:
    HWND window_;
    SiteFilter sites_;
    std::mutex mutex_, policy_;
    std::condition_variable wake_;
    bool stopping_ = false;
    std::deque<Job> jobs_;
    std::deque<Result> ready_;
    std::vector<std::jthread> workers_;
    void stop();
    void worker(std::stop_token shutdown);
    void execute(Result& result);
};
}
