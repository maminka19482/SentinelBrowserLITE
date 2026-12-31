#include "reader.h"
#include "page_names.h"
#include "css_support.h"
#include <litehtml/css_parser.h>
#include <litehtml/document.h>
#include <litehtml/html_tag.h>
#include <litehtml/style.h>
#include "check.h"
#include <psapi.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <string>
#include <string_view>
#include <atomic>
#include <new>
#include <malloc.h>

// Count live C++ allocations independently of the Windows heap's committed pages.
static std::atomic<long long> live_bytes{}, live_blocks{};
static thread_local int fail_after = -1;
static thread_local std::size_t largest_allocation = 0;
void* operator new(std::size_t n) {
    if (fail_after >= 0 && fail_after-- == 0) throw std::bad_alloc();
    largest_allocation = std::max(largest_allocation, n);
    auto* p = std::malloc(n ? n : 1);
    if (!p) throw std::bad_alloc();
    live_bytes += static_cast<long long>(_msize(p));
    ++live_blocks;
    return p;
}
void operator delete(void* p) noexcept {
    if (!p) return;
    live_bytes -= static_cast<long long>(_msize(p));
    --live_blocks;
    std::free(p);
}
void operator delete(void* p, std::size_t) noexcept { ::operator delete(p); }
void* operator new[](std::size_t n) { return ::operator new(n); }
void operator delete[](void* p) noexcept { ::operator delete(p); }
void operator delete[](void* p, std::size_t) noexcept { ::operator delete(p); }

