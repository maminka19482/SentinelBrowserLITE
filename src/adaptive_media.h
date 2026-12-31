#pragma once
#include "page_data.h"
#include <memory>
#include <string_view>
#include <vector>

namespace sbl {
// One active media pipeline per live page. The page's JS player chooses the
// representation and supplies bytes. The decoder has no network access.
class AdaptiveMedia {
    struct Impl;
    std::unique_ptr<Impl> impl_;
public:
    enum class Change { Idle, Updating, Completed, Failed, Aborted };
    struct State {
        bool open, ended, error, paused, seeking, finished;
        int ready;
        unsigned width, height, frames;
        double time, duration;
    };
    static constexpr unsigned tracks = 2;
    static constexpr size_t append_limit = 4 << 20;
    AdaptiveMedia();
    ~AdaptiveMedia();
    AdaptiveMedia(const AdaptiveMedia&) = delete;
    AdaptiveMedia& operator=(const AdaptiveMedia&) = delete;
    bool attach();
    bool add(unsigned index, std::string_view mime);
    bool drop(unsigned index);
    bool append(unsigned index, std::string_view bytes);
    bool remove(unsigned index, double start, double end);
    bool abort(unsigned index);
    Change change(unsigned index);
    std::vector<double> ranges(unsigned index) const;
    bool set(unsigned index, std::string_view name, double value);
    bool end(unsigned error);
    State state() const;
    bool sample();
    const std::shared_ptr<Raster>& frame() const;
};
}
