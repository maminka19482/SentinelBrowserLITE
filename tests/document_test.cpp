#include "check.h"
#include "document.h"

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
    CHECK(!has(d.nodes, "\"script\""));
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
    std::string links;
    for (int i = 0; i < 200; ++i) links += "<link rel=stylesheet href='s.css'>";
    CHECK(sbl::parse_document(links).resources.size() <= 128);
}

}  // namespace

int main() {
    escaping();
    script_and_css_order();
    images_and_frames();
    base_and_title();
    onclick_without_script();
    static_page();
    json_shape();
    over_limit();
    return 0;
}
