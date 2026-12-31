#include "check.h"
#include "document.h"
#include <objbase.h>
#include <stop_token>

#include <string>
#include <string_view>

namespace {

using sbl::Document;
using sbl::Resource;

bool has(const std::string& text, std::string_view needle) {
    return text.find(needle) != std::string::npos;
}

void escaping() {
    Document d = sbl::parse_document("<p>a &amp; b &lt;c&gt; \"q\" &gt;</p><script>void 0</script>");
    CHECK(has(d.markup, "a &amp; b &lt;c&gt; \"q\" &gt;"));
    CHECK(has(d.nodes, "\"a & b <c> \\\"q\\\" >\""));
    CHECK(!has(d.markup, " a & b "));

    // Attribute values are escaped inside their double quotes.
    Document a = sbl::parse_document("<a href='/?a=1&amp;b=\"2\"&lt;' title='x>y'>L</a>");
    CHECK(has(a.markup, "href=\"/?a=1&amp;b=&quot;2&quot;&lt;\""));
    CHECK(has(a.markup, "title=\"x&gt;y\""));
    CHECK(!has(a.markup, "href=\"/?a=1&b="));
}

void script_and_css_order() {
    Document d = sbl::parse_document(
        "<title>Ex &#38; long</title>"
        "<script src='a.js'></script>"
        "<link rel='stylesheet' href='s.css'>"
        "<link rel='Preload' href='no.css'>"
        "<script>var x = 1 < 2 && '&lt;';</script>"
        "<script src='a.js'></script>"
        "<script src='a.js' type='text/html'>ignored</script>"
        "<script type='text/x-template'>template</script>"
        "<style>div>p{color:red}</style>");
    CHECK(d.title == "Ex & long");
    CHECK(d.resources.size() == 4);
    if (d.resources.size() == 4) {
        CHECK(d.resources[0].kind == Resource::ScriptFile && d.resources[0].value == "a.js");
        CHECK(d.resources[1].kind == Resource::Style && d.resources[1].value == "s.css");
        CHECK(d.resources[2].kind == Resource::Inline && d.resources[2].value == "var x = 1 < 2 && '&lt;';");
        CHECK(d.resources[3].kind == Resource::ScriptFile && d.resources[3].value == "a.js");
    }
    // Scripts never reach the markup; the stylesheet link and the style text do.
    CHECK(!has(d.markup, "<script"));
    CHECK(!has(d.markup, "a.js"));
    CHECK(!has(d.markup, "var x"));
    CHECK(has(d.markup, "s.css"));
    CHECK(has(d.markup, "div>p{color:red}"));
    // Raw script bodies are omitted from the DOM mirror.
    CHECK(!has(d.nodes, "var x"));
    CHECK(has(d.nodes, "\"script\",{\"src\":\"a.js\"}"));
    CHECK(!has(d.nodes, "text/x-template") && !has(d.nodes, "ignored"));
}

void raw_text_runs() {
    // Include exact and adjacent Gumbo buffer capacities and the cutoff for
    // keeping large stylesheet text outside the JavaScript heap.
    for (const int length : {65535, 65536, 65537, 81919, 81920, 81921, 163840, 163841}) {
        const std::string script(length, 'x');
        const std::string style(length, 'y');
        const auto page = sbl::parse_document("<script>" + script + "</ScRiPt><style>" + style +
            "</sTyLe><script type=application/json>{\"after\":1}</script>"
            "<template><p>inside</p></template><p>after</p><script>done()</script>");
        CHECK(page.resources.size() == 2 && page.resources.front().value == script &&
              page.resources.back().value == "done()");
        CHECK(has(page.markup, style) && !has(page.markup, script) && has(page.markup, "after"));
        const auto json = length > 65536 ? 1u : 0u;
        CHECK(page.dom_sources.size() == json + 2);
        if (json) CHECK(page.dom_sources[0].view(page.markup) == style);
        else CHECK(has(page.nodes, style));
        CHECK(page.dom_sources[json].owned == "{\"after\":1}");
        CHECK(page.dom_sources[json + 1].owned == "<p>inside</p>");
    }

    const std::string prefix = "if(a<b && c<2) s='</scripted>&amp;';<!-- <script>inner</script> -->";
    const std::string raw = prefix + "\r\n\t\xc3\xa9\rabc" + '\0' + "data\xff" "end";
    const std::string normalized = prefix + "\n\t\xc3\xa9\nabc\xef\xbf\xbd" "data\xef\xbf\xbd" "end";
    const auto mixed = sbl::parse_document("<script>" + raw + "</script><style>p::before{content:'</styleX>&lt;'}"
        "</style><script> \r\n\t </script><title>A &amp; B</title>"
        "<script type=application/json>[42]</script><template>abc</template><p>tail</p>");
    CHECK(mixed.resources.size() == 1 && mixed.resources.front().value == normalized);
    CHECK(mixed.title == "A & B" && has(mixed.markup, "</styleX>&lt;") && has(mixed.markup, "tail"));
    CHECK(mixed.dom_sources.size() == 2 && mixed.dom_sources[0].owned == "[42]" &&
          mixed.dom_sources[1].owned == "abc");
    const auto unclosed = sbl::parse_document("<script>const x='&amp;'; // </scrip");
    CHECK(unclosed.resources.size() == 1 && unclosed.resources.front().value == "const x='&amp;'; // </scrip");

    // A long contiguous run can be followed by bytes that require decoding.
    // The next node must start with a fresh buffer even after a fallback.
    const std::string large = std::string(70000, 'a') + "</notScript>\xc3\xa9\n";
    const std::string escaped = large + raw + large;
    const auto changed = sbl::parse_document("<script>" + escaped + "</script><style>" + large +
        "\r\nfooter{color:red}</style><script>" + large + "</script><p>tail</p>");
    CHECK(changed.resources.size() == 2 && changed.resources[0].value == large + normalized + large &&
          changed.resources[1].value == large);
    CHECK(changed.dom_sources.size() == 1 &&
          changed.dom_sources[0].view(changed.markup) == large + "\nfooter{color:red}");
    const auto fragment = sbl::parse_dom_html("<script>" + large + "</script><p>next</p>", "div", 0);
    CHECK(has(fragment, std::string(70000,'a')) && has(fragment, "next") && !has(fragment,"</script>"));
    const auto eof = sbl::parse_document("<script>" + large);
    CHECK(eof.resources.size() == 1 && eof.resources.front().value == large);
}

void inert_content() {
    const std::string markup = "<img src=dead><script src=hidden></script><template>inner</template>";
    auto d = sbl::parse_document("<body><!--root--><template id=t>" + markup + "</template>"
        "<script type=' application/JSON '>{\"v\":42}</script><script type='application/ld+json'>[]</script>"
        "<script type='text/html'>rejected</script><script>0</script><p>end</p>");
    CHECK(d.resources.size() == 1 && d.resources[0].kind == Resource::Inline);
    CHECK(has(d.markup,"end") && !has(d.markup,"root") && !has(d.markup,"template") && !has(d.markup,"script"));
    CHECK(has(d.nodes,"#comment") && has(d.nodes,"root") && has(d.nodes,"\"template\"") && has(d.nodes,"application/ld+json"));
    CHECK(!has(d.nodes,"dead") && !has(d.nodes,"rejected") && !has(d.nodes,"42") && d.dom_sources.size()==3);
    CHECK(d.dom_sources[0].owned == markup && d.dom_sources[1].owned == "{\"v\":42}" && d.dom_sources[2].owned == "[]");
    const auto only = sbl::parse_document("<template>" + markup + "</template><script type='application/json'>[]</script>");
    CHECK(only.resources.empty() && only.nodes.empty() && only.dom_sources.empty());
    const auto large = sbl::parse_document("<script type=application/json>" + std::string(sbl::script_source_limit+1,'x') +
        "</script><script>0</script><p>ok</p>");
    CHECK(large.dom_sources.empty() && !has(large.nodes,"application/json") && has(large.nodes,"ok"));
    CHECK(sbl::parse_dom_html(std::string(sbl::markup_limit+1,'x'),"div",0).empty());
    std::string deep;
    for (int i=0; i<200; ++i) deep += "<div>";
    CHECK(sbl::parse_dom_html(deep,"body",0).empty());
    CHECK(sbl::parse_dom_html("","div",0)=="[]");
}

void module_scripts_are_classified() {
    Document d = sbl::parse_document(
        "<script nomodule src='/legacy.js'></script>"
        "<script type='module' src='/main.js'></script>"
        "<script type='text/javascript' NoModule='false'>window.value='legacy';</script>"
        "<script type='module' nomodule>import value from './value.js'; window.value=value;</script>"
        "<script type='text/plain'>ignored</script>");
    CHECK(d.resources.size() == 2);
    if (d.resources.size() == 2) {
        CHECK(d.resources[0].kind == Resource::ModuleFile && d.resources[0].value == "/main.js");
        CHECK(d.resources[1].kind == Resource::Module && d.resources[1].value.find("import value") != std::string::npos);
    }
    CHECK(!d.nodes.empty());
    const auto fallback = sbl::parse_document("<p>Static</p><script nomodule>void 0</script>");
    CHECK(fallback.resources.empty() && fallback.nodes.empty());
}

void images_and_frames() {
    Document d = sbl::parse_document(
        "<img src='i.png' alt='Pic' width='50'><iframe src='f.html' title='Inner'></iframe>"
        "<img src=''><img>");
    CHECK(d.resources.size() == 2);
    if (d.resources.size() == 2) {
        CHECK(d.resources[0].kind == Resource::Image && d.resources[0].value == "i.png");
        CHECK(d.resources[1].kind == Resource::Frame && d.resources[1].value == "f.html");
    }
    CHECK(has(d.markup, "<img src=\"i.png\" alt=\"Pic\" width=\"50\">"));
    CHECK(has(d.markup, "<iframe src=\"f.html\" title=\"Inner\">"));
    auto buttons = sbl::parse_document("<input type='IMAGE' src='find.ico'><input src='ignore.png'>"
                                       "<input type='image' src=''><input type='button' src='other.png'>");
    CHECK(buttons.resources.size() == 1);
    CHECK(buttons.resources[0].kind == Resource::Image && buttons.resources[0].value == "find.ico");
    CHECK(buttons.nodes.empty());
}

void base_and_title() {
    Document d = sbl::parse_document(
        "<head><base href='/root/'><base href='/ignored/'><title>First</title>"
        "<title>Second</title></head><body><a href='x'>x</a></body>");
    CHECK(d.base == "/root/");
    CHECK(d.title == "First");
}

void onclick_without_script() {
    Document d = sbl::parse_document(
        "<div onclick='alert(1)' style='color:red'><button data-sbl='777' type='button'>Go</button>"
        "<p>Body</p></div>");
    // Handler attributes make the page script-capable: every element gets an id.
    CHECK(has(d.markup, "<div data-sbl="));
    CHECK(has(d.markup, "style=\"color:red\""));
    CHECK(!has(d.markup, "onclick"));
    CHECK(!has(d.markup, "data-sbl=\"777\""));
    CHECK(has(d.markup, "<button data-sbl="));
    CHECK(has(d.markup, "type=\"button\""));
    CHECK(!d.nodes.empty());
    // The handler itself is still in the DOM mirror so it can be bound.
    CHECK(has(d.nodes, "\"onclick\":\"alert(1)\""));
    CHECK(d.resources.empty());

    Document plain = sbl::parse_document("<div style='color:red'><p>Body</p></div>");
    CHECK(!has(plain.markup, "data-sbl"));
    CHECK(plain.nodes.empty());
    auto controls = sbl::parse_document("<form><input name=q><textarea></textarea></form>");
    CHECK(controls.nodes.empty() && has(controls.markup,"<input data-sbl=") && has(controls.markup,"<textarea data-sbl="));
}

void static_page() {
    auto layout = sbl::parse_document("<svg hidden viewBox='0 0 20 20'><rect width='20' height='20'/></svg>"
        "<svg style='display:none; background:url(redirect.png)' viewBox='0 0 20 20'><circle r='5'/></svg><script>0</script>");
    CHECK(layout.inline_images.size()==2 && has(layout.markup,"hidden=\"\"") && has(layout.nodes,"\"hidden\":\"\""));
    CHECK(has(layout.markup,"display:none") && has(layout.nodes,"display:none"));
    CHECK(!has(layout.markup,"redirect.png") && !has(layout.nodes,"redirect.png"));
    const auto media = sbl::parse_document("<svg class='brand' viewBox='0 0 24 24'><path fill='red' d='M0 0H24V24Z'/></svg>"
        "<video controls playsinline muted poster='poster.jpg' preload='none' src='movie.mp4'>"
        "<source src='alt.webm' type='video/webm'></video>");
    CHECK(has(media.markup, "class=\"brand\"") && has(media.markup, "sbl-svg:"));
    CHECK(has(media.markup, "playsinline") && has(media.markup, "poster=\"poster.jpg\"") && has(media.markup,"src=\"alt.webm\""));
    CHECK(sbl::parse_document("<svg onload='bad()'><script>bad()</script><image href='//bad'/></svg>").nodes.empty());
    auto icons = sbl::parse_document("<svg width='1024' height='1024'><rect width='1024' height='1024'/></svg>"
        "<svg width='1024' height='1024'><circle r='4'/></svg><svg width='1024' height='1024'><circle r='4'/></svg>"
        "<input name=q><p>After</p>");
    sbl::PageData assets;
    icons.install_inline_images(assets);
    CHECK(assets.pixel_bytes<=sbl::image_budget && assets.pixel_bytes>7900000 && icons.inline_images.empty());
    CHECK(icons.resources.size()==assets.images.size() && has(icons.markup,"<input data-sbl=") && has(icons.markup,"After"));
    Document d = sbl::parse_document(
        "<!doctype html><html><head><meta charset='utf-8'><title>Static</title></head>"
        "<body><h1>Heading</h1><p class='c' id='p' hidden>Paragraph <b>bold</b></p>"
        "<ul><li>One</li><li>Two</li></ul><table><tr><td>Cell</td></tr></table><!-- note -->"
        "<svg><text>vector</text></svg></body></html>");
    CHECK(d.title == "Static");
    CHECK(has(d.markup, "<h1>Heading</h1>"));
    CHECK(has(d.markup, "<p class=\"c\" id=\"p\" hidden=\"\">Paragraph <b>bold</b></p>"));
    CHECK(has(d.markup, "<li>One</li>"));
    CHECK(has(d.markup, "<td>Cell</td>"));
    CHECK(!has(d.markup, "data-sbl"));
    CHECK(!has(d.markup, "<!--"));
    CHECK(!has(d.markup, "vector"));
    CHECK(!has(d.nodes, "vector"));
    CHECK(d.resources.empty());
}

void json_shape() {
    Document d = sbl::parse_document("<p id='p'>Hi</p><script>void 0</script>");
    // [id, parentId, tag, attrs, text]; root is 0, ids start at 1.
    CHECK(has(d.nodes, "[1,0,\"html\",{},\"\"]"));
    CHECK(has(d.nodes, "[2,1,\"head\",{},\"\"]"));
    CHECK(has(d.nodes, ",\"body\",{},\"\"]"));
    CHECK(has(d.nodes, ",\"p\",{\"id\":\"p\"},\"\"]"));
    CHECK(has(d.nodes, ",\"#text\",{},\"Hi\"]"));
    CHECK(!has(d.nodes, ",0,\"#text\""));
}

void document_mode_and_names() {
    const auto standard = sbl::parse_document("<!-- leading comment --><!DOCTYPE HTML><p>Article</p>");
    CHECK(standard.markup.starts_with("<!doctype html><html>"));
    const auto limited = sbl::parse_document(
        "<!DOCTYPE html PUBLIC '-//W3C//DTD XHTML 1.0 Transitional//EN' 'unused.dtd'><script>0</script>");
    CHECK(limited.markup.starts_with("<!doctype html PUBLIC"));
    CHECK(!has(limited.markup, "unused.dtd") && has(limited.nodes, "XHTML 1.0 Transitional"));
    const auto legacy = sbl::parse_document("<!DOCTYPE something><p>Legacy</p>");
    CHECK(legacy.markup.starts_with("<html>"));

    // Entries move repeatedly during planning. Views must remain valid until
    // both output strings own their contents, even with a temporary input.
    std::string body;
    for (unsigned i = 0; i != 2000; ++i)
        body += "<Ui-Box><item-" + std::to_string(i) + ">x</item-" + std::to_string(i) + "></Ui-Box>";
    const auto mixed = sbl::parse_document(body + "<script>0</script>");
    CHECK(has(mixed.markup, "<ui-box data-sbl=") && has(mixed.markup, "</item-1999></ui-box>"));
    CHECK(has(mixed.nodes, "\"item-0\"") && has(mixed.nodes, "\"item-1999\"") && !has(mixed.nodes, "Ui-Box"));
}

void large_document() {
    const auto prefix = "<!doctype html><!--" + std::string(70000, 'x') + "--><title>Large</title>";
    // Force a failure during conversion, then verify subsequent parses own their results.
    std::string deep;
    for (int i = 0; i < 200; ++i) deep += "<section>";
    for (int i = 0; i < 3; ++i) {
        CHECK(sbl::parse_document(prefix + deep).markup.empty());
        auto page = sbl::parse_document(prefix + "<template><b>hidden</b></template>"
                                      "<custom-tag id='box'><i>Recovered</custom-tag><script>0</script>");
        CHECK(page.title == "Large" && has(page.markup, "Recovered"));
        CHECK(has(page.nodes, "custom-tag") && has(page.nodes, "box"));
    }
}

void over_limit() {
    sbl::Document framed;
    framed.markup.assign(2 * 1024 * 1024, 'p');
    std::string frame(2 * 1024 * 1024, 'f');
    CHECK(framed.append_frame(frame) && framed.append_frame(frame));
    CHECK(!framed.append_frame("x") && framed.frames.size()==4*1024*1024);
    CHECK(framed.replace_markup(std::string(3*1024*1024,'s')));
    CHECK(framed.frames.empty() && framed.markup.size()==3*1024*1024);
    CHECK(!framed.replace_markup(std::string(6*1024*1024+1,'s')));
    CHECK(framed.markup.size()==3*1024*1024);
    // Input cap.
    CHECK(sbl::parse_document(std::string(sbl::document_limit + 1, 'a')).markup.empty());
    CHECK(sbl::parse_document("").markup.empty());
    // Deep nesting is refused before parsing.
    std::string deep;
    for (int i = 0; i < 20000; ++i) deep += "<div>";
    CHECK(sbl::parse_document(deep).markup.empty());
    // Too many elements for one page.
    std::string wide;
    for (int i = 0; i < 16000; ++i) wide += "<b>x</b>";
    CHECK(wide.size() < sbl::document_limit);
    CHECK(sbl::parse_document(wide).markup.empty());
    // Exhausting the request budget should still leave the page readable.
    std::string many;
    for (int i = 0; i < 200; ++i) many += "<img src='i.png'>";
    auto capped = sbl::parse_document(many + "<p>Still here</p>");
    CHECK(has(capped.markup,"Still here") && capped.resources.size() <= 128);
    auto late = sbl::parse_document(many + "<script>first()</script><link rel=stylesheet href='late.css'><script src='last.js'></script>");
    CHECK(late.resources.size() == sbl::max_resources);
    CHECK(late.resources[125].value == "first()" && late.resources[126].value == "late.css" && late.resources[127].value == "last.js");
    // Large embedded state should neither exclude later scripts nor swallow the article.
    auto large = sbl::parse_document("<script>var data='" + std::string(4u << 20, 'x') +
                                     "'</script><p>Story</p><script>start()</script>");
    CHECK(has(large.markup,"Story") && large.nodes.size() < 1024);
    CHECK(large.resources.size() == 1 && large.resources.front().value == "start()");
    auto inert = sbl::parse_document(many + "<script> \n </script><script src=''></script><script>" +
                                     std::string(sbl::script_source_limit + 1, 'x') + "</script>");
    CHECK(inert.resources.size() == sbl::max_resources && inert.nodes.empty());
    std::string links;
    for (int i = 0; i < 200; ++i) links += "<link rel=stylesheet href='s.css'>";
    CHECK(sbl::parse_document(links).resources.size() <= 128);
}

}  // namespace

int main() {
    CHECK(SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)));
    std::stop_source stop;
    stop.request_stop();
    const auto cancelled=sbl::parse_document("<svg viewBox='0 0 20 20'><circle r='5'/></svg>",stop.get_token());
    CHECK(cancelled.markup.empty() && cancelled.inline_images.empty() && cancelled.resources.empty());
    escaping();
    script_and_css_order();
    raw_text_runs();
    inert_content();
    module_scripts_are_classified();
    images_and_frames();
    base_and_title();
    onclick_without_script();
    static_page();
    json_shape();
    document_mode_and_names();
    large_document();
    over_limit();
    CoUninitialize();
    return 0;
}
