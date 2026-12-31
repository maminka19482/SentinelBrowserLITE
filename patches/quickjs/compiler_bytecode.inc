/* Completed parser bodies wait for outer declarations before binding.
   Store their operands as varints, retaining every instruction and atom.
   Cleanup decodes one instruction on the stack, including after OOM. */
static size_t compiler_put_uint(uint8_t *out, uint32_t value)
{
    size_t size = 0;
    do {
        uint8_t byte = value & 127;
        value >>= 7;
        if (out)
            out[size] = byte | (value ? 128 : 0);
        size++;
    } while (value);
    return size;
}

static uint32_t compiler_get_uint(const uint8_t **input)
{
    uint32_t value = 0;
    unsigned shift = 0;
    uint8_t byte;
    do {
        byte = *(*input)++;
        value |= (uint32_t)(byte & 127) << shift;
        shift += 7;
    } while (byte & 128);
    return value;
}

static size_t pack_compiler_instruction(const uint8_t *input, uint8_t *out)
{
    const int op = *input++;
    size_t size = 1;
    int remaining = opcode_info[op].size - 1;
    if (out)
        *out = op;
    /* These positions already use all four bytes of their packed word. */
    if (op == OP_source_loc_packed) {
        if (out)
            memcpy(out + size, input, remaining);
        return size + remaining;
    }
    while (remaining >= 4) {
        uint32_t word = get_u32(input);
        word = (word << 1) ^ (0u - (word >> 31));
        size += compiler_put_uint(out ? out + size : NULL, word);
        input += 4;
        remaining -= 4;
    }
    if (remaining >= 2) {
        size += compiler_put_uint(out ? out + size : NULL, get_u16(input));
        input += 2;
        remaining -= 2;
    }
    if (remaining) {
        if (out)
            out[size] = *input;
        size++;
    }
    return size;
}

static const uint8_t *unpack_compiler_instruction(const uint8_t *input, uint8_t *out)
{
    int op = *input++;
    int remaining = opcode_info[op].size - 1;
    *out++ = op;
    if (op == OP_source_loc_packed) {
        memcpy(out, input, remaining);
        return input + remaining;
    }
    while (remaining >= 4) {
        uint32_t word = compiler_get_uint(&input);
        word = (word >> 1) ^ (0u - (word & 1));
        put_u32(out, word);
        out += 4;
        remaining -= 4;
    }
    if (remaining >= 2) {
        put_u16(out, compiler_get_uint(&input));
        out += 2;
        remaining -= 2;
    }
    if (remaining)
        *out = *input++;
    return input;
}

static void pack_compiler_bytecode(JSContext *ctx, JSFunctionDef *fd)
{
    DynBuf *code = &fd->byte_code;
    size_t size = 0, used = 0;
    uint8_t *packed;
    if (fd->packed_bytecode || fd->use_short_opcodes || dbuf_error(code) || code->size < 64)
        return;
    for (size_t pos = 0; pos < code->size;) {
        int op = code->buf[pos];
        if (op >= countof(opcode_info) || !opcode_info[op].size ||
            opcode_info[op].size > code->size - pos)
            return;
        size += pack_compiler_instruction(code->buf + pos, NULL);
        pos += opcode_info[op].size;
    }
    if (size + 32 >= code->size)
        return;
    packed = js_malloc_rt(ctx->rt, size);
    if (!packed)
        return;
    for (size_t pos = 0; pos < code->size; pos += opcode_info[code->buf[pos]].size)
        used += pack_compiler_instruction(code->buf + pos, packed + used);
    assert(used == size);
    js_free(ctx, code->buf);
    code->buf = packed;
    code->allocated_size = size;
    fd->packed_bytecode = true;
}

static int unpack_compiler_bytecode(JSContext *ctx, JSFunctionDef *fd, bool owns_input)
{
    DynBuf *code = &fd->byte_code;
    const uint8_t *input;
    uint8_t *decoded;
    if (!fd->packed_bytecode)
        return 0;
    decoded = js_malloc(ctx, code->size);
    if (!decoded)
        return -1;
    input = code->buf;
    for (size_t pos = 0; pos < code->size; pos += opcode_info[decoded[pos]].size)
        input = unpack_compiler_instruction(input, decoded + pos);
    assert(input == code->buf + code->allocated_size);
    if (owns_input)
        js_free(ctx, code->buf);
    code->buf = decoded;
    code->allocated_size = code->size;
    fd->packed_bytecode = false;
    return 0;
}

static void free_compiler_bytecode_atoms(JSRuntime *rt, JSFunctionDef *fd)
{
    const uint8_t *input = fd->byte_code.buf;
    for (size_t pos = 0; pos < fd->byte_code.size;) {
        uint8_t instruction[16];
        const size_t size = opcode_info[*input].size;
        assert(size <= sizeof(instruction));
        input = unpack_compiler_instruction(input, instruction);
        free_bytecode_atoms(rt, instruction, size, false);
        pos += size;
    }
}
