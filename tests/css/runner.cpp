#include "fixture.h"
#include "document.h"
#include <objbase.h>
#include <string_view>

bool CssPage::load(const std::string& html, std::source_location caller) {
    auto document = sbl::parse_document(html);
    if (document.markup.empty())
        std::fprintf(stderr, "%s:%u page conversion failed\n", caller.file_name(), caller.line());
    CHECK(!document.markup.empty());
    document.install_inline_images(data);
    if (html.find(" data-sbl=") == html.npos) return load_snapshot(document.markup);

    // Some native interaction and geometry checks use known node IDs. The
    // loader strips page-supplied IDs by design. Compare the initial viewport
    // without them before exercising the instrumented layout in the test.
    CssPage page;
    page.resize(width, height);
    CHECK(page.reader.load_page(document.markup, data, 16));
    load_snapshot(html);
    CHECK(page.reader.height() == reader.height());
    CHECK(page.reader.scroll() == reader.scroll());
    page.paint();
    paint();
    for (int y = 0; y < height; ++y) for (int x = 0; x < width; ++x) {
        const auto actual = page.pixel(x, y), expected = pixel(x, y);
        if (actual == expected) continue;
        std::fprintf(stderr, "%s:%u pixel (%d,%d) after page conversion %06lx, direct %06lx\n",
                     caller.file_name(), caller.line(), x, y, actual, expected);
        CHECK(actual == expected);
    }
    return true;
}

int main(int argc, char** argv) {
    CHECK(SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)));
    int count = 0;
    for (auto test = CssTest::first; test; test = test->next) {
        if (argc > 1 && std::string_view(argv[1]) != test->name) continue;
        std::printf("CSS: %s\n", test->name);
        test->run();
        ++count;
    }
    CoUninitialize();
    CHECK(count > 0);
    std::printf("Passed %d CSS cases\n", count);
}
