#include "check.h"
#include "document.h"
#include "navigation.h"
#include "script.h"

namespace {
using namespace sbl;
constexpr auto url = "https://example.org/app/page.html";
const auto address = wide(url);

void resolve_imports() {
    auto doc = parse_document(R"HTML(
        <script type=importmap>{"imports":{"early":"./early.js"}}</script>
        <base href="/assets/">
        <script type=importmap src="ignored.json">{"imports":{"external":"./x.js"}}</script>
        <script type=importmap>{"imports":{"partial":"./x.js"},"scopes":[]}</script>
        <script type=" IMPORTMAP ">{"imports":{
            "early":"./wrong.js", "pkg/":"./lib/", "pkg/x/":"../x/", "pkg/x/a":"./override.js",
            "./old.js":"./new.js", "/old/":"./dir/", "blocked":null, "/disabled.js":false,
            "bad/":"./bad", "elsewhere":"https://other.test/x.js", "unsafe":"data:text/plain,hello",
            "empty":"", "__proto__":"./proto.js", "scoped":"./global.js", "#local":"./local.js#frag",
            "malformed":"1://invalid", "upper":"HtTpS://example.org/test.js"},
            "scopes":{"/feature/":{"scoped":"./feature.js","other":"./a.js"},
                      "/feature/nested/":{"other":null},"/feature/file.js":{"scoped":"./one.js"}}}</script>
        <script type=module>0</script>
        <script type=importmap>{"imports":{"late":"./late.js"}}</script>)HTML");
    CHECK(doc.resources.size() == 1 && doc.import_maps.size() == 3);
    CHECK(doc.dom_sources.size() == 3 && doc.nodes.find("./early.js") == doc.nodes.npos);
    auto map = read_import_maps(doc,address);
    CHECK(map);
    const auto resolve = [&](std::string_view specifier, std::wstring_view base = address) {
        return module_url(address,base,specifier,map.get());
    };
    CHECK(resolve("early") == "https://example.org/app/early.js");
    CHECK(resolve("pkg/c.js") == "https://example.org/assets/lib/c.js");
    CHECK(resolve("upper") == "https://example.org/test.js" && resolve("malformed").empty());
    CHECK(resolve("pkg/file%2ejs?q=%2E") == "https://example.org/assets/lib/file%2ejs?q=%2E");
    CHECK(resolve("pkg/%2e/ok/%2e%2E/file.js") == "https://example.org/assets/lib/file.js");
    CHECK(resolve("pkg/%2e%2E/escape.js").empty());
    CHECK(resolve("./sub/%2E./entry.js") == "https://example.org/app/entry.js");
    CHECK(resolve("pkg/x/a") == "https://example.org/assets/override.js");
    CHECK(resolve("pkg/x/b.js") == "https://example.org/x/b.js");
    CHECK(resolve("../assets/old.js") == "https://example.org/assets/new.js");
    CHECK(resolve("/old/a.js") == "https://example.org/assets/dir/a.js");
    CHECK(resolve("#local") == "https://example.org/assets/local.js");
    CHECK(resolve("__proto__") == "https://example.org/assets/proto.js");
    CHECK(resolve("scoped") == "https://example.org/assets/global.js");
    CHECK(resolve("scoped",L"https://example.org/feature/file.js") == "https://example.org/assets/one.js");
    CHECK(resolve("scoped",L"https://example.org/feature/nested/a.js") == "https://example.org/assets/feature.js");
    CHECK(resolve("other",L"https://example.org/feature/nested/a.js").empty());
    CHECK(resolve("other",L"https://example.org/feature/script.js") == "https://example.org/assets/a.js");
    for (const auto key : {"pkg/../escape.js","pkg/%2e./escape.js","pkg/x/../outside.js","bad/a.js","blocked",
                           "/disabled.js","unsafe","late","external","empty","partial","unmapped"})
        CHECK(resolve(key).empty());
    auto deps = module_imports("import 'pkg/c.js'; export * from 'pkg/x/a'; import '/assets/lib/c.js';",
                               address,address,{},map.get());
    CHECK(deps && deps->size() == 2 && deps->front().url == resolve("pkg/c.js") && deps->back().url == resolve("pkg/x/a"));
    CHECK(!module_imports("import 'early'; import '/disabled.js';",address,address,{},map.get()));
    CHECK(resolve("elsewhere") == "https://other.test/x.js");
    const auto remote = module_imports("import 'elsewhere'",address,address,{},map.get());
    CHECK(remote && remote->size() == 1 && remote->front().url == resolve("elsewhere"));
    CHECK(module_url(address,address,"http://other.test/x.js",map.get()).empty());
    CHECK(!module_imports("import 'early'",address,address));
    CHECK(!module_url(address,address,std::string("early\0bad",9),map.get()).size());
}

void map_limits() {
    CHECK(!add_import_map({},"{",address));
    CHECK(!add_import_map({},"null",address));
    CHECK(!add_import_map({},"[]",address));
    CHECK(!add_import_map({},R"({"scopes":{"./":null}})",address));
    auto long_scope = add_import_map({},R"({"scopes":{")" + std::string(8193,'x') +
        R"(":{"value":"./bad.js"},"":{"exact":"./ok.js"}}})",address);
    CHECK(long_scope && module_url(address,address,"value",long_scope.get()).empty());
    CHECK(module_url(address,address,"exact",long_scope.get()) == "https://example.org/app/ok.js");
    CHECK(!add_import_map({},std::string(import_map_bytes,' ') + "{}",address));
    const auto full = add_import_map({},std::string(import_map_bytes-2,' ') + "{}",address);
    CHECK(full && !add_import_map(full,"{}",address));
    std::stop_source stopped;
    stopped.request_stop();
    CHECK(!add_import_map({},"{}",address,stopped.get_token()));
    std::string text = R"({"imports":{)";
    for (int i = 0; i < 512; ++i) {
        if (i) text += ',';
        text += '"' + std::to_string(i) + "\":\"./ok.js\"";
    }
    auto many = add_import_map({},text + "}}",address);
    CHECK(many && !add_import_map(many,R"({"imports":{"more":"./x.js"}})",address));
    CHECK(!add_import_map({},text + "}}",L"https://example.org/" + std::wstring(1024,L'x') + L"/"));
    std::string html;
    for (unsigned i = 0; i <= import_map_count; ++i) html += "<script type=importmap>{}</script>";
    CHECK(parse_document(html).nodes.empty());
    auto doc = parse_document(html + "<script>0</script>");
    CHECK(doc.import_maps.size() == import_map_count && !read_import_maps(doc,address,stopped.get_token()));
    CHECK(!add_import_map(read_import_maps(doc,address),"{}",address));
}

