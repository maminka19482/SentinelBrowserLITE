#include "reader.h"
#include "document.h"
#include "image.h"
#include <objbase.h>
#include "check.h"
#include <string>

// Hit coordinates assume the test pages stack their controls vertically from the top of the
// document; the point lands well inside each one.
int main() {
    CHECK(SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)));
    sbl::PageData data;
    data.styles["test.css"].text="body { margin:0 } p { margin:0;height:500px }";
    data.images["red.png"]={1,1,1,1,{0,0,255,255}};
    data.images["stripe.png"]={2,1,2,1,{240,240,240,255,210,210,210,255}};
    data.pixel_bytes=12;
    sbl::Reader page;
    page.resize(520,340);
    CHECK(page.load_page("<link rel='stylesheet' href='test.css'><img src='red.png' width='50' height='50'><p>Text</p><a href='/a' target='_blank' data-sbl='4' id='jump'>Test</a><p>End</p>",data,16));
    HDC dc=CreateCompatibleDC(nullptr);
    BITMAPINFO info{}; info.bmiHeader={sizeof(BITMAPINFOHEADER),520,-340,1,32,BI_RGB};
    void* bytes=nullptr;
    auto bmp=CreateDIBSection(dc,&info,DIB_RGB_COLORS,&bytes,nullptr,0);
    auto old=SelectObject(dc,bmp);
    {
        auto doc=sbl::parse_document("<style>body{margin:0}svg.brand{display:block;width:80px;height:40px}</style>"
            "<svg class='brand' viewBox='0 0 40 20'><path fill='#00ff00' d='M0 0H20V20H0Z'/></svg><script>0</script>");
        sbl::PageData assets;
        assets.base=L"https://example.org/";
        doc.install_inline_images(assets);
        CHECK(assets.pixel_bytes==40*20*4 && assets.images.size()==1 && doc.resources.size()==2);
        CHECK(doc.nodes.find("sbl-svg:")!=std::string::npos && doc.nodes.find("<path")==std::string::npos);
        sbl::Reader svg;
        svg.resize(520,340);
        CHECK(svg.load_page(doc.markup,assets,16));
        svg.paint(dc,{0,0,520,340});
        CHECK(GetPixel(dc,35,25)==RGB(0,255,0) && GetPixel(dc,65,25)==RGB(255,255,255));
        CHECK(svg.take_image_requests().empty());
        auto responsive=sbl::parse_document("<style>body{margin:0}</style>"
            "<svg style='display:block;width:100%;height:auto' viewBox='0 0 80 40'>"
            "<rect width='80' height='40' fill='lime'/></svg>"
            "<div style='height:10px;background:blue'></div><script>0</script>");
        sbl::PageData fluid;
        responsive.install_inline_images(fluid);
        CHECK(fluid.pixel_bytes==80*40*4 && responsive.nodes.find("width:100%;height:auto")!=std::string::npos);
        CHECK(svg.load_page(responsive.markup,fluid,16));
        for(int width : {520,240}) {
            svg.resize(width,340);
            svg.paint(dc,{0,0,width,340});
            CHECK(GetPixel(dc,width-2,width/2-2)==RGB(0,255,0));
            CHECK(GetPixel(dc,5,width/2+2)==RGB(0,0,255) && GetPixel(dc,5,width/2+12)==RGB(255,255,255));
        }
        svg.resize(520,340);
        const std::string external="<svg width='30' height='30'><rect width='30' height='30' fill='#123456'/></svg>";
        assets.images["https://example.org/badge.svg"]=sbl::decode_image(
            {reinterpret_cast<const unsigned char*>(external.data()),external.size()},1024,4000);
        CHECK(svg.load_page("<style>body{margin:0}div{width:30px;height:30px;background:url(/badge.svg);border-radius:15px}</style>"
            "<div></div><img src='/badge.svg'>",assets,16));
        svg.paint(dc,{0,0,520,340});
        CHECK(GetPixel(dc,15,15)==RGB(18,52,86) && GetPixel(dc,15,45)==RGB(18,52,86));
        CHECK(GetPixel(dc,1,1)==RGB(255,255,255));
        auto resized=sbl::parse_document("<style>body{margin:0}svg,img{display:block;width:80px;height:40px}</style>"
            "<svg viewBox='0 0 40 40'><circle cx='20' cy='20' r='19' fill='red'/></svg>"
            "<svg viewBox='0 0 40 40' preserveAspectRatio='xMaxYMid meet'><rect width='40' height='40' fill='blue'/></svg>"
            "<svg viewBox='0 0 40 40' preserveAspectRatio='none'><rect width='40' height='40' fill='lime'/></svg>"
            "<svg viewBox='0 0 40 40' preserveAspectRatio='xMidYMax slice'><rect y='20' width='40' height='20' fill='red'/></svg>"
            "<img src='/square.svg'><img style='width:40px;height:40px' src='/square.svg'>");
        sbl::PageData sized;
        resized.install_inline_images(sized);
        const std::string square="<svg width='80' height='40' viewBox='0 0 40 40'><rect width='40' height='40' fill='red'/></svg>";
        sized.images["/square.svg"]=sbl::decode_image({reinterpret_cast<const unsigned char*>(square.data()),square.size()},1024,20000);
        CHECK(svg.load_page(resized.markup,sized,16));
        svg.paint(dc,{0,0,520,340});
        CHECK(GetPixel(dc,10,20)==RGB(255,255,255) && GetPixel(dc,25,20)==RGB(255,0,0));
        CHECK(GetPixel(dc,30,60)==RGB(255,255,255) && GetPixel(dc,45,60)==RGB(0,0,255));
        CHECK(GetPixel(dc,3,100)==RGB(0,255,0) && GetPixel(dc,75,125)==RGB(255,0,0));
        CHECK(GetPixel(dc,10,180)==RGB(255,255,255) && GetPixel(dc,25,180)==RGB(255,0,0));
        CHECK(GetPixel(dc,3,220)==RGB(255,0,0) && GetPixel(dc,36,220)==RGB(255,0,0));
        auto layout=sbl::parse_document("<style>body{margin:0}</style>"
            "<svg hidden viewBox='0 0 30 30'><circle r='5'/></svg>"
            "<svg style='display:none' viewBox='0 0 30 30'><circle r='5'/></svg>"
            "<svg style='display:block;visibility:hidden;width:40px;height:15px' viewBox='0 0 30 30'><rect width='30' height='30'/></svg>"
            "<div style='height:10px;background:blue'></div>");
        sbl::PageData hidden;
        layout.install_inline_images(hidden);
        CHECK(svg.load_page(layout.markup,hidden,16));
        svg.paint(dc,{0,0,520,340});
        CHECK(GetPixel(dc,20,8)==RGB(255,255,255) && GetPixel(dc,20,16)==RGB(0,0,255) && GetPixel(dc,20,26)==RGB(255,255,255));
        CHECK(svg.take_image_requests().empty());
    }
    {
        sbl::Reader css;
        css.resize(520,340);
        CHECK(css.load_page("<style>body{margin:0;background:white}div{width:100px;height:40px}</style>"
            "<div style='background:linear-gradient(to right,red,blue)'></div>"
            "<div style='background:radial-gradient(circle,red,blue)'></div>"
            "<div style='background:conic-gradient(red 0% 50%,blue 50% 100%)'></div>"
            "<div style='background:rgba(255,0,0,.5)'></div>"
            "<div style='opacity:.5;background:red'><div style='background:blue'></div></div>"
            "<div style='background:lime;box-shadow:12px 0 0 red'></div>",data,16));
        css.paint(dc,{0,0,520,340});
        CHECK(GetRValue(GetPixel(dc,5,20))>230 && GetBValue(GetPixel(dc,5,20))<25 && GetBValue(GetPixel(dc,95,20))>230);
        CHECK(GetRValue(GetPixel(dc,50,60))>230 && GetRValue(GetPixel(dc,3,60))<60);
        CHECK(GetPixel(dc,80,100)==RGB(255,0,0) && GetPixel(dc,20,100)==RGB(0,0,255));
        CHECK(GetRValue(GetPixel(dc,20,140))==255 && abs(GetGValue(GetPixel(dc,20,140))-127)<=1);
        CHECK(GetBValue(GetPixel(dc,20,180))==255 && abs(GetRValue(GetPixel(dc,20,180))-127)<=1);
        CHECK(GetPixel(dc,105,220)==RGB(255,0,0));
        CHECK(css.load_page("<style>body{margin:0;--item:35px}section{display:grid;grid-template-columns:var(--item) 1fr;gap:10px;width:calc(100% - 20px)}"
            "div{height:30px;background:red}div+div{background:blue}@media(max-width:300px){section{grid-template-columns:60px 1fr}}"
            "</style><section><div></div><div></div></section>",data,16));
        css.paint(dc,{0,0,520,340});
        CHECK(GetPixel(dc,30,15)==RGB(255,0,0) && GetPixel(dc,40,15)==RGB(255,255,255));
        CHECK(GetPixel(dc,50,15)==RGB(0,0,255) && GetPixel(dc,505,15)==RGB(255,255,255));
        css.resize(250,340);
        css.paint(dc,{0,0,250,340});
        CHECK(GetPixel(dc,50,15)==RGB(255,0,0) && GetPixel(dc,75,15)==RGB(0,0,255));
        CHECK(css.load_page("<style>body{margin:0}div{opacity:.5;height:340px}</style>"
                            "<div><div style='background:black'></div></div>",data,16));
        css.paint(dc,{0,0,250,340});
        for(int y : {2,195,199,330}) CHECK(abs(GetRValue(GetPixel(dc,15,y))-191)<=1);
        CHECK(css.load_page("<style>body{margin:0}div{opacity:.5;width:90px;overflow:hidden}"
                            "section,img{display:block;width:160px;height:170px;opacity:.5}"
                            "section{background:linear-gradient(black,black)}</style>"
                            "<div><section></section><img src='red.png'></div>",data,16));
        css.paint(dc,{0,0,250,340});
        for(int y : {2,160,180,199,330}) {
            CHECK(GetPixel(dc,15,y)==(y<170 ? RGB(191,191,191) : RGB(255,191,191)));
            CHECK(GetPixel(dc,110,y)==RGB(255,255,255));
        }
    }
    page.paint(dc,{0,0,520,340});
    CHECK(GetPixel(dc,20,20)==RGB(255,0,0));
    CHECK(page.height()>=1000 && page.scroll_anchor("jump") && page.scroll()>400);
    // Tab reaches the link; its native activation is one action: the navigation and its script node,
    // and one click event for the script.
    CHECK(page.focus_next(false));
    page.activate();
    auto a=page.take_action();
    CHECK(a.href=="/a" && a.target=="_blank" && a.node==4);
    auto events=page.take_events();
    CHECK(events.size()==1 && events[0].first==4 && events[0].second=="click");
    page.discard_surface();

    CHECK(page.load_page("<div style='height:1200px'></div><p id='café+tea'>Tea</p>"
                         "<p id='a%20b'>Literal</p><p id='a b'>Space</p><p id='bad%X'>Bad</p>"
                         "<div style='height:600px'></div>",data,16));
    CHECK(page.scroll_anchor("caf%C3%A9+tea") && page.scroll()>1000);
    CHECK(page.scroll_anchor("a%2520b"));
    const auto literal_y=page.scroll();
    CHECK(page.scroll_anchor("a%20b") && page.scroll()==literal_y);
    CHECK(page.scroll_anchor("a b") && page.scroll()>literal_y);
    CHECK(page.scroll_anchor("bad%X") && !page.scroll_anchor("bad%"));

    // The same filename can refer to different pixels in the page and in the stylesheet.
    {
        sbl::PageData assets;
        assets.styles["https://example.org/theme/sheet.css"].text =
            "body{margin:0}.tile{height:30px;width:30px;background:url(icon.png)}";
        assets.images["icon.png"]={1,1,1,1,{0,0,255,255}};
        assets.images["https://example.org/theme/icon.png"]={1,1,1,1,{0,255,0,255}};
        sbl::Reader tiles;
        tiles.resize(520,340);
        CHECK(tiles.load_page("<link rel='stylesheet' href='https://example.org/theme/sheet.css'>"
                              "<div class='tile'></div><img src='icon.png' width='30' height='30'>",assets,16));
        tiles.paint(dc,{0,0,520,340});
        CHECK(GetPixel(dc,15,15)==RGB(0,255,0));
        CHECK(GetPixel(dc,15,45)==RGB(255,0,0));
    }

    // A type=button control: mouse and Enter both report its node, and neither submits the form.
    CHECK(page.load_page("<form action='/go'><button type='button' data-sbl='7' style='width:120px;height:30px'>Go</button></form>",data,16));
    CHECK(page.focus_next(false));
    page.activate();
    CHECK(page.take_action().method.empty());
    events=page.take_events();
    CHECK(events.size()==1 && events[0].first==7 && events[0].second=="click");
    page.mouse(WM_LBUTTONDOWN,20,16);
    page.mouse(WM_LBUTTONUP,20,16);
    a=page.take_action();
    CHECK(a.node==7 && a.method.empty() && !a.input);
    events=page.take_events();
    CHECK(events.size()==1 && events[0].first==7 && events[0].second=="click");

    // Enter targets the anchor; the pointer targets its nested span.
    CHECK(page.load_page("<a data-sbl='8' href='/next' target='_blank'><span data-sbl='9' style='display:inline-block;width:120px;height:20px'>Next</span></a>",data,16));
    CHECK(page.focus_next(false));
    page.activate();
    a=page.take_action();
    CHECK(a.href=="/next" && a.target=="_blank" && a.node==8 && !a.input);
    events=page.take_events();
    CHECK(events.size()==1 && events[0].first==8 && events[0].second=="click");
    page.mouse(WM_LBUTTONDOWN,20,10);
    page.mouse(WM_LBUTTONUP,20,10);
    a=page.take_action();
    CHECK(a.href=="/next" && a.target=="_blank" && a.node==9);
    events=page.take_events();
    CHECK(events.size()==1 && events[0].first==9 && events[0].second=="click");

    // Layout discovers uncached imports in order, within the remaining resource budget.
    {
        sbl::PageData imports;
        imports.base=L"https://example.org/page/";
        imports.resource_slots=1;
        sbl::Reader linked;
        linked.resize(520,340);
        const auto html="<style>@import 'first.css'; @import 'first.css#repeat'; @import 'excess.css';</style><p>First</p>";
        CHECK(linked.load_page(html,imports,16));
        CHECK(linked.take_style_requests()==std::vector<std::string>{"https://example.org/page/first.css"});
        CHECK(linked.take_style_requests().empty());
        imports.styles["https://example.org/page/first.css"]={"@import 'second.css';","https://example.org/redirected/start.css"};
        CHECK(linked.load_page(html,imports,16));
        CHECK(linked.take_style_requests()==std::vector<std::string>{"https://example.org/redirected/second.css"});
        imports.styles["https://example.org/redirected/second.css"]={"@import '/page/first.css'; p{height:1400px}",""};
        imports.resource_slots=0;
        CHECK(linked.load_page(html,imports,16));
        CHECK(linked.height()>=1400 && linked.take_style_requests().empty());
    }
    {
        sbl::PageData sheets;
        sheets.styles["both.css"].text="p{height:1520px;background:#138cf1;margin:0}";
        sbl::Reader conditional;
        conditional.resize(520,340);
        CHECK(conditional.load_page("<style>@import 'both.css' print; @import 'both.css' screen;</style><p></p>",sheets,16));
        CHECK(conditional.height()>=1520);
        conditional.paint(dc,{0,0,520,340});
        CHECK(GetPixel(dc,35,125)==RGB(19,140,241));
        CHECK(conditional.take_style_requests().empty());
    }
    // A stylesheet that imports itself terminates, and moving on to another page still imports.
    {
        sbl::PageData looping;
        looping.styles["loop.css"].text="@import 'loop.css'; p { margin:0 }";
        sbl::Reader loop;
        loop.resize(520,340);
        CHECK(loop.load_page("<link rel='stylesheet' href='loop.css'><p>After the loop</p>",looping,16));
        CHECK(loop.height()>0);
        CHECK(loop.load_page("<link rel='stylesheet' href='loop.css'><p>Again</p>",looping,16));
        CHECK(loop.height()>0);
    }

    CHECK(page.load_page("<form data-sbl='3' action='/find'><input name='q' data-sbl='5'><button data-sbl='6'>Go</button></form>",data,16));
    CHECK(page.focus_next(false) && page.editing());
    CHECK(page.character(L'x'));
    // Typing reports the value with its script node, and keeps litehtml's caret and selection.
    a=page.take_action();
    CHECK(a.input && a.node==5 && a.value=="x");
    events=page.take_events();
    CHECK(events.size()==1 && events[0].first==5 && events[0].second=="input");
    CHECK(page.key(VK_LEFT,false,false));
    CHECK(page.editing());
    // A click on the text control reports the typed value as well.
    page.mouse(WM_LBUTTONDOWN,20,10);
    page.mouse(WM_LBUTTONUP,20,10);
    a=page.take_action();
    CHECK(a.input && a.node==5 && a.value=="x");
    events=page.take_events();
    CHECK(events.size()==1 && events[0].first==5 && events[0].second=="click");
    CHECK(page.editing());
    // Enter submits natively once, with the preserved text and no duplicate activation.
    CHECK(page.key(VK_RETURN,false,false));
    a=page.take_action();
    CHECK(a.href=="/find" && a.body=="q=x" && !a.input && a.node==3 && a.submitter==6);
    CHECK(page.take_events().empty());
    CHECK(page.take_action().href.empty());
    CHECK(page.focus_next(false));
    events=page.take_events();
    CHECK(events.size()==1 && events[0].first==5 && events[0].second=="change");
    CHECK(page.focus_next(true) && page.focus_next(false));
    CHECK(page.take_events().empty());
    page.activate();
    a=page.take_action();
    CHECK(a.node==3 && a.body=="q=x" && a.method=="get");
    events=page.take_events();
    CHECK(events.size()==1 && events[0].first==6 && events[0].second=="click");
    CHECK(page.load_page("<form data-sbl='3' action='/finish' method='post'><input name='tag' type='hidden' value='new'>"
                         "<button data-sbl='9' name='action' value='skip'>Skip</button>"
                         "<button data-sbl='6' name='action' value='go'>Go</button></form>",data,16,true));
    CHECK(page.refresh_submission(a) && a.method=="post" && a.href=="/finish" && a.body=="tag=new&action=go");
    CHECK(page.take_events().empty() && page.take_action().method.empty());
    CHECK(page.load_page("<form data-sbl='3'><button data-sbl='9'>Skip</button></form>",data,16,true));
    CHECK(!page.refresh_submission(a));

    CHECK(page.load_page("<input type=checkbox data-sbl='4' value='apple'>",data,16));
    CHECK(page.focus_next(false));
    for (const auto* expected : {"1","0"}) {
        page.activate();
        a=page.take_action();
        events=page.take_events();
        CHECK(a.input && a.node==4 && a.value==expected);
        CHECK(events.size()==3 && events[0].second=="input" && events[1].second=="change" && events[2].second=="click");
    }
    CHECK(page.load_page("<form><select name='food' data-sbl='7'><option>pear</option><option disabled>bean</option><option value='a'>apple</option></select><button>Go</button></form>",data,16));
    CHECK(page.focus_next(false) && page.key(VK_DOWN,false,false));
    a=page.take_action();
    CHECK(a.input && a.node==7 && a.value=="2");
    CHECK(page.take_events().size()==2);
    page.activate();
    POINT origin{}; unsigned node=0;
    const auto menu=page.take_select_menu(origin,node);
    CHECK(menu && node==7 && GetMenuItemCount(menu)==3);
    CHECK((GetMenuState(menu,1,MF_BYPOSITION)&MF_GRAYED) && (GetMenuState(menu,2,MF_BYPOSITION)&MF_CHECKED));
    DestroyMenu(menu);
    page.take_action(); page.take_events();
    CHECK(!page.select_option(node,1) && !page.select_option(99,0));
    CHECK(page.select_option(node,0) && page.take_action().value=="0");
    CHECK(page.select_option(node,2) && page.take_action().value=="2");
    CHECK(page.focus_next(false));
    page.activate();
    CHECK(page.take_action().body=="food=a");

    const std::string fields="<form data-sbl='11'><input name='a' data-sbl='12'><input name='b' data-sbl='13'></form>";
    CHECK(page.load_page(fields,data,16));
    CHECK(page.focus_next(false) && page.character('x') && page.focus_next(false));
    CHECK(page.character('a') && page.character('b') && page.character('c'));
    const auto pending = page.edited_controls();
    CHECK(pending.size()==2 && pending[0].first==12 && pending[0].second=="x" && pending[1].first==13 && pending[1].second=="abc");
    CHECK(page.key(VK_LEFT,false,false) && page.key(VK_LEFT,true,false));
    CHECK(page.load_page("<p>new layout</p>"+fields,data,16,true));
    CHECK(page.editing() && page.take_events().empty());
    CHECK(page.character('z') && page.key(VK_RETURN,false,false));
    CHECK(page.take_action().body=="a=x&b=azc");
    CHECK(page.load_page("<input data-sbl='14' name='b'>",data,16,true));
    CHECK(!page.editing());
    CHECK(page.focus_next(false) && page.character('x'));
    page.accept_script_snapshot();
    CHECK(page.load_page("<input data-sbl='14' name='b' value='formatted'>",data,16,true));
    CHECK(page.character('!') && page.take_action().value=="formatted!");
    page.accept_script_snapshot();
    CHECK(page.character('?'));
    CHECK(page.load_page("<input data-sbl='14' name='b' value='formatted!'>",data,16,true));
    CHECK(page.character('y') && page.take_action().value=="formatted!?y");
    page.accept_script_snapshot();
    CHECK(page.load_page("<input data-sbl='14' name='b' value='formatted!'>",data,16,true));
    CHECK(page.character('z') && page.take_action().value=="formatted!z");
    CHECK(page.load_page("<form data-sbl='20'><button data-sbl='21'><span data-sbl='22' style='display:inline-block;width:80px;height:24px'>Go</span></button></form>",data,16));
    page.mouse(WM_LBUTTONDOWN,20,20);
    page.mouse(WM_LBUTTONUP,20,20);
    a=page.take_action();
    CHECK(a.method=="get" && a.node==20);

    // The short label must fit an icon-sized submit control without changing its form data.
    const std::string compact = "<style>body{margin:0}input{display:block;width:30px;height:34px;"
                                "padding:0;border:0;background:white;color:black;font:16px Arial}</style>"
                                "<form action='/find'><input type=submit name=action ";
    CHECK(page.load_page(compact+"value='Go'></form>",data,16));
    page.paint(dc,{0,0,520,340});
    std::vector<COLORREF> reference;
    int ink=0;
    for (int y=0;y<34;++y) for (int x=0;x<30;++x) {
        reference.push_back(GetPixel(dc,x,y));
        if (GetRValue(reference.back())<128) ++ink;
    }
    CHECK(ink>10);
    CHECK(page.load_page(compact+"value=''></form>",data,16));
    page.paint(dc,{0,0,520,340});
    for (int y=0;y<34;++y) for (int x=0;x<30;++x) CHECK(GetPixel(dc,x,y)==reference[y*30+x]);
    CHECK(page.focus_next(false));
    page.activate();
    CHECK(page.take_action().body=="action=Submit");

    // The image starts at (12,8). Native form coordinates are relative to it, even without script nodes.
    const std::string imageForm = "<style>body{margin:0}form{padding:8px 0 0 12px}"
                                  "input[type=image]{display:block;width:40px;height:24px;margin:0;padding:0;border:0}</style>"
                                  "<form action='/find' ";
    for (bool scripted : {true,false}) {
        CHECK(page.load_page(imageForm+(scripted ? "data-sbl='17'" : "")+"><input type=hidden name=q value=books>"
                             "<input type=image name=spot alt=Find src='red.png' "+(scripted ? "data-sbl='23'" : "")+"></form>",data,16));
        page.paint(dc,{0,0,520,340});
        CHECK(GetPixel(dc,13,9)==RGB(255,0,0) && GetPixel(dc,50,30)==RGB(255,0,0));
        page.mouse(WM_LBUTTONDOWN,29,17);
        page.mouse(WM_LBUTTONUP,29,17);
        a=page.take_action();
        CHECK(a.href=="/find" && a.method=="get");
        CHECK(a.body=="q=books&spot=Find&spot.x=17&spot.y=9");
        events=page.take_events();
        if (scripted) CHECK(events.size()==1 && events[0].first==23 && events[0].second=="click");
        else CHECK(events.empty());
        if (scripted) {
            CHECK(page.load_page("<form data-sbl='17'><input type=hidden name=q value=pages>"
                                 "<input type=image data-sbl='23' name=spot alt=Find src='red.png'></form>",data,16,true));
            CHECK(page.refresh_submission(a) && a.body=="q=pages&spot=Find&spot.x=17&spot.y=9");
        }
    }

    // A decorative texture must leave the default label identical to an explicit Submit.
    CHECK(page.load_page("<style>body{margin:0}input{display:block;width:120px;height:34px;"
                         "margin:0;padding:0;border:0;background:url(stripe.png);color:black;font:16px Arial}</style>"
                         "<input type=submit value='Submit'><input type=submit>",data,16));
    page.paint(dc,{0,0,520,340});
    CHECK(GetPixel(dc,2,36)==RGB(240,240,240) && GetPixel(dc,3,36)==RGB(210,210,210));
    ink=0;
    for (int y=0;y<34;++y) for (int x=0;x<120;++x) {
        const auto pixel=GetPixel(dc,x,y);
        if (GetRValue(pixel)<128) ++ink;
        CHECK(GetPixel(dc,x,y+34)==pixel);
    }
    CHECK(ink>10);
    SelectObject(dc,old); DeleteObject(bmp); DeleteDC(dc);
    CoUninitialize();
}
