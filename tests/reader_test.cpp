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
    // Focus order: two links step forward, stop at the boundary, and reverse leaves the reader.
    {
        sbl::Reader r;
        r.resize(600, 400);
        CHECK(r.load("<p>Intro paragraph.</p><a href='one.html'>One</a><p>Body.</p><a href='two.html'>Two</a>", false, 17));
        CHECK(r.focus_next(false));
        CHECK(r.focus_next(false));
        CHECK(!r.focus_next(false)); // stepping past the last link gives the focus back
        r.activate();
        CHECK(r.take_link().empty());
        CHECK(r.focus_next(false)); // a cleared focus restarts at the first link
        CHECK(!r.focus_next(true)); // before the first link the reader also gives the focus back
        r.activate();
        CHECK(r.take_link().empty());
        CHECK(r.focus_next(true)); // backwards from no focus lands on the last link
        r.activate();
        CHECK(r.take_link() == "two.html");
        CHECK(!r.focus_next(false)); // forward past the last link, again nothing to activate
        r.activate();
        CHECK(r.take_link().empty());
        CHECK(r.focus_next(false)); // restart on the first link, forwards only
        r.activate();
        CHECK(r.take_link() == "one.html");
    }

    // A document without links never takes the focus in either direction.
    {
        sbl::Reader r;
        r.resize(500, 300);
        CHECK(r.load("<h1>Quiet</h1><p>Nothing to focus here.</p>", false, 17));
        CHECK(!r.focus_next(false));
        CHECK(!r.focus_next(true));
        r.activate();
        CHECK(r.take_link().empty());
    }

    // Hover reports a repaint only when the document really changes state.
    {
        sbl::Reader r;
        r.resize(600, 400);
        std::string hover_html = "<a href='hover.html'>Hover</a>";
        for (int i = 0; i < 40; ++i) hover_html += "<p>A plain paragraph of readable text for the hover test.</p>";
        CHECK(r.load(hover_html, false, 17));
        CHECK(!r.mouse(WM_MOUSEMOVE, 60, 300)); // plain page text has no :hover rule: nothing to repaint
        CHECK(!r.mouse(WM_MOUSEMOVE, 60, 300)); // same spot: nothing to repaint
        CHECK(r.mouse(WM_MOUSEMOVE, 50, 30)); // entering the link repaints its :hover style
        CHECK(!r.mouse(WM_MOUSEMOVE, 50, 30));
        CHECK(r.mouse(WM_MOUSELEAVE, 0, 0)); // leaving the page drops the hover state
        CHECK(!r.mouse(WM_MOUSELEAVE, 0, 0));
    }

    CHECK(GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS) <= before + 3);
    SelectObject(dc, old);
    DeleteObject(target);
    DeleteDC(dc);
}
