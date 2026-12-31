/* A completed definition only needs its tree links until binding visits it.
   Encode its cold fields word by word: zero, -1, uint16, or full uint32.
   Cleanup can restore the complete descriptor on the stack even after OOM. */
#define FUNCTION_DEF_PREFIX offsetof(JSFunctionDef, eval_type)
#define FUNCTION_DEF_WORDS ((sizeof(JSFunctionDef) - FUNCTION_DEF_PREFIX) / 4)
#define FUNCTION_DEF_TAGS ((FUNCTION_DEF_WORDS + 3) / 4)

static void relink_function_def(JSFunctionDef *from, JSFunctionDef *to)
{
    struct list_head *el;
    if (to->parent) {
        to->link.prev->next = &to->link;
        to->link.next->prev = &to->link;
    }
    if (list_empty(&from->child_list)) {
        init_list_head(&to->child_list);
    } else {
        to->child_list.prev->next = &to->child_list;
        to->child_list.next->prev = &to->child_list;
        list_for_each(el, &to->child_list) {
            JSFunctionDef *child = list_entry(el, JSFunctionDef, link);
            child->parent = to;
        }
    }
}

static void decode_function_def(const JSFunctionDef *from, JSFunctionDef *to)
{
    const uint8_t *tags = (const uint8_t *)from + FUNCTION_DEF_PREFIX;
    const uint8_t *input = tags + FUNCTION_DEF_TAGS;
    uint8_t *output = (uint8_t *)to + FUNCTION_DEF_PREFIX;
    memcpy(to, from, FUNCTION_DEF_PREFIX);
    for (size_t i = 0; i < FUNCTION_DEF_WORDS; ++i) {
        uint32_t word;
        switch ((tags[i / 4] >> (2 * (i % 4))) & 3) {
        case 0: word = 0; break;
        case 1: word = UINT32_MAX; break;
        case 2: word = get_u16(input); input += 2; break;
        default: word = get_u32(input); input += 4; break;
        }
        memcpy(output + 4 * i, &word, 4);
    }
    to->packed_definition_size = 0;
    if (to->byte_code.size)
        to->byte_code.buf = (uint8_t *)from + from->packed_definition_size - to->byte_code.allocated_size;
    if (!to->scopes)
        to->scopes = to->def_scope_array;
}

/* Optional: leave the live descriptor untouched if shrinking would fail.
   No pointer into a completed definition may survive this operation. */
static void pack_function_def(JSContext *ctx, JSFunctionDef *fd)
{
    uint8_t encoded[sizeof(JSFunctionDef)] = {0};
    uint8_t *output = encoded + FUNCTION_DEF_TAGS;
    const uint8_t *input = (const uint8_t *)fd + FUNCTION_DEF_PREFIX;
    JSFunctionDef *packed;
    JSVarScope *scopes = fd->scopes;
    size_t size, capacity, body_size;
    uint8_t *body;

    static_assert((sizeof(JSFunctionDef) - FUNCTION_DEF_PREFIX) % 4 == 0,
                  "function fields must contain whole words");
    if (dbuf_error(&fd->byte_code))
        return;
    pack_compiler_bytecode(ctx, fd);
    body = fd->byte_code.buf;
    capacity = fd->byte_code.allocated_size;
    body_size = fd->packed_bytecode ? capacity : fd->byte_code.size;
    fd->byte_code.buf = NULL;
    fd->byte_code.allocated_size = body_size;
    if (scopes == fd->def_scope_array)
        fd->scopes = NULL;
    for (size_t i = 0; i < FUNCTION_DEF_WORDS; ++i) {
        uint32_t word;
        unsigned tag;
        memcpy(&word, input + 4 * i, 4);
        if (!word) {
            tag = 0;
        } else if (word == UINT32_MAX) {
            tag = 1;
        } else if (word <= UINT16_MAX) {
            tag = 2;
            put_u16(output, word);
            output += 2;
        } else {
            tag = 3;
            put_u32(output, word);
            output += 4;
        }
        encoded[i / 4] |= tag << (2 * (i % 4));
    }
    fd->scopes = scopes;
    fd->byte_code.buf = body;
    fd->byte_code.allocated_size = capacity;
    size = FUNCTION_DEF_PREFIX + (output - encoded);
    if (size + 64 >= sizeof(*fd))
        return;
    if (body_size > UINT_MAX - size)
        return;
    packed = calloc_blocks(ctx->rt, 1, size + body_size, true);
    if (!packed)
        return;
    memcpy(packed, fd, FUNCTION_DEF_PREFIX);
    memcpy((uint8_t *)packed + FUNCTION_DEF_PREFIX, encoded, output - encoded);
    if (body_size)
        memcpy((uint8_t *)packed + size, body, body_size);
    packed->packed_definition_size = size + body_size;
    relink_function_def(fd, packed);
    js_free(ctx, body);
    js_free(ctx, fd);
}

static JSFunctionDef *unpack_function_def(JSContext *ctx, JSFunctionDef *fd)
{
    JSFunctionDef *full;
    if (!fd->packed_definition_size)
        return fd;
    full = calloc_blocks(ctx->rt, 1, sizeof(*full), true);
    if (!full) {
        JS_ThrowOutOfMemory(ctx);
        return NULL;
    }
    decode_function_def(fd, full);
    if (full->packed_bytecode) {
        if (unpack_compiler_bytecode(ctx, full, false)) {
            js_free(ctx, full);
            return NULL;
        }
    } else if (full->byte_code.size) {
        uint8_t *body = js_malloc(ctx, full->byte_code.size);
        if (!body) {
            js_free(ctx, full);
            return NULL;
        }
        memcpy(body, full->byte_code.buf, full->byte_code.size);
        full->byte_code.buf = body;
    }
    relink_function_def(fd, full);
    js_free(ctx, fd);
    return full;
}
