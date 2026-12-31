#include "fetch.h"
#include "navigation.h"
#include <windows.h>
#include <objbase.h>
#define Z_SOLO
#include <zlib.h>
#include <algorithm>
#include <cstdint>
#include <limits>
#include <memory>

namespace sbl {
namespace {
// The bridge receives a Uint8Array *view*. Neither a sliced view's backing
// buffer nor a C string has the right boundaries for an arbitrary payload.
JSValue decode(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    if (!argc) return JS_ThrowTypeError(ctx, "Expected bytes");
    size_t len = 0;
    auto* bytes = JS_GetUint8Array(ctx, &len, argv[0]);
    if (!bytes) return JS_EXCEPTION;
    if (!(argc > 1 && JS_ToBool(ctx, argv[1]) > 0) && len >= 3 &&
        bytes[0] == 0xef && bytes[1] == 0xbb && bytes[2] == 0xbf) { bytes += 3; len -= 3; }
    if (len == 0) return JS_NewString(ctx, "");
    if (len > std::numeric_limits<int>::max()) return JS_ThrowRangeError(ctx, "Text limit");
    const auto* data = reinterpret_cast<const char*>(bytes);
    const DWORD flags = argc > 2 && JS_ToBool(ctx, argv[2]) > 0 ? MB_ERR_INVALID_CHARS : 0;
    // Windows rejects invalid UTF-8 in fatal mode and replaces malformed
    // sequences otherwise. Use explicit lengths to preserve embedded NULs.
    const int count = MultiByteToWideChar(CP_UTF8, flags, data, int(len), nullptr, 0);
    if (!count) return JS_ThrowTypeError(ctx, "Invalid UTF-8");
    // Avoid the temporary wide buffer on the usual ASCII path.
    if (count == int(len) && std::all_of(bytes, bytes + len, [](unsigned char c) { return c < 128; }))
        return JS_NewStringLen(ctx, data, len);
    auto* chars = static_cast<wchar_t*>(js_malloc(ctx, sizeof(wchar_t) * count));
    if (!chars) return JS_EXCEPTION;
    const bool ok = MultiByteToWideChar(CP_UTF8, flags, data, int(len), chars, count) == count;
    JSValue result = ok ? JS_NewStringUTF16(ctx, reinterpret_cast<const uint16_t*>(chars), count) :
                          JS_ThrowTypeError(ctx, "Invalid UTF-8");
    js_free(ctx, chars);
    return result;
}

JSValue encode(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    if (!argc || !JS_IsString(argv[0])) return JS_ThrowTypeError(ctx, "Expected a string");
    size_t len = 0;
    const char* text = JS_ToCStringLen(ctx, &len, argv[0]);
    if (!text) return JS_EXCEPTION;
    JSValue result = JS_NewUint8ArrayCopy(ctx, reinterpret_cast<const uint8_t*>(text), len);
    JS_FreeCString(ctx, text);
    return result;
}

JSValue resolve_url(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    if (argc < 2 || !JS_IsString(argv[0]) || !JS_IsString(argv[1])) return JS_NULL;
    try {
        bool too_long = false;
        auto get = [&](JSValueConst arg, std::wstring& out) {
            size_t len = 0;
            const auto* chars = JS_ToCStringLenUTF16(ctx, &len, arg);
            if (!chars) return false;
            const auto cleanup = [ctx](const uint16_t* p){ JS_FreeCStringUTF16(ctx,p); };
            const std::unique_ptr<const uint16_t, decltype(cleanup)> owner(chars, cleanup);
            if (len > 8192) too_long = true;
            else out.assign(reinterpret_cast<const wchar_t*>(chars), len);
            return true;
        };
        std::wstring base, url;
        if (!get(argv[0], base) || !get(argv[1], url)) return JS_EXCEPTION;
        if (too_long) return JS_NULL;
        const auto resolved = resolve_link(base, url);
        if (resolved.empty() || resolved.size() > 8192) return JS_NULL;
        return JS_NewStringUTF16(ctx, reinterpret_cast<const uint16_t*>(resolved.data()), resolved.size());
    } catch (...) { return JS_ThrowOutOfMemory(ctx); }
}

JSValue object_id(JSContext* ctx, JSValueConst, int, JSValueConst*) {
    GUID id{};
    wchar_t text[39];
    if (FAILED(CoCreateGuid(&id)) || !StringFromGUID2(id, text, 39))
        return JS_ThrowInternalError(ctx, "Object URL unavailable");
    return JS_NewStringUTF16(ctx, reinterpret_cast<const uint16_t*>(text + 1), 36);
}

// Charge both the sliding window and the output buffer to the page's existing
// QuickJS heap. Return the buffer without making a second uncompressed copy.
void* allocate(void* opaque, unsigned count, unsigned size) {
    if (size && count > SIZE_MAX / size) return nullptr;
    return js_malloc_rt(static_cast<JSRuntime*>(opaque), size_t(count) * size);
}
void release(void* opaque, void* ptr) { js_free_rt(static_cast<JSRuntime*>(opaque), ptr); }
void* resize(JSRuntime* rt, void*, void* ptr, size_t size) { return js_realloc_rt(rt, ptr, size); }

JSValue decompress(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    int32_t bits = 0;
    if (argc != 2 || JS_ToInt32(ctx, &bits, argv[1]) < 0 || (bits != 15 && bits != 31 && bits != -15))
        return JS_ThrowTypeError(ctx, "Invalid compression format");
    size_t len = 0;
    auto* input = JS_GetUint8Array(ctx, &len, argv[0]);
    if (!input) return JS_EXCEPTION;
    constexpr unsigned limit = 4u << 20;
    if (len > limit) return JS_ThrowRangeError(ctx, "Compressed data limit");
    auto* rt = JS_GetRuntime(ctx);
    z_stream z{};
    z.zalloc = allocate;
    z.zfree = release;
    z.opaque = rt;
    z.next_in = input;
    z.avail_in = static_cast<unsigned>(len);
    if (inflateInit2(&z, bits) != Z_OK) return JS_ThrowOutOfMemory(ctx);
    uint8_t* bytes = nullptr;
    unsigned size = 0;
    int result = Z_OK;
    while (result == Z_OK && size <= limit) {
        // A single extra byte distinguishes an exact fit from an oversized
        // stream whose final checksum has not yet been consumed.
        size = std::min(limit + 1, std::max(16384u, size * 2));
        auto* expanded = static_cast<uint8_t*>(js_realloc_rt(rt, bytes, size));
        if (!expanded) { result = Z_MEM_ERROR; break; }
        bytes = expanded;
        z.next_out = bytes + z.total_out;
        z.avail_out = size - static_cast<unsigned>(z.total_out);
        result = inflate(&z, Z_NO_FLUSH);
        if (result == Z_OK && z.avail_out != 0) break;
    }
    inflateEnd(&z);
    if (result != Z_STREAM_END || z.avail_in || z.total_out > limit) {
        js_free_rt(rt, bytes);
        if (result == Z_MEM_ERROR) return JS_ThrowOutOfMemory(ctx);
        if (z.total_out > limit) return JS_ThrowRangeError(ctx, "Decompressed data limit");
        return JS_ThrowTypeError(ctx, "Invalid compressed data");
    }
    if (auto* exact = static_cast<uint8_t*>(js_realloc_rt(rt, bytes, std::max<size_t>(1,z.total_out)))) bytes = exact;
    JSValue buffer = JS_NewArrayBuffer(ctx, bytes, z.total_out, 0, resize, nullptr, false);
    if (JS_IsException(buffer)) js_free_rt(rt, bytes);
    return buffer;
}
}

void install_fetch_helpers(JSContext* ctx, JSValueConst bridge) {
    JS_SetPropertyStr(ctx, bridge, "decode", JS_NewCFunction(ctx, decode, "decode", 3));
    JS_SetPropertyStr(ctx, bridge, "encode", JS_NewCFunction(ctx, encode, "encode", 1));
    JS_SetPropertyStr(ctx, bridge, "resolveURL", JS_NewCFunction(ctx, resolve_url, "resolveURL", 2));
    JS_SetPropertyStr(ctx, bridge, "objectId", JS_NewCFunction(ctx, object_id, "objectId", 0));
    JS_SetPropertyStr(ctx, bridge, "inflate", JS_NewCFunction(ctx, decompress, "inflate", 2));
}
}
