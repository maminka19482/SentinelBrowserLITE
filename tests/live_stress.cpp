#include "document.h"
#include "image.h"
#include "reader.h"
#include "script.h"
#include "check.h"
#include <psapi.h>
#include <objbase.h>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

// Sample after teardown. The caller's destination DIB is excluded from browser pixel storage.
namespace
{
constexpr int kSoftW = 800, kSoftH = 400;                     // repeated lifecycle viewport
constexpr int kBigW = 3840, kBigH = 2160;                     // separate 4K paint viewport
constexpr std::size_t kStripCap = 1048576;                    // Reader's 1 MiB strip ceiling
constexpr long long kPrivateTol = 8LL << 20, kGdiTol = 3, kUserTol = 3, kHandleTol = 24;
constexpr int kWarm = 5, kRounds = 120;
constexpr ULONG kWhite = 0xffffffUL, kGreen = 0x307d00UL;     // live page paper, styled bar

struct Dib {
    HDC dc = nullptr; HBITMAP bmp = nullptr; HGDIOBJ old = nullptr;
    unsigned long* bits = nullptr; int w = 0, h = 0;
    Dib(int width, int height) : w(width), h(height) {
        dc = CreateCompatibleDC(nullptr);
        BITMAPINFO info{};
        info.bmiHeader = {sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB};
        void* data = nullptr;
        bmp = dc ? CreateDIBSection(dc, &info, DIB_RGB_COLORS, &data, nullptr, 0) : nullptr;
        CHECK(bmp && data);
        old = SelectObject(dc, bmp); bits = static_cast<unsigned long*>(data);
    }
    ~Dib() { if (dc) { if (old) SelectObject(dc, old); if (bmp) DeleteObject(bmp); DeleteDC(dc); } }
    Dib(const Dib&) = delete; Dib& operator=(const Dib&) = delete;
    ULONG at(int x, int y) const { return bits[static_cast<std::size_t>(y) * w + x] & kWhite; }
    void paint(sbl::Reader& view, int width, int height) {
        PatBlt(dc, 0, 0, width, height, BLACKNESS);
        view.paint(dc, {0, 0, width, height});
        GdiFlush();
    }
};

struct Counts { long long gdi = 0, user = 0, handles = 0, bytes = 0; };
Counts counts() {
    const HANDLE p = GetCurrentProcess(); PROCESS_MEMORY_COUNTERS_EX pmc{}; DWORD handles = 0;
    CHECK(GetProcessHandleCount(p, &handles) &&
          GetProcessMemoryInfo(p, reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof pmc));
    return {GetGuiResources(p, GR_GDIOBJECTS), GetGuiResources(p, GR_USEROBJECTS), handles,
            static_cast<long long>(pmc.PrivateUsage)};
}
void judge(const char* tag, const Counts& base) {
    const Counts now = counts();
    const long long db = now.bytes - base.bytes, dg = now.gdi - base.gdi, du = now.user - base.user,
                    dh = now.handles - base.handles;
    std::printf("%-7s private %+lld KiB  gdi %+lld  user %+lld  handles %+lld\n", tag, db / 1024, dg, du, dh);
    CHECK(db <= kPrivateTol && dg <= kGdiTol && du <= kUserTol && dh <= kHandleTol);
}

void put32(std::vector<unsigned char>& v, std::size_t at, std::uint32_t x) {
    for (int i = 0; i < 4; ++i) v[at + i] = static_cast<unsigned char>(x >> (8 * i));
}
// A 24bpp bottom-up BI_RGB BMP, the uncompressed shape image_test decodes.
std::vector<unsigned char> bmp(unsigned w, unsigned h) {
    const std::size_t row = ((std::size_t{w} * 3 + 3) / 4) * 4, pixels = row * h;
    std::vector<unsigned char> v(54 + pixels, 0);
    v[0] = 'B'; v[1] = 'M';
    put32(v, 2, static_cast<std::uint32_t>(v.size()));
    put32(v, 10, 54); put32(v, 14, 40);
    put32(v, 18, w); put32(v, 22, h);
    v[26] = 1; v[28] = 24;
    put32(v, 34, static_cast<std::uint32_t>(pixels));
    for (std::size_t y = 0; y < h; ++y) {
        unsigned char* dst = v.data() + 54 + (h - 1 - y) * row;
        for (std::size_t x = 0; x < w; ++x) { dst[x * 3 + 1] = 0x7d; dst[x * 3 + 2] = 0x30; }
    }
    return v;
}

// Body margin 0, so the image starts at the top edge and the styled bar sits right below it.
const char* kHtml = R"(<html><head><title>Live Start</title></head><body style="margin:0;background:#ffffff">
<img src="pic.bmp" width="40" height="40" style="display:block"><div style="height:30px;width:200px;background-color:#123456"></div>
<button id="go">Go</button><p id="out">idle</p><script>
  document.getElementById('go').addEventListener('click', function () {
    document.getElementById('out').textContent = 'clicked';
    document.title = 'Live Clicked';
    fetch('/late');
  });
  setTimeout(function () { document.title = 'Ticked'; }, 0);
  setTimeout(function () { document.title = 'Later'; }, 3600000);
  fetch('/early').then(function (r) { return r.text(); }).then(function (t) {
    document.getElementById('out').textContent = t;
  });
</script></body></html>)";

