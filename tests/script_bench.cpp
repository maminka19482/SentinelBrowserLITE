// Offline classic-script replay or compile-only module discovery.
#include "snapshot.h"
#include "script.h"
#include <quickjs.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <malloc.h>
#include <string_view>

namespace {
// Count arena backing blocks and large allocations at the same CRT boundary
// as JS_NewRuntime. Keep instrumentation out of the timing runs.
struct CompilerMemory {
    size_t live = 0, peak = 0, growth = 0;
    static size_t size(const void* p) { return p ? _msize(const_cast<void*>(p)) : 0; }
    static void* record(void* data, void* p, size_t prior = 0) {
        if (!p) return nullptr;
        auto& m = *static_cast<CompilerMemory*>(data);
        const auto bytes = size(p);
        if (bytes > prior) m.growth += bytes - prior;
        m.live = m.live - prior + bytes;
        m.peak = std::max(m.peak, m.live);
        return p;
    }
    static void release(void* data, void* p) {
        static_cast<CompilerMemory*>(data)->live -= size(p);
        std::free(p);
    }
    static void* resize(void* data, void* p, size_t bytes) {
        if (!bytes) { release(data, p); return nullptr; }
        const auto prior = size(p);
        return record(data, std::realloc(p, bytes), prior);
    }
};

bool compiler_memory(const char* name, const std::string& source, size_t heap_mb = 12) {
    static const JSMallocFunctions allocator = {
        [](void* data, size_t count, size_t bytes) { return CompilerMemory::record(data, std::calloc(count, bytes)); },
        [](void* data, size_t bytes) { return CompilerMemory::record(data, std::malloc(bytes)); },
        CompilerMemory::release, CompilerMemory::resize, CompilerMemory::size
    };
    CompilerMemory m;
    std::unique_ptr<JSRuntime, decltype(&JS_FreeRuntime)> rt(JS_NewRuntime2(&allocator, &m), JS_FreeRuntime);
    if (!rt) throw std::runtime_error("Runtime creation failed");
    JS_SetMemoryLimit(rt.get(), heap_mb * 1024 * 1024);
    JS_SetMaxStackSize(rt.get(), 512u * 1024);
    std::unique_ptr<JSContext, decltype(&JS_FreeContext)> ctx(JS_NewContext(rt.get()), JS_FreeContext);
    if (!ctx) throw std::runtime_error("Context creation failed");
    const auto base = m.live;
    m.peak = base;
    m.growth = 0;
    const auto begin = snapshot::Clock::now();
    auto code = JS_Eval(ctx.get(), source.c_str(), source.size(), "bench.js",
                        JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
    const auto ms = snapshot::elapsed(begin);
    const bool ok = !JS_IsException(code);
    std::printf("compile=%s bytes=%zu baseline_bytes=%zu peak_delta=%zu retained_delta=%zu growth_bytes=%zu "
                "heap_mib=%zu ms=%.2f success=%d\n",
                name, source.size(), base, m.peak - base, m.live - base, m.growth, heap_mb, ms, ok);
    if (!ok) JS_FreeValue(ctx.get(), JS_GetException(ctx.get()));
    JS_FreeValue(ctx.get(), code);
    ctx.reset();
    rt.reset();
    if (m.live) throw std::runtime_error("QuickJS did not release all backing blocks");
    return ok;
}

void compile_scripts(const char* name, const std::string& source, unsigned iterations) {
    using namespace snapshot;
    std::unique_ptr<JSRuntime, decltype(&JS_FreeRuntime)> rt(JS_NewRuntime(), JS_FreeRuntime);
    if (!rt) throw std::runtime_error("Runtime creation failed");
    JS_SetMemoryLimit(rt.get(), 12u * 1024 * 1024);
    JS_SetMaxStackSize(rt.get(), 512u * 1024);
    std::unique_ptr<JSContext, decltype(&JS_FreeContext)> ctx(JS_NewContext(rt.get()), JS_FreeContext);
    if (!ctx) throw std::runtime_error("Context creation failed");
    const auto begin = Clock::now();
    for (unsigned i = 0; i < iterations; ++i) {
        auto compiled = JS_Eval(ctx.get(), source.c_str(), source.size(), "bench.js",
                                JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
        if (JS_IsException(compiled)) throw std::runtime_error("Compilation failed");
        JS_FreeValue(ctx.get(), compiled);
    }
    const auto ms = elapsed(begin);
    std::printf("compile=%s bytes=%zu compilations=%u us_per_compile=%.2f peak_ws_mb=%.2f\n",
                name, source.size(), iterations, ms * 1000 / iterations, memory().PeakWorkingSetSize / 1e6);
}

void module_scans(const char* name, const std::string& source, unsigned iterations) {
    using namespace snapshot;
    const auto begin = Clock::now();
    for (unsigned i = 0; i < iterations; ++i) {
        auto imports = sbl::module_imports(source, L"https://example.org/", L"https://example.org/app/main.js");
        if (!imports || imports->size() != 2 || imports->front().url != "https://example.org/app/data.js" ||
            imports->back().url != "https://example.org/shared.js") throw std::runtime_error("Module scan failed");
    }
    const auto ms = elapsed(begin);
    std::printf("module=%s bytes=%zu scans=%u us_per_scan=%.2f peak_ws_mb=%.2f\n",
                name,source.size(),iterations,ms*1000/iterations,memory().PeakWorkingSetSize/1e6);
}
}

int wmain(int argc, wchar_t** argv) try {
    using namespace snapshot;
    if (argc == 2 && std::wstring_view(argv[1]) == L"--compiler-memory") {
        std::string body;
        for (unsigned i = 0; i < 30000; ++i) body += "x+=n;";
        if (!compiler_memory("ordinary", "function run(x,n){" + body + "return x;}") ||
            !compiler_memory("finally", "function run(x,n){try{" + body + "}finally{x++}return x;}") ||
            !compiler_memory("iterator", "function run(x,ns){for(const n of ns){" + body + "}return x;}")) return 1;
        // Sibling bodies stay live together until the enclosing function
        // finishes parsing. Vary the sizes across buffer growth boundaries.
        std::string siblings = "(function bundle(n){return [";
        for (unsigned i = 0; i < 2500; ++i) {
            siblings += "function(x){";
            siblings.append(body, 0, 5 * (24 + i % 48));
            siblings += "return x},";
        }
        siblings += "]})";
        if (!compiler_memory("siblings", siblings)) return 1;
        std::string descriptors = "(function(){const f=[";
        for (unsigned i = 0; i < 16000; ++i)
            descriptors += "function(a){return late+a+" + std::to_string(i) + "},";
        descriptors += "];var late=40;return f[15999](2)})()";
        return compiler_memory("descriptors", descriptors) ? 0 : 1;
    }
    if (argc == 3 && std::wstring_view(argv[1]) == L"--compile-file") {
        // Compare the ordinary heap with a diagnostic ceiling in an isolated
        // compiler. Never execute the input or change the browser's limits.
        const auto source = read_file(argv[2], sbl::document_limit);
        if (compiler_memory("file", source)) return 0;
        compiler_memory("diagnostic", source, 96);
        return 1;
    }
    if (argc == 2 && std::wstring_view(argv[1]) == L"--compiler") {
        std::string branches = "function run(n){let x=0;\n";
        std::string declarations;
        for (unsigned i = 1; i <= 4000; ++i) {
            branches += "if(n===" + std::to_string(i) + "){x++;x++;x++;x++;x++;x++;}\n";
            declarations += "const v" + std::to_string(i) + "=" + std::to_string(i) + ";\n";
            if (i == 1000 || i == 4000) {
                compile_scripts("branches", branches + "return x;}", i == 1000 ? 25 : 5);
                compile_scripts("declarations", declarations, i == 1000 ? 25 : 5);
            }
        }
        return 0;
    }
    if (argc == 2 && std::wstring_view(argv[1]) == L"--modules") {
        std::string source = "import {data} from './data.js';export * from '../shared.js';"
                             "export const ready=await Promise.resolve(data?.ready??false);";
        module_scans("small",source,1000);
        for (unsigned i = 0; i < 2400; ++i)
            source += "function f" + std::to_string(i) + "(a){return a?.value??(data[0]+42n)}\n";
        module_scans("large",source,40);
        return 0;
    }
    const bool stages = argc == 3 && std::wstring_view(argv[2]) == L"--stages";
    if (argc != 2 && !stages) throw std::runtime_error("Usage: script_bench SNAPSHOT_DIRECTORY [--stages] | --modules | --compiler | --compiler-memory | --compile-file FILE");
    auto previous = Clock::now();
    const auto mark = [&](const char* stage) {
        if (!stages) return;
        const auto ms = elapsed(previous);
        const auto p = memory();
        std::printf("stage=%s ms=%.2f ws_mb=%.2f private_mb=%.2f peak_ws_mb=%.2f\n", stage, ms,
                    p.WorkingSetSize/1e6, p.PrivateUsage/1e6, p.PeakWorkingSetSize/1e6);
        previous = Clock::now();
    };
    const std::filesystem::path folder(argv[1]);
    Page input(folder);
    mark("parse");
    auto& doc = input.doc;
    if (doc.nodes.empty()) throw std::runtime_error("Snapshot has no scripted document");
    std::ifstream map(folder / "map");
    const bool remap = map.is_open();
    std::vector<std::string> code, urls;
    unsigned external = 0, missing = 0, modules = 0;
    for (auto& res : doc.resources) {
        if (res.kind == sbl::Resource::Inline) {
            code.push_back(std::move(res.value));
            urls.push_back(sbl::utf8(input.data.base));
        } else if (res.kind == sbl::Resource::ScriptFile) {
            unsigned index = external++;
            if (remap && !(map >> index)) throw std::runtime_error("Invalid script map");
            const auto file = folder / (std::to_string(index) + ".js");
            urls.push_back(input.data.resource_key(res.value));
            if (std::filesystem::exists(file)) code.push_back(read_file(file, sbl::script_source_limit));
            else { code.emplace_back(); ++missing; }
        } else if (res.kind == sbl::Resource::Module || res.kind == sbl::Resource::ModuleFile) ++modules;
    }
    const auto count = code.size();
    mark("sources");
    sbl::Reader view;
    view.resize(width, height);
    if (!view.load_page(doc.markup, input.data, 16)) throw std::runtime_error("Page load failed");
    mark("layout");
    sbl::Script page(std::make_shared<sbl::SiteData>(), {}, &view, &input.data.resource_slots,
                     sbl::Script::Scheduling::Interactive);
    auto start = Clock::now();
    auto u = page.start(input.url, doc.title, std::move(doc.nodes), std::move(code), {width, height, 96},
                        {}, {}, {}, {}, true, &doc, std::move(urls),sbl::read_import_maps(doc,input.data.document_url));
    double longest = elapsed(start);
    unsigned turns = 1;
    while (page.starting()) {
        const auto now = Clock::now();
        u = page.tick();
        longest = std::max(longest, elapsed(now));
        ++turns;
    }
    const double startup = elapsed(start);
    mark("startup");
    std::printf("scripts=%zu missing_js=%u missing_css=%d skipped_modules=%u fetches=%zu imports=%zu inserted_scripts=%zu "
                "turns=%u longest_ms=%.2f startup_ms=%.2f stop=%u output_bytes=%zu\n",
                count, missing, input.missing_css, modules, u.fetches.size(), u.modules.size(), u.scripts.size(), turns,
                longest, startup, static_cast<unsigned>(u.stop), u.html.size());
    const auto sample = page.heap_sample();
    if (u.interrupted || !sample) throw std::runtime_error("Script startup failed");
    const bool changed = doc.replace_markup(std::move(u.html), u.source_offsets);
    mark("snapshot");
    if (changed) {
        view.accept_script_snapshot();
        if (!view.load_page(doc.markup, input.data, 16, true)) throw std::runtime_error("Updated layout failed");
        mark("relayout");
    }
    const auto p = memory();
    std::printf("js_bytes=%zu objects_bytes=%zu properties_bytes=%zu strings_bytes=%zu code_bytes=%zu "
                "reflow=%d height=%d ws_mb=%.2f private_mb=%.2f peak_ws_mb=%.2f\n",
                sample->allocated, sample->objects, sample->properties, sample->strings, sample->bytecode,
                changed, view.height(), p.WorkingSetSize/1e6, p.PrivateUsage/1e6, p.PeakWorkingSetSize/1e6);
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "%s\n", e.what());
    return 1;
}
