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
    {
        sbl::PageData assets;
        assets.images["red.png"]={1,1,1,1,{0,0,255,255}};
        sbl::Reader view;
        view.resize(1440,720);
        const std::string body = "<body style='margin:0;overflow-y:scroll'><main data-sbl='7' "
            "style='position:absolute;inset:0 auto auto 0;height:2300px;width:100%'></main>";
        CHECK(view.load_page("<!doctype html>" + body,assets,16));
        CHECK(view.height() == 2300 && view.allows_user_scroll());
        view.scroll_to(600);
        CHECK(view.scroll() == 600 && view.client_rect(7)[1] == -600);
        CHECK(view.load_page("<!doctype html><html style='overflow:auto'>" + body,assets,16));
        CHECK(view.height() < 2300 && view.allows_user_scroll());
        CHECK(view.load_page("<!doctype html><body style='overflow:hidden'><main style='height:2300px'></main>",assets,16));
        CHECK(!view.allows_user_scroll());
        view.scroll_to(400);
        CHECK(view.scroll() == 400);
        CHECK(view.load_page("<body style='margin:0'><div style='height:2300px;background:#abcdef'></div>"
            "<header style='position:fixed;top:0;left:0;width:100%;height:40px;background:#112233'></header>"
            "<div style='position:fixed;top:165px;left:5px;width:80px;height:65px;overflow:hidden'>"
            "<img src='red.png' style='display:block;width:100px;height:100px'></div>"
            "<footer style='position:fixed;bottom:0;left:0;width:100%;height:50px;"
            "background:linear-gradient(to bottom,#123456,#123456)'></footer></body>",assets,16));
        const auto check_viewport = [&] {
            CHECK(GetPixel(dc,400,15)==RGB(17,34,51));
            for(int row=40; row<670; ++row) CHECK(GetPixel(dc,400,row)==RGB(171,205,239));
            CHECK(GetPixel(dc,35,170)==RGB(255,0,0) && GetPixel(dc,35,220)==RGB(255,0,0));
            CHECK(GetPixel(dc,35,240)==RGB(171,205,239) && GetPixel(dc,95,220)==RGB(171,205,239));
            CHECK(GetPixel(dc,400,710)==RGB(18,52,86));
        };
        for(int scroll : {0,390}) {
            view.scroll_to(scroll);
            view.paint(dc,{0,0,1440,720});
            check_viewport();
            PatBlt(dc,10,115,480,600,BLACKNESS);
            view.paint(dc,{10,115,490,715});
            check_viewport();
        }
        CHECK(view.peak_pixels_bytes()<=1048576);
        sbl::Reader print;
        print.resize(1440,720);
        CHECK(print.load_page("<div style='height:1800px'></div><div style='position:fixed;top:0;left:0;"
                              "width:400px;height:45px;background:#009900'></div>",assets,16));
        CHECK(print.print_sheet(dc,720,1440,720));
        CHECK(GetPixel(dc,20,10)==RGB(0,153,0) && GetPixel(dc,20,100)==RGB(255,255,255));
        CHECK(print.peak_pixels_bytes()<=524288);
    }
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

    // Equal tabindex values keep source order even when an inline link splits into several boxes.
    {
        sbl::Reader r;
        r.resize(600, 400);
        CHECK(r.load("<a href='last.html'>Last</a>"
                     "<a href='one.html' tabindex='1'>One<span style='display:block'>continued</span>end</a>"
                     "<a href='two.html' tabindex='1'>Two</a><a href='three.html' tabindex='2'>Three</a>",
                     false, 17));
        for(const char* link : {"one.html", "two.html", "three.html", "last.html"})
        {
            CHECK(r.focus_next(false));
            r.activate();
            CHECK(r.take_link() == link);
        }
        CHECK(!r.focus_next(false));
    }

    // A late charset can require a second parse. UTF-8 with a BOM keeps its
    // original encoding even if metadata specifies an alternative.
    {
        sbl::Reader r;
        r.resize(600, 400);
        const std::string prefix = "<!doctype html><head><!--" + std::string(70000, 'a') + "-->";
        for (int i = 0; i < 3; ++i) {
            CHECK(r.load(prefix + "<meta charset=windows-1252></head><p>price \x80</p>", false, 17));
            r.select_all();
            CHECK(r.selection().find("price \xe2\x82\xac") != std::string::npos);
            CHECK(r.load("\xef\xbb\xbf<meta charset=windows-1252><p>price \xe2\x82\xac</p>", false, 17));
            r.select_all();
            CHECK(r.selection().find("price \xe2\x82\xac") != std::string::npos);
        }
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

    std::printf("GDI objects after teardown: %lu, before: %lu\n",GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS),before);
    CHECK(GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS) <= before + 3);
    SelectObject(dc, old);
    DeleteObject(target);
    DeleteDC(dc);
}