void page(Dib& dib) {
    sbl::PageData data;
    sbl::Reader view;
    sbl::Script script;
    sbl::Document doc = sbl::parse_document(kHtml);
    CHECK(!doc.markup.empty() && doc.title == "Live Start" && !doc.nodes.empty() && doc.resources.size() == 2);
    CHECK(doc.resources.front().kind == sbl::Resource::Image && doc.resources.back().kind == sbl::Resource::Inline);
    auto& image = data.images[doc.resources.front().value];
    image = sbl::decode_image(bmp(40,40), 40, sbl::image_budget);
    data.pixel_bytes = image.pixels.size();
    CHECK(data.pixel_bytes == 6400);
    view.resize(kSoftW, kSoftH);
    sbl::ScriptUpdate up = script.start("https://live.test/", doc.title, doc.nodes, {doc.resources.back().value});
    CHECK(up.title == "Live Start" && up.fetches.size() == 1 && up.next_ms >= 0);
    CHECK(view.load_page(up.html, data, 16));
    dib.paint(view, kSoftW, kSoftH);
    CHECK(dib.at(20,20) == kGreen && dib.at(100,50) == 0x123456 && dib.at(300,50) == kWhite);
    CHECK(view.peak_pixels_bytes() > 0 && view.peak_pixels_bytes() <= kStripCap);
    auto ticked = script.tick();
    CHECK(ticked.title == "Ticked" && ticked.html.empty() && ticked.fetches.empty());
    auto early = script.response(up.fetches[0].id, 200, "Early");
    CHECK(early.title == "Ticked" && early.html.find("Early") != std::string::npos);
    CHECK(view.load_page(early.html, data, 16));
    CHECK(view.focus_next(false));
    view.activate();
    auto events = view.take_events();
    CHECK(events.size() == 1 && events[0].second == "click");
    auto click = script.event(events[0].first, events[0].second);
    CHECK(click.title == "Live Clicked" && click.fetches.size() == 1);
    CHECK(click.html.find("clicked") != std::string::npos);
    CHECK(view.load_page(click.html, data, 16));
    dib.paint(view, kSoftW, kSoftH);
    CHECK(dib.at(20,20) == kGreen && dib.at(100,50) == 0x123456);
    CHECK(click.next_ms > 0 && click.fetches[0].url == "/late"); // destroy with both callbacks pending
}
} // namespace

int main()
{
    CHECK(SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)));
    Dib dib(kBigW, kBigH);
    std::printf("live_stress: caller test DIB %zu bytes excluded from browser figures\n",
                static_cast<std::size_t>(kBigW) * kBigH * 4u);
    for (int i = 0; i < kWarm; ++i) page(dib);
    const Counts base = counts();
    for (int i = 1; i <= kRounds; ++i) {
        page(dib);
        if (i % 30 == 0) { char tag[16]; std::snprintf(tag, sizeof tag, "round %d", i); judge(tag, base); }
    }
    {
        sbl::PageData big;
        sbl::Raster one = sbl::decode_image(bmp(1000, 1000), 1000, 1000u * 1000u * 4u);
        sbl::Raster two = sbl::decode_image(bmp(1000, 1000), 1000, 1000u * 1000u * 4u);
        CHECK(one.width == 1000 && one.height == 1000 && two.width == 1000 && two.height == 1000);
        big.images["one.bmp"] = std::move(one);
        big.images["two.bmp"] = std::move(two);
        big.pixel_bytes = big.images["one.bmp"].pixels.size() + big.images["two.bmp"].pixels.size();
        CHECK(big.pixel_bytes == 8'000'000 && big.pixel_bytes <= sbl::image_budget);
        std::string html = R"(<body style="margin:0"><img src="one.bmp" width="1000" height="1000" style="display:block"><div style="height:160px;background-color:#123456"></div><img src="two.bmp" width="1000" height="1000" style="display:block"></body>)";
        sbl::Reader view;
        view.resize(kBigW, kBigH);
        CHECK(view.load_page(html, big, 16));
        dib.paint(view, kBigW, kBigH);
        CHECK(dib.at(500,500) == kGreen && dib.at(kBigW-10,1080) == 0x123456);
        CHECK(dib.at(500,2100) == kGreen && dib.at(kBigW-10,kBigH-10) == kWhite);
        CHECK(view.peak_pixels_bytes() > 0 && view.peak_pixels_bytes() <= kStripCap);
        const std::size_t strip = view.peak_pixels_bytes();
        const auto dib_bytes = static_cast<std::size_t>(kBigW) * kBigH * 4u;
        std::printf("4K paint: %zu retained raster bytes + %zu peak strip = %zu browser bytes "
                    "(retained cap %zu + strip cap %zu); caller test DIB %zu bytes excluded\n",
                    big.pixel_bytes, strip, big.pixel_bytes + strip, sbl::image_budget, kStripCap, dib_bytes);
        CHECK(big.pixel_bytes + strip <= sbl::image_budget + kStripCap);
        sbl::Reader printer;
        printer.resize(900, 1200);
        CHECK(printer.load_page(html, big, 16) && printer.print_sheet(dib.dc, 0, 900, 1200));
        const auto combined = big.pixel_bytes + strip + printer.peak_pixels_bytes();
        std::printf("Display and print: %zu pixel bytes, including %zu print strip bytes\n", combined, printer.peak_pixels_bytes());
        CHECK(printer.peak_pixels_bytes() > 0 && combined < 10'000'000);
    }
    CoUninitialize();
    std::printf("live_stress: pass\n");
}
