// Exercise pinned local framework bundles through Sentinel's page runtime.
#include "document.h"
#include "script.h"
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <stdexcept>

namespace {
using Clock = std::chrono::steady_clock;
std::string read(const std::filesystem::path& path) {
    std::ifstream stream(path, std::ios::binary | std::ios::ate);
    const auto size = stream.tellg();
    if (size <= 0 || static_cast<size_t>(size) > sbl::script_source_limit)
        throw std::runtime_error("Missing or oversized " + path.string());
    std::string bytes(static_cast<size_t>(size), '\0');
    if (!stream.seekg(0).read(bytes.data(), size)) throw std::runtime_error("Read failed");
    return bytes;
}
constexpr auto start = R"JS(
    window.onerror = message => { if (!document.title) document.title = 'Error ' + message; };
    const root = document.getElementById('app');
    function check(ok, label) { if (!ok) throw Error(label); }
    const rows = Array.from({length:100}, (_, i) => i);
    function list(h, flip, click) {
        const items = flip ? rows.slice().reverse() : rows;
        return h('section', null, [h('button',{key:'b',onClick:click},'reorder'),
            h('ul',{key:'u'},items.map(i => h('li',{key:i},'row '+i)))]);
    }
    function verify(flip) {
        const items = root.querySelectorAll('li');
        check(items.length === 100,'row count '+items.length);
        for (let i = 0; i < items.length; ++i)
            check(items[i].textContent === 'row '+(flip ? 99-i : i),'row '+i);
        return items[flip ? 99 : 0];
    }
    function finish() {
        check(!root.querySelector('li'),'unmount');
        if (!document.title) document.title = 'ok';
    }
)JS";
constexpr auto react = R"JS(
    function App() {
        const [flip, setFlip] = React.useState(false);
        return list(React.createElement,flip,() => setFlip(true));
    }
    const app = ReactDOM.createRoot(root);
    ReactDOM.flushSync(() => app.render(React.createElement(App)));
    const item = verify(false);
    ReactDOM.flushSync(() => root.querySelector('button').click());
    check(verify(true) === item,'keyed reuse');
    app.unmount();
    finish();
)JS";
constexpr auto vue = R"JS(
    const flip = Vue.ref(false);
    const app = Vue.createApp({ render() { return list(Vue.h,flip.value,() => flip.value = true); } });
    app.mount(root);
    const item = verify(false);
    root.querySelector('button').click();
    Vue.nextTick(() => {
        check(verify(true) === item,'keyed reuse');
        app.unmount();
        finish();
    }).catch(e => document.title = 'Error '+e.message);
)JS";
constexpr auto jquery = R"JS(
    const $app = jQuery(root);
    const scriptCount = document.scripts.length;
    jQuery.globalEval('var injectedByJQuery = 0');
    for (let i = 0; i < 160; ++i) jQuery.globalEval('++injectedByJQuery');
    check(window.injectedByJQuery === 160 && document.scripts.length === scriptCount,'globalEval');
    $app.append('<button>reorder</button><ul></ul>');
    const listNode = $app.find('ul');
    for (const i of rows) listNode.append(jQuery('<li>').text('row '+i));
    const item = verify(false);
    $app.on('click','button',() => { listNode.append(listNode.children().get().reverse()); });
    root.querySelector('button').click();
    check(verify(true) === item,'node reuse');
    $app.empty();
    finish();
)JS";
constexpr auto lodash = R"JS(
    const button = document.createElement('button'), ul = document.createElement('ul');
    root.append(button,ul);
    _.forEach(_.map(_.range(100), i => 'row '+i), text => ul.appendChild(document.createElement('li')).textContent = text);
    const item = verify(false);
    button.onclick = () => ul.replaceChildren(..._.reverse(Array.from(ul.children)));
    button.click();
    check(verify(true) === item,'node reuse');
    root.replaceChildren();
    finish();
)JS";
}
int wmain(int argc, wchar_t** argv) try {
    if (argc != 2) throw std::runtime_error("Usage: framework_bench DIRECTORY");
    const std::filesystem::path folder(argv[1]);
    const auto doc = sbl::parse_document("<!doctype html><div id=app></div><script>0</script>");
    unsigned failed = 0;
    for (const auto& [name,program] : {std::pair{"react",react}, {"vue",vue}, {"jquery",jquery}, {"lodash",lodash}}) {
        std::vector<std::string> scripts{start, read(folder / (std::string(name)+".js"))};
        if (program == react) scripts.push_back(read(folder / "react-dom.js"));
        scripts.emplace_back(program);
        sbl::Script page;
        const auto begin = Clock::now();
        auto u = page.start("https://example.test/", "", doc.nodes, std::move(scripts));
        while (page.starting()) u = page.tick();
        const double ms = std::chrono::duration<double,std::milli>(Clock::now()-begin).count();
        const auto sample = page.heap_sample();
        if (u.interrupted || u.title != "ok" || u.html.empty() || !sample) ++failed;
        std::printf("%s result=%s interrupted=%d html=%zu elapsed_ms=%.2f js_bytes=%zu\n", name, u.title.c_str(),
                    u.interrupted, u.html.size(), ms, sample ? sample->allocated : 0);
    }
    return failed ? 1 : 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "%s\n", e.what());
    return 1;
}