namespace
{
constexpr int         kW = 640, kH = 360, kBatch = 42, kBatches = 12;
constexpr std::size_t kRasterCeiling = 1048576;
constexpr ULONG       kLightPaper = 0xfaf9f5UL, kDarkPaper = 0x182327UL;
// Compare identical loaded documents at the end of each batch. Windows can
// commit additional heap pages as its allocation strategy changes during warmup.
constexpr long long kGdiTol = 8, kUserTol = 4, kHandleTol = 16;
constexpr long long kPrivateTol = 8LL << 20, kSustainTol = 2LL << 20;

HDC            g_dc   = nullptr;
unsigned long* g_bits = nullptr;

struct Counts { long long gdi = 0, user = 0, handles = 0, bytes = 0, cpp = 0, blocks = 0; };

long long settled_private(std::array<long long, 3> samples)
{
    std::sort(samples.begin(), samples.end());
    return samples[1];
}

Counts counts()
{
    const HANDLE            process = GetCurrentProcess();
    PROCESS_MEMORY_COUNTERS pmc{}; DWORD handles = 0;
    CHECK(GetProcessHandleCount(process, &handles) &&
          GetProcessMemoryInfo(process, &pmc, static_cast<DWORD>(sizeof pmc)));
    return {GetGuiResources(process, GR_GDIOBJECTS), GetGuiResources(process, GR_USEROBJECTS),
            static_cast<long long>(handles), static_cast<long long>(pmc.PagefileUsage), live_bytes.load(), live_blocks.load()};
}

// Prints the state and its deltas against b; growth beyond the tolerances fails.
void judge(const char* tag, const Counts& m, const Counts& b, long long private_tol)
{
    const long long dg = m.gdi - b.gdi, du = m.user - b.user, dh = m.handles - b.handles, db = m.bytes - b.bytes;
    std::printf("Live C++ %lld bytes (%+lld), %lld blocks (%+lld)\n",m.cpp,m.cpp-b.cpp,m.blocks,m.blocks-b.blocks);
    std::printf("%-10s gdi %lld (%+lld)  user %lld (%+lld)  handles %lld (%+lld)  private %lld KiB (%+lld)\n", tag,
                m.gdi, dg, m.user, du, m.handles, dh, m.bytes / 1024, db / 1024);
    const auto reject = [](bool bad, const char* what, long long got, long long limit) {
        if(bad) { std::fprintf(stderr, "stress: %s is %+lld, tolerance %lld\n", what, got, limit); std::exit(1); } };
    reject(m.cpp > b.cpp, "live C++ bytes", m.cpp-b.cpp, 0);
    reject(m.blocks > b.blocks, "live C++ blocks", m.blocks-b.blocks, 0);
    reject(dg > kGdiTol, "GDI growth", dg, kGdiTol);
    reject(du > kUserTol, "USER growth", du, kUserTol);
    reject(dh > kHandleTol, "handle growth", dh, kHandleTol);
    reject(db > private_tol, "private growth", db, private_tol);
}

std::string document(bool images)
{
    std::string html = "<h1>Chapter one</h1><p><a href='next.html'>Read next</a></p>";
    for(int i = 0; i < 60; ++i) html += "<p>The quick brown fox jumps over the lazy dog, again, to make a long body "
                                       "worth scrolling and reflowing at several widths.</p>";
    html += "<ul><li>one</li><li>two</li></ul><blockquote>Quoted.</blockquote><pre>code</pre>";
    if(images) html += "<p><img src='http://example.invalid/x.png' width='40' height='40'>caption</p>"
                       "<div style='background-image:url(missing.png);height:30px'>block</div>";
    return html;
}

// One lifecycle: load, theme, paint + strip budget, scroll, reflow, selection, paint again.
void cycle(sbl::Reader& reader, const std::string& html, bool dark, int i)
{
    const ULONG paper = dark ? kDarkPaper : kLightPaper;
    CHECK(reader.load(html, dark, 14 + i % 3));
    reader.resize(i % 3 == 0 ? 600 : kW, kH);
    PatBlt(g_dc, 0, 0, kW, kH, BLACKNESS), reader.paint(g_dc, {0, 0, 320, 180}), GdiFlush();
    int ink = 0;
    for(int y = 0; y < 180; ++y)
        for(int x = 0; x < 320; ++x) ink += (g_bits[y * kW + x] & 0xffffffUL) != paper;
    CHECK((g_bits[0] & 0xffffffUL) == paper && (g_bits[180 * kW] & 0xffffffUL) == 0 && ink > 40);
    CHECK(reader.peak_pixels_bytes() > 0 && reader.peak_pixels_bytes() <= kRasterCeiling);
    const int tall = reader.height(); CHECK(tall > kH);
    reader.scroll_to(100000000);
    CHECK(reader.scroll() == tall - kH);
    PatBlt(g_dc, 0, 0, kW, kH, BLACKNESS);
    reader.paint(g_dc, {8, 20, 200, 120});
    GdiFlush();
    CHECK((g_bits[21*kW + 9] & 0xffffffUL) == paper);
    CHECK((g_bits[0] & 0xffffffUL) == 0);
    reader.resize(300, 250); // narrower reflow grows the document
    CHECK(reader.height() > tall);
    reader.scroll_to(-5);
    CHECK(reader.scroll() == 0);
    reader.mouse(WM_MOUSEMOVE, 30, 40), reader.mouse(WM_LBUTTONDOWN, 30, 40), reader.mouse(WM_LBUTTONUP, 240, 120);
    reader.focus_next(false), reader.activate();
    CHECK(reader.take_link() == "next.html" && reader.take_link().empty());
    reader.focus_next(true), reader.select_all();
    CHECK(reader.selection().find("Chapter one") != std::string::npos);
    reader.paint(g_dc, {4, 6, 140, 90}), GdiFlush();
}

void name_lifetime()
{
    using namespace litehtml;
    sbl::PageNames outer;
    sbl::PageNames::Scope scope(outer);
    const auto id = _id("outer-control");
    const auto& stable = _s(id);
    // Checking a JS style property must not allocate an ID for each unrecognized name.
    const std::string unknown = "not-a-property-on-a-style-declaration";
    const std::string known = "background-position";
    fail_after = 0;
    try {
        CHECK(!sbl::supports_property(unknown, nullptr));
        CHECK(sbl::supports_property(known, nullptr));
    } catch (const std::bad_alloc&) {
        CHECK(false && "property name lookup allocated");
    }
    fail_after = -1;
    // A single CSS.supports value needs the same parsing budget as a single
    // property. Including the name in a synthetic rule adds a second token list.
    const std::string value = "14px 50%";
    CHECK(sbl::supports_property(known, &value));
    fail_after = 1000;
    {
        sbl::PageNames isolated;
        sbl::PageNames::Scope nested(isolated);
        style declaration;
        declaration.add_property(_background_position_, value);
        CHECK(!declaration.empty());
    }
    const int budget = 1000 - fail_after;
    fail_after = 1000;
    CHECK(sbl::supports_property(known, &value));
    const int queried = 1000 - fail_after;
    fail_after = -1;
    std::printf("CSS value lookup: %d allocations, direct parse: %d\n", queried, budget);
    CHECK(queried <= budget);
    try {
        sbl::PageNames inner;
        sbl::PageNames::Scope nested(inner);
        CHECK(_id("inner-control") == id && _s(id) == "inner-control");
        throw 1;
    } catch (int) { }
    for (int i = 0; i < 2048; ++i) _id("row-name-" + std::to_string(i));
    CHECK(&stable == &_s(id) && stable == "outer-control");

    const std::string name = "first-long-document-name";
    for (int allocation = 0; allocation < 32; ++allocation) {
        sbl::PageNames table;
        sbl::PageNames::Scope active(table);
        fail_after = allocation;
        try {
            _id(name);
            fail_after = -1;
            CHECK(allocation > 0 && _s(_id(name)) == name);
            return;
        } catch (const std::bad_alloc&) {
            fail_after = -1;
        }
        const auto other = _id("other-name");
        const auto retry = _id(name);
        CHECK(other != retry && _s(other) == "other-name" && _s(retry) == name);
    }
    CHECK(false);
}

void element_attributes()
{
    using namespace litehtml;
    sbl::PageNames table;
    sbl::PageNames::Scope active(table);
    const std::string raw = "  Topic\tMain  Topic ";
    auto doc = std::make_shared<litehtml::document>(nullptr);
    auto a = std::make_shared<html_tag>(doc), b = std::make_shared<html_tag>(doc);
    a->set_attr("CLASS", raw.c_str());
    b->set_attr("class", raw.c_str());
    CHECK(a->get_attr("class") == raw && &a->classes() == &b->classes());
    CHECK(a->classes().size() == 3 && a->select(".Topic.Main") && !a->select(".topic"));
    CHECK(a->set_class("Topic", false) && a->set_class("Other", true));
    CHECK(a->select(".Main.Other") && !a->select(".Topic") && b->select(".Topic"));
    a->remove_attr("CLASS");
    CHECK(!a->get_attr("class") && a->classes().empty());
    a->set_attr("class", "");
    CHECK(a->select("[class]") && a->str_classes().empty());

    const std::string long_value(200, 'x');
    a->set_attr("title", long_value.c_str());
    const auto title = a->get_attr("title");
    for(const auto& marker : {std::string("000934"), std::string(), long_value, std::string("p12")})
    {
        a->set_attr("DATA-SBL", marker.c_str());
        CHECK(a->get_attr("data-sbl") == marker && a->select("[data-sbl]"));
    }
    a->remove_attr("data-sbl");
    CHECK(!a->get_attr("data-sbl"));
    for(int i = 0; i < 520; ++i)
    {
        const auto key = "test-" + std::to_string(i);
        a->set_attr(key.c_str(), "present");
        a->set_attr("class", key.c_str());
        CHECK(a->select("." + key));
    }
    a->set_attr("class", long_value.c_str());
    CHECK(a->select("." + long_value) && title == a->get_attr("title") && title == long_value);
    for(const auto pseudo : {_hover_, _link_, _id("local-pseudo-state")})
    {
        CHECK(a->set_pseudo_class(pseudo, true) && !a->set_pseudo_class(pseudo, true));
        CHECK(a->set_pseudo_class(pseudo, false) && !a->set_pseudo_class(pseudo, false));
    }
    doc.reset();
    CHECK(b->get_attr("class") == raw && b->classes().size() == 3);

    auto quirks = std::make_shared<litehtml::document>(nullptr);
    quirks->set_document_mode(quirks_mode);
    auto tag = std::make_shared<html_tag>(quirks);
    tag->set_attr("id", "Header");
    tag->set_attr("class", "Topic");
    CHECK(tag->select("#header.topic") && tag->select("[id=Header][class=Topic]"));
    CHECK(!tag->select("[class=topic]") && !tag->select("[id=header]"));
    tag->remove_attr("ID");
    CHECK(!tag->select("#header"));
}

void changing_names()
{
    sbl::PageData data;
    sbl::Reader pinned;
    pinned.resize(kW, kH);
    CHECK(pinned.load_page("<style>body{margin:0}#kept.tab{height:800px;background:#123456}</style>"
                           "<div id='kept' class='tab'></div><a href='/next'>Next</a>", data, 16));
    const auto reuse = [&](int round) {
        sbl::Reader view;
        view.resize(kW, kH);
        for(int k = 0; k < 4; ++k)
        {
            std::string html = "<body style='margin:0'>";
            for(int i = 0; i < 64; ++i)
            {
                const auto key = std::to_string(round * 256 + 64 * k + i);
                html += "<div id='article-row-" + key + "' class='layout-section-" + key + "'>Line</div>";
            }
            CHECK(view.load_page(html, data, 16));
            CHECK(view.height() > kH);
            pinned.resize(kW - k, kH);
            pinned.paint(g_dc, {0, 0, kW - k, kH});
            CHECK(GetPixel(g_dc, 10, 10) == RGB(0x12, 0x34, 0x56));
        }
    };
    reuse(0);
    const auto before = counts();
    for(int i = 1; i <= 32; ++i) reuse(i);
    judge("128 unique pages", counts(), before, kPrivateTol);
    CHECK(pinned.focus_next(false));
    pinned.activate();
    CHECK(pinned.take_action().href == "/next");
}
// A long gap between attributes adds source bytes without growing the DOM.
// No individual C++ allocation should copy the entire serialized document.
void borrowed_source()
{
    sbl::Reader reader;
    reader.resize(kW, kH);
    const sbl::PageData data;
    std::string source = "<!doctype html><style>p{margin:0}</style><p " + std::string(1024*1024, ' ') +
        "data-sbl='3' style='height:45px'>Original text</p>";
    largest_allocation = 0;
    CHECK(reader.load_page(source, data, 16));
    CHECK(largest_allocation < source.size());
    std::fill(source.begin(), source.end(), 'x');
    std::string{}.swap(source);
    reader.resize(320, kH);
    const auto box = reader.client_rect(3);
    CHECK(box[3] - box[1] == 45);
    reader.select_all();
    CHECK(reader.selection().find("Original text") != std::string::npos);
}

void borrowed_stylesheet()
{
    using namespace litehtml;
    // Normal CSS needs neither a full decode buffer nor a tokenizer copy.
    std::string source = "/*" + std::string(1024*1024, 'x') + "*/café{color:red}";
    largest_allocation = 0;
    auto rules = css_parser::parse_stylesheet(source, true);
    std::printf("1 MiB stylesheet, largest allocation %zu bytes\n",largest_allocation);
    CHECK(largest_allocation < 4096);
    largest_allocation = 0;
    const auto tokens = tokenize(source);
    CHECK(largest_allocation < 4096);
    std::string{}.swap(source);
    CHECK(rules.size() == 1 && get_repr(rules[0]->prelude) == "café");
    CHECK(get_repr(rules[0]->block.value) == "color:red" && get_repr(tokens) == "café{color:red}");
    // Move the stream before consuming it. Short decoded strings live inside
    // the string object, so references into a moved-from buffer would dangle.
    const auto parse = [](const std::string& input, std::string_view selector) {
        auto stream = css_parser::borrow_stylesheet(input);
        auto moved = std::move(stream);
        auto rule = moved.consume_rule(true);
        CHECK(rule && get_repr(rule->prelude) == selector && !moved.consume_rule(true));
    };
    parse("a{}", "a");
    parse("\xef\xbb\xbf" "b{}", "b");
    parse(std::string("\xff\xfe" "b\0{\0}\0",8), "b");
    parse(std::string("\xfe\xff\0b\0{\0}",8), "b");
    parse("a\r\nb\rc\fd{}", "a\nb\nc\nd");
    parse(std::string("a\0b{}",5), "a\xef\xbf\xbd" "b");
    parse("a\xff{}", "a\xef\xbf\xbd");
    parse("a\xf0\x90\x80\x80{}", "a\xf0\x90\x80\x80");
}

// A large comment adds no rules. Do not retain text objects for each word in
// a stylesheet or leave its source string attached to the renderer tree.
void inline_stylesheet_storage()
{
    std::string html = "<!doctype html><style>/*";
    for (int i = 0; i < 6000; ++i) html += " repeated words ";
    html += "*/div { height: 41px }</style><div data-sbl='8'></div>";
    const std::string small = "<!doctype html><style>/**/div { height: 41px }</style><div data-sbl='8'></div>";
    const sbl::PageData data;
    sbl::Reader reader;
    reader.resize(kW, kH);
    CHECK(reader.load_page(small, data, 16));
    const auto baseline = counts();
    CHECK(reader.load_page(html, data, 16));
    const auto after = counts();
    const auto box = reader.client_rect(8);
    CHECK(box[3] - box[1] == 41);
    std::printf("Inline CSS comment retained %lld bytes, %lld blocks\n",
                after.cpp - baseline.cpp, after.blocks - baseline.blocks);
    CHECK(after.cpp - baseline.cpp < 32 * 1024 && after.blocks - baseline.blocks < 64);
}

// Account for the actual retained C++ tree, independently of working-set
// trimming, background activity and the platform's allocator warm-up.
void repeated_layout()
{
    constexpr int rows = 2048;
    std::string markup = R"html(<!doctype html><style>
        body{margin:0}header{--w:attr(data-size px);width:var(--w);height:5px}
        summary{height:21px;color:navy}summary:hover{color:lime}
        section{height:18px;background:red}@media(max-width:500px){summary{color:teal}}
        @container (width > 300px){section{background:blue}}
        </style><header data-size="25"></header>)html";
    const size_t first = markup.size();
    for(int i = 0; i < rows; ++i)
        markup += "<details><summary class='row' style='width:200px'>More</summary>"
                  "<section><span>One</span><span>Two</span><span>Three</span></section></details>";
    auto expanded = markup;
    expanded.insert(first + 8, " open");
    const sbl::PageData data;
    sbl::Reader reader;
    reader.resize(kW, kH);
    CHECK(reader.load_page("<!doctype html><body>Warm up</body>", data, 16));
    const Counts before = counts();
    for(int pass = 0; pass < 3; ++pass)
    {
        CHECK(reader.load_page(pass == 1 ? expanded : markup, data, 16));
        for(int width : {kW, 400, kW})
        {
            reader.resize(width, kH);
            CHECK(reader.height() == 5 + rows * 21 + (pass == 1 ? 18 : 0));
            reader.mouse(WM_MOUSEMOVE, 120, 15);
            reader.mouse(WM_MOUSELEAVE, 0, 0);
            const auto retained = counts().cpp - before.cpp;
            std::printf("pass %d, width %d, live tree %lld bytes (%lld per row)\n", pass, width,
                        retained, retained / rows);
            // Guard against accidentally allocating a full computed style for
            // every descendant or every refresh of an unaffected selector.
            CHECK(retained < 8LL * 1024 * 1024);
        }
    }
}

