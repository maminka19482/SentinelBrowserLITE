#include "loader.h"
#include "load_profile.h"
#include "article.h"
#include "image.h"
#include "mp4.h"
#include "script.h"
#include "text_encoding.h"
#include <algorithm>
#include <cmath>
#include <objbase.h>

namespace sbl {
namespace {
std::filesystem::path domain_list() {
    std::wstring path(32768, L'\0');
    path.resize(GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size())));
    return std::filesystem::path(path).parent_path() / L"hagezi-light.txt";
}

std::size_t limit(Kind kind) {
    switch (kind) {
    case Kind::Page: return document_limit;
    case Kind::Image: return 4 * 1024 * 1024;
    case Kind::Video: return video_limit;
    case Kind::Module: case Kind::DynamicModule: return module_limit;
    case Kind::Code: case Kind::DynamicCode: return script_source_limit;
    case Kind::Style: case Kind::ImportedStyle: return 1024 * 1024;
    case Kind::Frame: return 512 * 1024;
    default: return 1024 * 1024;
    }
}

std::wstring media_type(const Reply& r) {
    auto type = r.type.substr(0, r.type.find(L';'));
    type.erase(0,type.find_first_not_of(L" \t"));
    type.erase(type.find_last_not_of(L" \t") + 1);
    for (auto& ch : type) if (ch >= L'A' && ch <= L'Z') ch += L'a'-L'A';
    return type;
}

bool json_mime(std::wstring_view type) {
    if (type == L"application/json" || type == L"text/json") return true;
    const auto slash = type.find(L'/');
    if (!type.ends_with(L"+json") || slash == type.npos || !slash) return false;
    const auto token = [](wchar_t c) {
        return (c >= L'a' && c <= L'z') || (c >= L'0' && c <= L'9') ||
               std::wstring_view(L"!#$%&'*+-.^_`|~").find(c) != std::wstring_view::npos;
    };
    return std::ranges::all_of(type.substr(0,slash),token) && std::ranges::all_of(type.substr(slash+1),token);
}

std::string plain_text(std::string_view body) {
    std::string html = "<pre style='white-space:pre-wrap'>";
    for (char ch : body) {
        if (ch == '&') html += "&amp;";
        else if (ch == '<') html += "&lt;";
        else html += ch;
        if (html.size() > document_limit) return {};
    }
    return html + "</pre>";
}
}

Loader::Loader(HWND window, const std::filesystem::path& profile)
    : window_(window), data_(std::make_shared<SiteData>(profile)), sites_(domain_list(), profile) {
    try {
        workers_.reserve(4);
        for (int i=0; i<4; ++i) workers_.emplace_back([this](std::stop_token stop) { worker(stop); });
    } catch (...) { stop(); throw; }
}

Loader::~Loader() { stop(); }

void Loader::stop() {
    {
        std::lock_guard lock(mutex_);
        stopping_ = true;
        jobs_.clear();
    }
    for (auto& thread : workers_) thread.request_stop();
    wake_.notify_all();
    for (auto& thread : workers_) thread.join();
}

bool Loader::enabled(std::string_view site) {
    std::lock_guard lock(policy_);
    return sites_.enabled(site);
}

bool Loader::toggle(std::string_view site) {
    std::lock_guard lock(policy_);
    return sites_.toggle(site);
}

bool Loader::submit(Job&& job) {
    std::lock_guard lock(mutex_);
    if (stopping_) return false;
    if (job.kind == Kind::Page || jobs_.size() >= 64)
        std::erase_if(jobs_, [](const Job& j) { return j.load->stop.stop_requested(); });
    if (jobs_.size() >= 128) return false;
    if (job.kind == Kind::Page) jobs_.push_front(std::move(job));
    else jobs_.push_back(std::move(job));
    wake_.notify_one();
    return true;
}

