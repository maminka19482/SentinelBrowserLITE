#pragma once
#include <windows.h>
#include <cstddef>
#include <memory>
#include <string>

namespace sbl {
class Reader {
public:
    Reader();
    ~Reader();
    Reader(const Reader&) = delete;
    Reader& operator=(const Reader&) = delete;
    bool load(const std::string& markup, bool dark, int font_px);
    void resize(int width, int height);
    void paint(HDC target, RECT dirty);
    int height() const;
    int scroll() const;
    void scroll_to(int y);
    void mouse(UINT message, int x, int y);
    void focus_next(bool reverse);
    void activate();
    std::string take_link();
    std::string selection() const;
    void select_all();
    std::size_t peak_pixels_bytes() const;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