// Containment adds an independent formatting context to each row. Its layout
// measurements can be reused within a render, then released before paint.
void formatting_contexts()
{
    constexpr int rows = 1024;
    std::string markup = R"html(<!doctype html><style>
        body{margin:0}article{display:block;font:16px/24px Arial}
        article:hover{color:red}@media(max-width:500px){article{line-height:20px}}
        </style>)html";
    for(int i = 1; i <= rows; ++i)
        markup += "<article data-sbl='" + std::to_string(i) + "'>Read more</article>";
    auto contained = markup;
    contained.insert(contained.find("display:block"), "contain:layout;");
    const sbl::PageData data;
    sbl::Reader reader;
    reader.resize(kW, kH);
    std::array<long long, 3> baseline{};
    for(const auto* page : {&markup, &contained})
    {
        CHECK(reader.load_page(*page, data, 16));
        size_t step = 0;
        for(int width : {kW, 400, kW})
        {
            reader.resize(width, kH);
            reader.scroll_to(0);
            reader.mouse(WM_MOUSEMOVE, 12, 10);
            reader.mouse(WM_MOUSELEAVE, 0, 0);
            const int height = width <= 500 ? 20 : 24;
            CHECK(reader.height() == rows * height);
            reader.scroll_to(reader.height());
            const auto last = reader.client_rect(rows);
            CHECK(last[1] == kH - height && last[3] == kH);
            const auto live = counts().cpp;
            if(page == &markup) baseline[step] = live;
            else
            {
                const auto extra = live - baseline[step];
                std::printf("width %d, containment adds %lld bytes (%lld per row)\n", width, extra, extra / rows);
                // Allow for stacking metadata, but never two retained layout entries per row.
                CHECK(extra < 192LL * rows);
            }
            ++step;
        }
    }
}
} // namespace

