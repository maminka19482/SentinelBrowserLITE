// Build-time only. Feed QuickJS the trusted, bundled programs and embed
// the resulting bytecode in script.lib. Never accept paths to page scripts.
#include <quickjs.h>
#include <cstdio>
#include <fstream>
#include <string_view>

namespace {
constexpr std::string_view dom_source =
#include "dom.inc"
    ;
constexpr std::string_view animations_source =
#include "animations.inc"
    ;
constexpr std::string_view view_source =
#include "view_transitions.inc"
    ;
constexpr std::string_view storage_source =
#include "site_data.inc"
    ;
constexpr std::string_view typed_source =
#include "typed_om.inc"
    ;
constexpr std::string_view fetch_source =
#include "fetch.inc"
    ;
constexpr std::string_view intl_source =
#include "intl.inc"
    ;
constexpr std::string_view fonts_source =
#include "font_loading.inc"
    ;
constexpr std::string_view messaging_source =
#include "messaging.inc"
    ;
constexpr std::string_view forms_source =
#include "form_data.inc"
    ;
constexpr std::string_view xhr_source =
#include "xhr.inc"
    ;
constexpr std::string_view dataset_source =
#include "dataset.inc"
    ;
constexpr std::string_view intersections_source =
#include "intersections.inc"
    ;
constexpr std::string_view traversal_source =
#include "traversal.inc"
    ;
constexpr std::string_view script_elements_source =
#include "script_elements.inc"
    ;

bool compile(JSContext* ctx, std::ostream& output, const char* name, std::string_view source) {
    JSValue code = JS_Eval(ctx, source.data(), source.size(), name, JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
    size_t size = 0;
    auto* bytes = JS_IsException(code) ? nullptr : JS_WriteObject(ctx, &size, code,
        JS_WRITE_OBJ_BYTECODE | JS_WRITE_OBJ_STRIP_SOURCE | JS_WRITE_OBJ_STRIP_DEBUG);
    JS_FreeValue(ctx, code);
    if (!bytes) {
        JSValue error = JS_GetException(ctx);
        const char* message = JS_ToCString(ctx, error);
        std::fprintf(stderr, "%s: %s\n", name, message ? message : "cannot compile bridge");
        JS_FreeCString(ctx, message);
        JS_FreeValue(ctx, error);
        return false;
    }
    output << "constexpr unsigned char " << name << "[] = {";
    for (size_t i = 0; i < size; ++i) {
        if (i % 32 == 0) output.put('\n');
        output << unsigned(bytes[i]) << ',';
    }
    output << "\n};\n";
    js_free(ctx, bytes);
    return output.good();
}
}

int main(int argc, char** argv) {
    if (argc != 2) return 1;
    std::ofstream output(argv[1], std::ios::binary);
    if (!output) return 1;
    auto* rt = JS_NewRuntime();
    if (!rt) return 1;
    auto* ctx = JS_NewContext(rt);
    const bool ok = ctx && compile(ctx, output, "dom_script", dom_source) &&
                    compile(ctx, output, "storage_script", storage_source) &&
                    compile(ctx, output, "animations_script", animations_source) &&
                    compile(ctx, output, "view_script", view_source) &&
                    compile(ctx, output, "typed_script", typed_source) &&
                    compile(ctx, output, "fetch_script", fetch_source) &&
                    compile(ctx, output, "intl_script", intl_source) &&
                    compile(ctx, output, "fonts_script", fonts_source) &&
                    compile(ctx, output, "messaging_script", messaging_source) &&
                    compile(ctx, output, "forms_script", forms_source) &&
                    compile(ctx, output, "xhr_script", xhr_source) &&
                    compile(ctx, output, "dataset_script", dataset_source) &&
                    compile(ctx, output, "intersections_script", intersections_source) &&
                    compile(ctx, output, "traversal_script", traversal_source) &&
                    compile(ctx, output, "script_elements_script", script_elements_source);
    if (ctx) JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    output.close();
    return ok && output.good() ? 0 : 1;
}
