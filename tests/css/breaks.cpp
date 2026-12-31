#include "fixture.h"
#include "document.h"

CSS_TEST(breaks) {
    for(const auto* name : {"break-before", "break-after", "break-inside"}) {
        for(const std::string valid : {"auto", "avoid", "avoid-page", "avoid-column", "unset", "inherit"})
            CHECK(sbl::supports_property(name, &valid));
        for(const std::string bad : {"avoid-x", "auto auto", "none", "10px", "invalid"})
            CHECK(!sbl::supports_property(name, &bad));
    }
    for(const std::string value : {"page", "always", "recto", "verso", "left", "right", "column"}) {
        CHECK(sbl::supports_property("break-before", &value));
        CHECK(sbl::supports_property("break-after", &value));
        CHECK(!sbl::supports_property("break-inside", &value));
    }
    for(const std::string bad : {"1.5", "0", "-1", "auto"}) CHECK(!sbl::supports_property("widows", &bad));
    for(const std::string bad : {"default", "10", "a b"}) CHECK(!sbl::supports_property("page", &bad));
    sbl::Reader reader(sbl::Reader::Media::Print);
    sbl::PageData data;
    reader.resize(220, 100);
    const auto print = [&](const std::string& html) {
        auto document = sbl::parse_document(html);
        CHECK(!document.markup.empty());
        CHECK(reader.load_page(document.markup, data, 16));
    };
    print(R"HTML(<style>
      body{margin:0} div{height:30px} @media print{#first{height:45px;break-after:page}}
      #second{--kind:right;break-before:var(--kind);break-before:wrong}
      #third{page:Appendix} #fourth{page:Appendix}
    </style><div id="first"></div><div id="second"></div><div id="third"></div><div id="fourth"></div>)HTML");
    CHECK(reader.match_media("print").value_or(false));
    auto result = reader.print_pages(10);
    CHECK(!result.truncated && result.sheets.size() == 4);
    CHECK(result.sheets[0].rows == 45 && !result.sheets[1].rows);
    CHECK(result.sheets[2].start == 45 && result.sheets[2].rows == 30);
    CHECK(result.sheets[3].start == 75 && result.sheets[3].rows == 60);
    CHECK(reader.print_pages(2).truncated && reader.print_pages(2).sheets.size() == 2);
    print(R"HTML(<style>body{margin:0} div{height:40px} section{break-inside:avoid-page}</style>
       <div></div><section><div></div><div></div></section>)HTML");
    result = reader.print_pages(10);
    CHECK(result.sheets.size() == 2 && result.sheets[0].rows == 40 && result.sheets[1].rows == 80);
    CssPage page;
    page.load(R"HTML(<style>body{margin:0} main{column-count:2;column-gap:0;column-fill:auto;height:100px}
      div{height:20px;background:blue} .move{background:lime;break-before:column}</style>
      <main><div></div><div class="move"></div></main>)HTML");
    page.paint();
    CHECK(page.pixel(10,10) == RGB(0,0,255));
    CHECK(page.pixel(270,10) == RGB(0,255,0));
    CHECK(page.pixel(10,30) == RGB(255,255,255));
}
