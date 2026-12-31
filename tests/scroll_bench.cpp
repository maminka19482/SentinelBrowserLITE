// Replay an HTML snapshot and its numbered stylesheets without executing
// scripts. Use a fresh process for each sample to isolate memory high water.
#include "snapshot.h"
#include "paint_damage.h"
#include <algorithm>
#include <array>
#include <cstdio>
#include <memory>
#include <string_view>

namespace {
using namespace snapshot;
constexpr RECT viewport{0, 0, width, height};

struct Surface {
    HDC dc = CreateCompatibleDC(nullptr);
    HBITMAP bitmap = nullptr;
    HGDIOBJ previous = nullptr;
    void* pixels = nullptr;
    HRGN damage = CreateRectRgn(0, 0, 0, 0);
    HRGN box = CreateRectRgn(0, 0, 0, 0);

    Surface() {
        BITMAPINFO info{};
        info.bmiHeader = {sizeof(BITMAPINFOHEADER), width, -height, 1, 32, BI_RGB};
        bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
        if (bitmap && dc) previous = SelectObject(dc, bitmap);
        if (!previous || !pixels || !damage || !box) throw std::runtime_error("Cannot allocate test surface");
    }
    ~Surface() {
        if (previous) SelectObject(dc, previous);
        DeleteObject(bitmap);
        DeleteObject(damage);
        DeleteObject(box);
        DeleteDC(dc);
    }
    void scroll(sbl::Reader& page, int destination) {
        auto update = page.scroll_viewport(destination);
        if (!update.dy) throw std::runtime_error("The replay needs at least 1550 pixels of page height");
        if (update.repaint_all) return page.paint(dc, viewport);
        const int dy = update.dy;
        if (!BitBlt(dc, 0, std::max(0,dy), width, height-std::abs(dy), dc, 0, std::max(0,-dy), SRCCOPY))
            throw std::runtime_error("Scroll copy failed");
        SetRectRgn(damage, 0, dy < 0 ? height+dy : 0, width, dy < 0 ? height : dy);
        for (const RECT& overlay : update.overlays) {
            RECT visible{};
            if (!IntersectRect(&visible, &overlay, &viewport)) continue;
            SetRectRgn(box, visible.left, visible.top, visible.right, visible.bottom);
            CombineRgn(damage, damage, box, RGN_OR);
        }
        RECT dirty{};
        sbl::PaintDamage bands;
        if (GetRgnBox(damage, &dirty) == COMPLEXREGION) bands.read(damage);
        SelectClipRgn(dc, damage);
        for (const auto& band : bands.regions(dirty)) page.paint(dc, band);
        SelectClipRgn(dc, nullptr);
    }
    void compare(const Surface& reference, int offset) const {
        const auto* a = static_cast<const std::uint32_t*>(pixels);
        const auto* b = static_cast<const std::uint32_t*>(reference.pixels);
        int count = 0, left = width, top = height, right = 0, bottom = 0;
        for (int i = 0; i < width * height; ++i) {
            if (!((a[i] ^ b[i]) & 0xffffff)) continue;
            ++count;
            left = std::min(left, i%width);
            top = std::min(top, i/width);
            right = std::max(right, i%width);
            bottom = std::max(bottom, i/width);
        }
        if (count) {
            std::fprintf(stderr, "At offset %d, %d differing pixels in [%d,%d]-[%d,%d]\n",
                         offset, count, left, top, right, bottom);
            throw std::runtime_error("Incremental paint differs from full repaint");
        }
    }
};
}

int wmain(int argc, wchar_t** argv) try {
    const bool verify = argc == 3 && std::wstring_view(argv[2]) == L"--verify";
    if (argc != 2 && !verify) throw std::runtime_error("Usage: scroll_bench SNAPSHOT_DIRECTORY [--verify]");
    snapshot::Page input(argv[1]);
    sbl::Reader page;
    page.resize(width, height);
    const auto start = Clock::now();
    if (!page.load_page(input.doc.markup, input.data, 16)) throw std::runtime_error("Page load failed");
    const double layout = elapsed(start);
    const auto loaded = memory();
    Surface surface;
    const auto reference = verify ? std::make_unique<Surface>() : nullptr;
    page.paint(surface.dc, viewport);
    GdiFlush();
    std::array<double, 20> timings{};
    for (int frame = 0; frame < 20; ++frame) {
        const auto tick = Clock::now();
        const int destination = (frame < 10 ? frame+1 : 19-frame)*90;
        surface.scroll(page, destination);
        GdiFlush();
        timings[frame] = elapsed(tick);
        if (reference) {
            page.paint(reference->dc, viewport);
            GdiFlush();
            surface.compare(*reference, destination);
        }
    }
    const auto painted = memory();
    std::sort(timings.begin(), timings.end());
    // Deterministic RGB checksum for comparison on the same Windows host.
    std::uint64_t rgb = 14695981039346656037ULL;
    for (int y : {0, 90, 270, 800}) {
        page.scroll_to(y);
        page.paint(surface.dc, viewport);
        GdiFlush();
        auto* src = static_cast<const std::uint32_t*>(surface.pixels);
        for (int i = 0; i < width*height; ++i) rgb = (rgb ^ (src[i] & 0xffffff)) * 1099511628211ULL;
    }
    std::printf("layout_ms=%.2f load_ws_mb=%.2f load_private_mb=%.2f peak_ws_mb=%.2f "
                "scroll_p50_ms=%.2f scroll_p95_ms=%.2f height=%d missing_css=%d rgb=%016llx\n",
                layout, loaded.WorkingSetSize/1e6, loaded.PrivateUsage/1e6, painted.PeakWorkingSetSize/1e6,
                (timings[9]+timings[10])/2, timings[18], page.height(), input.missing_css, rgb);
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "%s\n", e.what());
    return 1;
}
