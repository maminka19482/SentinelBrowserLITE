/* Large nested bundles are mostly cold after compilation. Independent raw
   deflate streams bound the work to recover even a tiny nested function.
   All allocations, including zlib scratch space, count toward the JS limit. */
#define Z_SOLO
#include <zlib.h>
#define SOURCE_CHUNK 16384

static void *source_alloc(void *opaque, unsigned items, unsigned size)
{
    return js_calloc_rt(opaque, items, size);
}

static void source_free(void *opaque, void *ptr)
{
    js_free_rt(opaque, ptr);
}

/* Return 1 for packed, 0 for the ordinary source path, -1 on interrupt. */
static int pack_source(JSContext *ctx, const char *text, int len, JSFunctionSource **result)
{
    JSRuntime *rt = ctx->rt;
    z_stream z = {0};
    int count = (len - 1) / SOURCE_CHUNK + 1;
    int limit = len - len / 4;
    int capacity = min_int(limit, max_int(4 * SOURCE_CHUNK, len / 3));
    uint32_t used = (count + 1) * sizeof(uint32_t);
    JSFunctionSource *owner, *trimmed;
    int status = 0;
    z.zalloc = source_alloc;
    z.zfree = source_free;
    z.opaque = rt;
    if (deflateInit2(&z, 1, Z_DEFLATED, -14, 6, Z_DEFAULT_STRATEGY) != Z_OK)
        return 0;
    owner = js_malloc_rt(rt, sizeof(*owner) + capacity);
    if (!owner)
        goto done;
    for (int i = 0; i < count; ++i) {
        if (__js_poll_interrupts(ctx)) {
            status = -1;
            goto done;
        }
        if (deflateReset(&z) != Z_OK)
            goto done;
        /* The parser still owns every child definition. Reserve output
           incrementally while retaining the same compression cutoff. */
        if (capacity < limit && capacity - used < deflateBound(&z, SOURCE_CHUNK)) {
            int next = min_int(limit, capacity + max_int(4 * SOURCE_CHUNK, len / 32));
            JSFunctionSource *grown = js_realloc_rt(rt, owner, sizeof(*owner) + next);
            if (!grown)
                goto done;
            owner = grown;
            capacity = next;
        }
        owner->offsets[i] = used;
        z.next_in = (Bytef *)(text + i * SOURCE_CHUNK);
        z.avail_in = min_int(len - i * SOURCE_CHUNK, SOURCE_CHUNK);
        z.next_out = (Bytef *)owner->offsets + used;
        z.avail_out = capacity - used;
        if (deflate(&z, Z_FINISH) != Z_STREAM_END)
            goto done;
        used += (uint32_t)z.total_out;
    }
    owner->offsets[count] = used;
    trimmed = js_realloc_rt(rt, owner, sizeof(*owner) + used);
    if (trimmed) {
        trimmed->refs = 1;
        trimmed->len = used;
        trimmed->packed = true;
        *result = trimmed;
        owner = NULL;
        status = 1;
    }
 done:
    js_free_rt(rt, owner);
    deflateEnd(&z);
    return status;
}

static char *unpack_source(JSContext *ctx, JSFunctionBytecode *b)
{
    JSFunctionSource *owner = b->source_owner;
    z_stream z = {0};
    int pos = b->source_offset, remaining = b->source_len;
    char *out = js_malloc(ctx, (size_t)remaining + 1);
    uint8_t *chunk;
    if (!out)
        return NULL;
    chunk = js_malloc(ctx, SOURCE_CHUNK);
    if (!chunk)
        goto fail;
    z.zalloc = source_alloc;
    z.zfree = source_free;
    z.opaque = ctx->rt;
    if (inflateInit2(&z, -14) != Z_OK) {
        JS_ThrowOutOfMemory(ctx);
        goto fail;
    }
    while (remaining) {
        int i = pos / SOURCE_CHUNK, start = pos % SOURCE_CHUNK;
        int take = min_int(remaining, SOURCE_CHUNK - start);
        if (pos != b->source_offset && __js_poll_interrupts(ctx))
            goto fail;
        inflateReset(&z);
        z.next_in = (Bytef *)owner->offsets + owner->offsets[i];
        z.avail_in = owner->offsets[i + 1] - owner->offsets[i];
        z.next_out = chunk;
        z.avail_out = SOURCE_CHUNK;
        if (inflate(&z, Z_FINISH) != Z_STREAM_END || z.total_out < (unsigned)(start + take)) {
            JS_ThrowInternalError(ctx, "cannot decode function source");
            goto fail;
        }
        memcpy(out + b->source_len - remaining, chunk + start, take);
        pos += take;
        remaining -= take;
    }
    inflateEnd(&z);
    js_free(ctx, chunk);
    out[b->source_len] = 0;
    return out;
 fail:
    inflateEnd(&z);
    js_free(ctx, chunk);
    js_free(ctx, out);
    return NULL;
}
