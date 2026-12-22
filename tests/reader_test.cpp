#include "reader.h"
#include "check.h"
#include <vector>

int main() {
    HDC dc = CreateCompatibleDC(nullptr);
    BITMAPINFO info{};
    info.bmiHeader = {sizeof(BITMAPINFOHEADER), 3840, -2160, 1, 32, BI_RGB};
    void* data{};
    HBITMAP target = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &data, nullptr, 0);
    CHECK(dc && target && data);
    auto old = SelectObject(dc, target);
    std::string html = "<h1>Chapter one</h1><a href='next.html'>Read next</a>";
    for (int i = 0; i < 140; ++i) html += "<p>The quick brown fox jumps over the lazy dog. A line in a long document makes scrolling testable.</p>";
    const auto before = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
    for (int i = 0; i < 3; ++i) {
        sbl::Reader r;
        r.resize(3840, 2160);
        CHECK(r.load(html, i == 1, 19));
        CHECK(r.height() > 2160);
        r.paint(dc, {0, 0, 3840, 2160});
        GdiFlush();
        auto pixels = static_cast<unsigned long*>(data);
        auto paper = pixels[0] & 0xffffff;
        CHECK(paper == (i == 1 ? 0x182327UL : 0xfaf9f5UL));
        for (int y : {0, 500, 1000, 1500, 2100}) {
            int ink = 0;
            for (int j = 3840*y; j < 3840*(y+60); ++j) ink += ((pixels[j]&0xffffff) != paper);
            CHECK(ink > 15);
        }
        CHECK(r.peak_pixels_bytes() > 0 && r.peak_pixels_bytes() <= 1048576);
        std::printf("3840x2160: %zu bytes peak reader raster, document %d px\n", r.peak_pixels_bytes(), r.height());
        int tall = r.height();
        r.scroll_to(100000000);
        CHECK(r.scroll() == tall-2160);
        PatBlt(dc, 0, 0, 3840, 2160, BLACKNESS);
        r.paint(dc, {5, 30, 3835, 150});
        GdiFlush();
        CHECK((pixels[0] & 0xffffff) == 0 && (pixels[3840*31+6] & 0xffffff) == paper);
        int scrolledInk = 0;
        for (int y = 30; y < 150; ++y)
            for (int x = 5; x < 3835; ++x) scrolledInk += (pixels[y*3840+x] & 0xffffff) != paper;
        CHECK(scrolledInk > 100);
        r.resize(300, 250);
        CHECK(r.height() > tall);
        r.scroll_to(-100);
        CHECK(r.scroll() == 0);
        r.focus_next(false);
        r.activate();
        CHECK(r.take_link() == "next.html" && r.take_link().empty());
        r.select_all();
        CHECK(r.selection().find("Chapter one") != std::string::npos);
        r.paint(dc, {10, 15, 225, 200});
    }
    CHECK(GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS) <= before + 3);
    SelectObject(dc, old);
    DeleteObject(target);
    DeleteDC(dc);
}
