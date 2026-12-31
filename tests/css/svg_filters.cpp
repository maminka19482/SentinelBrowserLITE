#include "fixture.h"
#include "document.h"

CSS_TEST(svg_filters) {
    const auto result = css_script(R"JS(
      try {
        for (const [name,ok,bad] of [
          ['flood-color','currentColor','none'], ['flood-color','#1f4','url(#paint)'],
          ['flood-opacity','40%','2px'], ['flood-opacity','.35','blue'],
          ['lighting-color','rgb(255,0,0)','url(#paint)']
        ]) if (!CSS.supports(name,ok) || CSS.supports(name,bad)) throw Error(name+' '+ok+' '+bad);
        document.title = 'ok';
      } catch(e) { document.title = String(e); }
    )JS");
    if (result.title != "ok") std::fprintf(stderr,"%s\n",result.title.c_str());
    CHECK(result.title == "ok");

    CssPage page;
    const auto render = [&](const std::string& primitive, const std::string& attr="", const std::string& css="") {
        page.data = {};
        page.load("<!doctype html><style>body{margin:0;background:white;color:blue}svg{display:block}</style>"
            "<svg viewBox='0 0 48 40'><defs><style>" + css + "</style><filter id='f' " + attr + ">" + primitive +
            "</filter></defs><rect x='8' y='8' width='32' height='24' fill='red' filter='url(#f)'/>"
            "<rect width='4' height='4' fill='lime'/></svg>");
        page.paint();
        CHECK(page.pixel(2,2) == RGB(0,255,0));
    };
    const auto red = RGB(255,0,0), blue = RGB(0,0,255), green = RGB(0,255,0), white = RGB(255,255,255);
    render("<feFlood flood-color='lime'/>");
    CHECK(page.pixel(20,20) == green && page.pixel(6,20) == green && page.pixel(2,20) == white);
    render("<feFlood class='a' flood-color='red' style='flood-color:blue'/>","",".a{flood-color:lime !important}");
    CHECK(page.pixel(20,20) == green);
    render("<feFlood flood-color='#00f' style='flood-color:bogus;flood-opacity:50%;flood-opacity:2px'/>");
    const auto half = page.pixel(20,20);
    CHECK(GetBValue(half) == 255 && GetRValue(half)>=126 && GetRValue(half)<=129 && GetGValue(half)==GetRValue(half));
    render("<feFlood flood-color='rgb(100% 0% 0% / 50%)' flood-opacity='.5'/>");
    const auto quarter = page.pixel(20,20);
    CHECK(GetRValue(quarter)==255 && GetBValue(quarter)>=190 && GetBValue(quarter)<=193);
    render("<feFlood flood-color='currentColor' x='16' width='12'/>","filterUnits='userSpaceOnUse' x='0' y='0' width='48' height='40'");
    CHECK(page.pixel(20,20) == blue && page.pixel(12,20) == white && page.pixel(30,20) == white);
    render("<feFlood flood-color='currentColor' result='paint'/><feComposite in='paint' in2='SourceAlpha' operator='in'/>","color='lime'");
    CHECK(page.pixel(20,20) == green && page.pixel(6,20) == white);
    render("<feDiffuseLighting lighting-color='blue' style='lighting-color:hsl(120 100% 50%)'>"
           "<feDistantLight elevation='90'/></feDiffuseLighting>");
    CHECK(page.pixel(20,20) == green);
    render("<feSpecularLighting specularExponent='8' lighting-color='#00f'><feDistantLight elevation='90'/></feSpecularLighting>");
    CHECK(page.pixel(20,20) == blue);
    render("<feDiffuseLighting lighting-color='lime'><fePointLight x='24' y='20' z='10'/></feDiffuseLighting>");
    CHECK(GetGValue(page.pixel(24,20))>250 && GetGValue(page.pixel(12,20))<220);
    render("<feDiffuseLighting lighting-color='lime'><feSpotLight x='24' y='20' z='10' pointsAtX='24' pointsAtY='20' "
           "limitingConeAngle='20'/></feDiffuseLighting>");
    CHECK(GetGValue(page.pixel(24,20))>250 && page.pixel(12,20) == RGB(0,0,0));
    render("<feSpecularLighting specularExponent='0'><feDistantLight elevation='90'/></feSpecularLighting>");
    CHECK(page.pixel(20,20) == red);
    render("<feFlood flood-color='blue'/><feComposite in2='SourceAlpha' operator='over'/>");
    CHECK(page.pixel(20,20) == red);
    CHECK(sbl::parse_document("<svg><filter><fePointLight/></filter></svg>").inline_images.empty());
    page.data = {};
    page.load("<!doctype html><style>body{margin:0;background:white}svg{display:block}"
              "svg feFlood.tint{flood-color:lime!important;flood-opacity:50%}"
              "</style><svg viewBox='0 0 48 40'><defs><filter id='tint'>"
              "<feFlood class='tint' style='flood-color:red'/></filter></defs>"
              "<rect width='48' height='40' filter='url(#tint)'/></svg>");
    page.paint();
    const auto tinted = page.pixel(20,20);
    CHECK(GetGValue(tinted)==255 && GetRValue(tinted)>=126 && GetRValue(tinted)<=129 && GetBValue(tinted)==GetRValue(tinted));
    CHECK(page.reader.take_image_requests().empty());
}