void runtime() {
    auto doc = parse_document(R"HTML(<script type=importmap id=map>{"imports":{"value":"./number.js",
        "alias":"./number.js","asset/":"../img/","deny":null},
        "scopes":{"/dist/":{"value":"./special.js"}}}</script><script id=main>0</script>
        <script type=module src="go.js"></script>)HTML");
    const auto map = read_import_maps(doc,address);
    Script page;
    auto u = page.start(url,"",std::move(doc.nodes),{R"JS(
        if (document.currentScript.id === 'main' && JSON.parse(document.getElementById('map').text).imports.value === './number.js')
            document.title = 'classic';
        window.runs = 0;
    )JS"},{},{},{},{
        {"https://example.org/app/go.js",R"JS(
            import {n} from 'value'; import {n as a} from 'alias';
            const resolve = import.meta.resolve;
            import.meta.url = 'bad';
            let blocked = 0;
            for (const spec of ['deny','unmapped','http://other.test/x.js','asset/../x.js']) {
                try { resolve(spec); } catch(e) { if(e instanceof TypeError) ++blocked; }
            }
            if (resolve('value').endsWith('/app/special.js') && resolve('./b.js#id').endsWith('/dist/b.js#id') &&
                resolve('asset/a.png').endsWith('/img/a.png') && resolve('//other.test/x.js') === 'https://other.test/x.js' && blocked === 4)
                document.title += ':' + (n+a);
            setTimeout(async () => { const m = await import('alias'); document.title += ':' + m.n + ':' + runs; },0);
        )JS","https://example.org/dist/final.js"},
        {"https://example.org/app/special.js","export const n = 40"},
        {"https://example.org/app/number.js","++runs; export const n = 2"}
    },{"https://example.org/app/go.js"},true,&doc,{},map);
    while (page.starting()) u = page.tick();
    CHECK(!u.interrupted && u.title == "classic:42" && u.modules.empty());
    u = page.tick();
    CHECK(!u.interrupted && u.title == "classic:42:2:1" && u.modules.empty());
    auto fresh = parse_document("<body><script>0</script></body>");
    u = page.start(url,"",std::move(fresh.nodes),{R"JS(
        const add = text => {
            const el = document.createElement('script'); el.type = 'importmap'; el.text = text;
            el.onerror = () => document.title += 'E'; document.body.append(el);
        };
        add('{"imports":{"pkg/":"/dist/"}}');
        import('value').catch(() => document.title += 'fresh');
        import('pkg/start.js').then(m => document.title += m.n);
        setTimeout(() => add('{"imports":{"pkg/":"/changed/"}}'),0);
    )JS"},{},{},{},{},{},true,&fresh);
    while (page.starting()) u = page.tick();
    CHECK(!u.interrupted && u.title == "fresh" && u.import_map && u.modules.size() == 1);
    CHECK(u.modules[0].target.url == "https://example.org/dist/start.js");
    const std::string code = "export {n} from 'pkg/value.js'";
    auto deps = module_imports(code,address,wide(u.modules[0].target.url),{},u.import_map.get());
    CHECK(deps && deps->size() == 1);
    u = page.module_response({u.modules[0].target.url,code},std::move(deps));
    CHECK(u.modules.size() == 1 && u.modules[0].target.url == "https://example.org/dist/value.js");
    u = page.module_response({u.modules[0].target.url,"export const n = 42"},sbl::ModuleImports{});
    CHECK(u.title == "fresh42");
    for (int i = 0; i < 3 && u.next_ms >= 0; ++i) u = page.tick();
    CHECK(u.title == "fresh42E" && !u.interrupted);
}
}

int main() {
    resolve_imports();
    map_limits();
    runtime();
}