int main(int argc, char** argv)
{
    if(argc == 2 && std::string_view(argv[1]) == "--repeated-layout")
    {
        borrowed_stylesheet();
        borrowed_source();
        inline_stylesheet_storage();
        repeated_layout();
        formatting_contexts();
        const auto baseline = counts();
        borrowed_stylesheet();
        borrowed_source();
        inline_stylesheet_storage();
        repeated_layout();
        formatting_contexts();
        judge("released", counts(), baseline, kPrivateTol);
        return 0;
    }
    // Replay the observed dip in batch 4 and a spike that could mask later growth.
    CHECK(settled_private({15848, 15980, 13516}) == 15848);
    CHECK(settled_private({15980, 15848, 19160}) == 15980);
    CHECK(settled_private({13516, 15848, 15980}) == 15848);
    CHECK(settled_private({15980, 13516, 15848}) == 15848);
    name_lifetime();
    element_attributes();
    const auto attributes = counts();
    element_attributes();
    judge("attributes", counts(), attributes, kPrivateTol);
    HDC dc = CreateCompatibleDC(nullptr); BITMAPINFO info{};
    info.bmiHeader = {sizeof(BITMAPINFOHEADER), kW, -kH, 1, 32, BI_RGB};
    void*   data = nullptr; HBITMAP target = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &data, nullptr, 0);
    CHECK(dc && target && data);
    const HGDIOBJ previous = SelectObject(dc, target);
    g_dc = dc, g_bits = static_cast<unsigned long*>(data);
    changing_names();
    const std::string text = document(false), with_images = document(true);
    const auto        started = std::chrono::steady_clock::now();
    {   // warm font, litehtml and DIB caches before the baseline
        sbl::Reader warm; cycle(warm, text, false, 0); cycle(warm, with_images, true, 1);
    }
    const Counts base = counts(); // quiet process: warm caches, nothing loaded right now
    {
        sbl::Reader reused; // one Reader serving many loads over a single lifetime
        Counts ref{}, settled{};
        std::array<long long, 3> warm_private{};
        for(int b = 0; b < kBatches; ++b)
        {
            for(int i = 0; i < kBatch; ++i)
            {
                const std::string& html = (i % 5 == 0 || i % 11 == 0) ? with_images : text;
                if(i % 6 < 3) { cycle(reused, html, (i & 1) != 0, i); }
                else { sbl::Reader fresh; cycle(fresh, html, (i & 1) != 0, i); }
            }
            const Counts now = counts();
            char tag[16]; std::snprintf(tag, sizeof tag, "batch %d", b + 1);
            if(b == 0) ref = now;
            judge(tag, now, ref, kPrivateTol);
            if(b >= 1 && b <= 3) warm_private[b - 1] = now.bytes;
            if(b == 3)
            {
                // A single low or high commit sample can distort every later comparison.
                settled = now;
                settled.bytes = settled_private(warm_private);
                std::printf("Private baseline: %lld KiB\n", settled.bytes / 1024);
            }
            if(b >= 4) judge("sustained", now, settled, kSustainTol);
        }
    }
    judge("destroyed", counts(), base, kPrivateTol);
    {   // no-image check: image markup paints nothing, never fetches and holds no native state
        sbl::Reader plain;
        CHECK(plain.load("<p><img src='http://example.invalid/a.png' width='200' height='150'></p>", false, 15));
        PatBlt(g_dc, 0, 0, kW, kH, BLACKNESS), plain.paint(g_dc, {0, 0, kW, kH}), GdiFlush();
        int not_paper = 0;
        for(int p = 0; p < kW * kH; ++p) not_paper += (g_bits[p] & 0xffffffUL) != kLightPaper;
        CHECK(not_paper < 100 && plain.peak_pixels_bytes() <= kRasterCeiling && plain.height() > 0);
    }
    judge("no-image", counts(), base, kPrivateTol); // image markup reader also leaves nothing behind
    SelectObject(dc, previous), DeleteObject(target), DeleteDC(dc);
    std::printf("%d cycles in %lld ms\n", kBatches * kBatch, std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - started).count()), std::printf("reader stress: pass\n");
}
