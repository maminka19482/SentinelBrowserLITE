#pragma once
#include "../check.h"
#include "css_support.h"
#include "reader.h"
#include "script.h"
#include <source_location>

struct CssTest {
    const char* name;
    void (*run)();
    CssTest* next;
    static inline CssTest* first = nullptr;
    CssTest(const char* label, void (*test)()) : name(label), run(test), next(first) { first = this; }
};

#define CSS_TEST(id) static void test_##id(); \
    static CssTest register_##id(#id, test_##id); \
    static void test_##id()

class CssPage {
    HDC dc = CreateCompatibleDC(nullptr);
    HBITMAP bitmap = nullptr;
    HGDIOBJ old = nullptr;
    static constexpr int stride = 520;
    int width = stride, height = 340;
    const RGBQUAD* pixels = nullptr;
public:
    sbl::PageData data;
    sbl::Reader reader;

    CssPage() {
        CHECK(dc);
        BITMAPINFO info{};
        info.bmiHeader = {sizeof(BITMAPINFOHEADER), width, -height, 1, 32, BI_RGB};
        void* bits = nullptr;
        bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
        CHECK(bitmap && bits);
        pixels = static_cast<const RGBQUAD*>(bits);
        old = SelectObject(dc, bitmap);
        CHECK(old);
        reader.resize(width, height);
    }
    ~CssPage() {
        SelectObject(dc, old);
        DeleteObject(bitmap);
        DeleteDC(dc);
    }
    void resize(int w, int h) {
        CHECK(w > 0 && w <= 520 && h > 0 && h <= 340);
        width = w;
        height = h;
        reader.resize(w, h);
    }
    // Authored HTML must pass through the same conversion as an HTTP page.
    bool load(const std::string& html, std::source_location caller = std::source_location::current());
    // The loader and JS runtime already produced renderer markup. Parsing it
    // as a new page would strip live node IDs and replace decoded SVGs.
    bool load_snapshot(const std::string& html) {
        CHECK(reader.load_page(html, data, 16));
        return true;
    }
    void paint(RECT area) {
        reader.paint(dc, area);
        CHECK(GdiFlush());
    }
    void paint() { paint({0, 0, width, height}); }
    // Simulate ScrollWindowEx on the test DIB. Preserve the copied pixels so
    // comparing against a full paint detects both stale and missing overlays.
    sbl::Reader::ScrollUpdate scroll_and_paint(int top) {
        auto update = reader.scroll_viewport(top);
        if(update.repaint_all) paint();
        else if(int dy = update.dy) {
            CHECK(BitBlt(dc,0,dy,width,height,dc,0,0,SRCCOPY));
            reader.paint(dc,{0,dy > 0 ? 0 : height + dy,width,dy > 0 ? dy : height});
            for(const auto& box : update.overlays) reader.paint(dc,box);
            CHECK(GdiFlush());
        }
        return update;
    }
    COLORREF pixel(int x, int y) const {
        CHECK(x >= 0 && y >= 0 && x < width && y < height);
        const auto& p = pixels[y * stride + x];
        return RGB(p.rgbRed, p.rgbGreen, p.rgbBlue);
    }
};

inline sbl::ScriptUpdate css_script(const std::string& code) {
    sbl::Script script;
    auto update = script.start("https://example.org/", "",
        R"([[1,0,"html",{},""],[2,1,"head",{},""],[3,1,"body",{},""]])", {code});
    while (script.starting()) update = script.tick();
    CHECK(!update.interrupted);
    return update;
}