bool Loader::take(Result& result) {
    std::lock_guard lock(mutex_);
    if (ready_.empty()) return false;
    result = std::move(ready_.front());
    ready_.pop_front();
    wake_.notify_one();
    return true;
}

void Loader::worker(std::stop_token shutdown) {
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    for (;;) {
        Result result{};
        {
            std::unique_lock lock(mutex_);
            wake_.wait(lock, [&] { return stopping_ || (!jobs_.empty() && ready_.size() < 4); });
            if (stopping_) break;
            result.job = std::move(jobs_.front());
            jobs_.pop_front();
        }
        auto stop = result.job.load->stop;
        std::stop_callback cancel(shutdown, [&stop] { stop.request_stop(); });
        if (stop.stop_requested()) continue;
        try { execute(result); }
        catch (...) {
            result.reply = {};
            result.reply.error = L"The page needs more memory than is available.";
        }
        std::lock_guard lock(mutex_);
        if (stopping_ || stop.stop_requested()) continue;
        ready_.push_back(std::move(result));
        // The queue owns the payload even if the window exits before handling the message.
        PostMessageW(window_, LoadReady, 0, 0);
    }
    if (SUCCEEDED(com)) CoUninitialize();
}

void Loader::execute(Result& result) {
    auto& job = result.job;
    auto& load = *job.load;
    auto& reply = result.reply;
    const bool module = job.kind == Kind::Module || job.kind == Kind::DynamicModule;
    const bool classic = job.kind == Kind::Code || job.kind == Kind::DynamicCode;
    const auto discover = [&] {
        // Only one temporary QuickJS heap per page, released before the UI evaluates the graph.
        std::lock_guard lock(load.compiling);
        const load_profile::Span duration("discover_imports");
        result.imports = module_imports(reply.body, job.origin, reply.url, load.stop.get_token(),load.import_map.get());
    };
    if (job.kind == Kind::InlineModule || job.kind == Kind::DynamicInlineModule) {
        reply.url = job.url;
        reply.body = std::move(job.inline_module);
        discover();
        return;
    }
    const auto site = SiteFilter::host(job.origin);
    const auto permit = [&](std::wstring_view url) {
        if (job.kind == Kind::Page) return true;
        if (job.origin.starts_with(L"https://") && !url.starts_with(L"https://")) return false;
        if ((job.kind == Kind::Image || job.kind == Kind::Style || job.kind == Kind::ImportedStyle) &&
            !same_web_origin(job.origin, url)) result.cross_origin = true;
        if (job.kind == Kind::Fetch && !same_web_origin(job.origin, url)) return false;
        std::lock_guard lock(policy_);
        return !sites_.blocks(site, url);
    };
    if (job.url.empty() || !load.remaining) {
        load_profile::mark(job.url.empty() ? "request_invalid" : "transfer_exhausted");
        return;
    }
    if (job.kind == Kind::Video) {
        // Closing the player cancels this transfer without stopping the page's other resources.
        std::stop_source combined;
        auto stop = [&] { combined.request_stop(); };
        std::stop_callback page_stop(load.stop.get_token(),stop);
        std::stop_callback clip_stop(job.cancel,stop);
        reply = request(job.url,video_limit,combined.get_token(),permit,{},&load.remaining,false,
                        {data_.get(),job.origin,false});
        const auto type=media_type(reply);
        if (combined.stop_requested() || reply.status!=200 ||
            (!type.empty() && type!=L"video/mp4" && type!=L"application/octet-stream") || !playable_mp4(reply.body))
            std::string{}.swap(reply.body);
        return;
    }
    {
        load_profile::Span duration(job.kind == Kind::Page ? "fetch_page" : module ?
            "fetch_module" : job.kind == Kind::Image ? "fetch_image" : classic ? "fetch_script" :
            job.kind == Kind::Fetch ? "fetch_api" : job.kind == Kind::Frame ? "fetch_frame" : "fetch_style");
        auto download = [&](std::stop_token token) {
            return request(job.url, limit(job.kind), token, permit, job.post, &load.remaining, job.head_only,
                           {data_.get(), job.origin, job.kind == Kind::Page},
                           job.kind == Kind::Fetch ? &job.fetch : nullptr,
                           job.kind == Kind::Fetch ? &result.metadata : nullptr, module ? &job.cors : nullptr);
        };
        if (job.cancel.stop_possible()) {
            std::stop_source combined;
            auto stop = [&] { combined.request_stop(); };
            std::stop_callback page_stop(load.stop.get_token(),stop);
            std::stop_callback request_stop(job.cancel,stop);
            if (!combined.stop_requested()) reply = download(combined.get_token());
        } else reply = download(load.stop.get_token());
        duration.size(reply.body.size());
    }
    if (reply.status == 0 || reply.status >= 400)
        load_profile::mark(reply.blocked ? "request_blocked" : !reply.status ? "request_failed" : "http_error");
    if (load.stop.stop_requested() || reply.status == 0) return;
    if (job.kind == Kind::Fetch) return;
    const auto type = media_type(reply);
    if (job.kind == Kind::Page) {
        const auto end = std::chrono::steady_clock::now();
        const bool plain = type == L"text/plain" || type == L"application/json";
        if (!plain && !type.empty() && type != L"text/html" && type != L"application/xhtml+xml") {
            reply.error = L"This file type cannot be displayed as a web page.";
            return;
        }
        if (!decode_response_text(reply.body,reply.type,document_limit,!plain)) {
            reply.error = L"The decoded page exceeds the browser's size limit.";
            return;
        }
        if (plain) reply.body = plain_text(reply.body);
        const load_profile::Span duration("parse_page");
        result.document = parse_document(reply.body,load.stop.get_token());
        result.document.navigation_start = load.started;
        result.document.response_start = reply.headers_received;
        result.document.response_end = end;
        if (result.document.markup.empty()) reply.error = L"The page is empty or exceeds the document limits.";
        else load.import_map = read_import_maps(result.document,reply.url,load.stop.get_token());
    } else if (reply.status < 200 || reply.status >= 300) {
        reply.body.clear();
    } else if (module && job.module_type == ModuleType::Json) {
        // JSON is a leaf. Avoid spinning up a compiler heap or parsing it
        // twice. Only a successful, explicitly typed response can reach JS.
        if (json_mime(type)) result.imports.emplace();
        else std::string{}.swap(reply.body);
        return;
    } else if (classic || module) {
        if ((module || !type.empty()) && type != L"application/javascript" && type != L"text/javascript" &&
            type != L"application/ecmascript" && type != L"text/ecmascript" && type != L"application/x-javascript")
            reply.body.clear();
        else if (module) discover();
        else result.script_accepted = true;
        return;
    } else if (job.kind == Kind::Style || job.kind == Kind::ImportedStyle) {
        if (!type.empty() && type != L"text/css") reply.body.clear();
        return;
    } else if (job.kind == Kind::Image) {
        // Reserve decoded pixels before another worker starts decoding this page's next image.
        std::lock_guard lock(load.decoding);
        load_profile::Span duration("decode_image");
        const auto remaining = image_budget - load.pixels;
        const auto edge = std::min(1024u, static_cast<unsigned>(std::sqrt(remaining / 4.0)));
        if (!load.stop.stop_requested() && edge) {
            result.image = decode_image({reinterpret_cast<const unsigned char*>(reply.body.data()), reply.body.size()}, edge, remaining);
            result.image.cross_origin = result.cross_origin || !same_web_origin(job.origin, reply.url);
            load.pixels += result.image.pixels.size();
            duration.size(result.image.pixels.size());
        }
    } else if (job.kind == Kind::Frame && type == L"text/html" && same_web_origin(job.origin, reply.url)) {
        if (decode_response_text(reply.body,reply.type,limit(job.kind))) result.document.markup = article(reply.body);
    }
    std::string{}.swap(reply.body);
}
}
