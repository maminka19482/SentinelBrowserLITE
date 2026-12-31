#pragma once
#include "document.h"
#include "filter.h"
#include "http.h"
#include "import_map.h"
#include "module.h"
#include "site_data.h"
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
    const std::chrono::steady_clock::time_point started = std::chrono::steady_clock::now();
    std::mutex decoding, compiling;
    ImportMapPtr import_map;
    std::size_t pixels = 0;
    explicit Load(unsigned id) : tab(id) {}
};

enum class Kind { Page, Style, ImportedStyle, Code, DynamicCode, Module, InlineModule, DynamicModule,
                  DynamicInlineModule, Image, Frame, Fetch, Video };
struct Job {
    std::shared_ptr<Load> load;
    Kind kind;
    std::wstring url, origin;
    unsigned index = 0;
    std::optional<std::string> post;
    bool head_only = false;
    std::stop_token cancel{};
    std::string inline_module{};
    ModuleKey next_module{};
    ModuleType module_type = ModuleType::JavaScript;
    FetchOptions fetch{};
    CorsOptions cors{};
};
struct Result {
    Job job;
    Reply reply;
    Document document;
    Raster image;
    std::optional<ModuleImports> imports;
    bool cross_origin = false;
    bool script_accepted = false;
    FetchMetadata metadata;
};

class Loader {
public:
    Loader(HWND window, const std::filesystem::path& profile);
    ~Loader();
    bool submit(Job&& job);
    bool take(Result& result);
    bool toggle(std::string_view site);
    bool enabled(std::string_view site);
    bool clear_site_data(std::wstring_view url) { return data_->clear(url); }
    std::shared_ptr<SiteData> site_data() const { return data_; }
private:
    HWND window_;
    std::shared_ptr<SiteData> data_;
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
