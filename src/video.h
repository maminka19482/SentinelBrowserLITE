#pragma once
#include <windows.h>
#include <memory>
#include <stop_token>
#include <string_view>

namespace sbl {
class Video {
public:
    Video(HWND parent, bool muted, bool loop);
    ~Video();
    bool active() const;
    bool owns(HWND window) const;
    bool keyboard(const MSG& msg);
    void resize();
    void focus();
    std::stop_token token() const;
    void load(std::string_view bytes, bool blocked);
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
