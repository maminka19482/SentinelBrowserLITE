#include "loader.h"
#include "article.h"
#include "image.h"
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
    case Kind::Style: case Kind::Frame: return 512 * 1024;
    default: return 1024 * 1024;
    }
}

std::wstring media_type(const Reply& r) {
    auto type = r.type.substr(0, r.type.find_first_of(L"; "));
    for (auto& ch : type) if (ch >= L'A' && ch <= L'Z') ch += L'a'-L'A';
    return type;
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

Loader::Loader(HWND window, const std::filesystem::path& profile) : window_(window), sites_(domain_list(), profile) {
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

bool Loader::submit(Job job) {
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
    const auto site = SiteFilter::host(job.origin);
    const auto permit = [&](std::wstring_view url) {
        if (job.kind == Kind::Page) return true;
        if (job.origin.starts_with(L"https://") && !url.starts_with(L"https://")) return false;
        if (job.kind == Kind::Fetch && !same_web_origin(job.origin, url)) return false;
        std::lock_guard lock(policy_);
        return !sites_.blocks(site, url);
    };
    if (job.url.empty() || !load.remaining) return;
    auto& reply = result.reply;
    reply = request(job.url, limit(job.kind), load.stop.get_token(), permit, job.post, &load.remaining, job.head_only);
    if (load.stop.stop_requested() || reply.status == 0) return;
    if (job.kind == Kind::Fetch) return;
    const auto type = media_type(reply);
    if (job.kind == Kind::Page) {
        if (type == L"text/plain" || type == L"application/json") reply.body = plain_text(reply.body);
        else if (!type.empty() && type != L"text/html" && type != L"application/xhtml+xml") {
            reply.error = L"This file type cannot be displayed as a web page.";
            return;
        }
        result.document = parse_document(reply.body);
        if (result.document.markup.empty()) reply.error = L"The page is empty or exceeds the document limits.";
    } else if (reply.status < 200 || reply.status >= 300) {
        reply.body.clear();
    } else if (job.kind == Kind::Code) {
        if (!type.empty() && type != L"application/javascript" && type != L"text/javascript" &&
            type != L"application/ecmascript" && type != L"text/ecmascript" && type != L"application/x-javascript")
            reply.body.clear();
        return;
    } else if (job.kind == Kind::Style) {
        if (!type.empty() && type != L"text/css") reply.body.clear();
        return;
    } else if (job.kind == Kind::Image) {
        // Reserve decoded pixels before another worker starts decoding this page's next image.
        std::lock_guard lock(load.decoding);
        const auto remaining = image_budget - load.pixels;
        const auto edge = std::min(1024u, static_cast<unsigned>(std::sqrt(remaining / 4.0)));
        if (!load.stop.stop_requested() && edge) {
            result.image = decode_image({reinterpret_cast<const unsigned char*>(reply.body.data()), reply.body.size()}, edge, remaining);
            load.pixels += result.image.pixels.size();
        }
    } else if (job.kind == Kind::Frame && type == L"text/html" && same_web_origin(job.origin, reply.url)) {
        result.document.markup = article(reply.body);
    }
    std::string{}.swap(reply.body);
}
}
