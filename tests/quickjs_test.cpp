#include "check.h"
#include "quickjs_scan.h"
#include <bit>
#include <cmath>
#include <cstdint>
#include <string>

namespace {
void completed_class_bodies() {
    auto* rt = JS_NewRuntime();
    CHECK(rt);
    auto* ctx = JS_NewContext(rt);
    CHECK(ctx);
    // Class methods become compactable at different times: accessors after
    // their brand metadata, constructors after source capture, and initializers
    // after all field and static-block patches have been applied.
    std::string source = "/*" + std::string(1100000, 'x') + "*/(function(){"
        "let checks=0;class Base{value(){return 2}}const all=[];";
    for (int i = 0; i < 512; ++i) {
        source += R"JS(all.push(class extends Base{
            #v=late; static #n=1; static count;
            static{this.count=this.#n}
            #read(){return this.#v}
            get value(){try{return this.#read()+super.value()}finally{checks++}}
            set value(n){this.#v=n}
            *items(){yield this.value}
            bounds(){return [-2147483648,2147483647,0x80000000,0xffffffff]}
        )JS";
        if (i % 2) source += "constructor(n){super();this.value=n}";
        source += "});";
    }
    source += R"JS(const late=40;let sum=0;for(const C of all){
        const n=new C(40);n.value=40;
        if(!C.toString().includes('#read') || n.bounds()[3]!==4294967295)throw Error('class body');
        sum+=n.value+n.items().next().value+C.count;
    }return sum+checks})())JS";
    JSMemoryUsage before{}, after{};
    JS_ComputeMemoryUsage(rt, &before);
    for (auto extra : {65536, 262144, 524288}) {
        JS_SetMemoryLimit(rt, before.malloc_size + extra);
        auto code = JS_Eval(ctx, source.c_str(), source.size(), "classes.js",
                            JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
        CHECK(JS_IsException(code));
        JS_SetMemoryLimit(rt, 0);
        JS_FreeValue(ctx, JS_GetException(ctx));
        JS_RunGC(rt);
        JS_ComputeMemoryUsage(rt, &after);
        CHECK(after.js_func_count == before.js_func_count);
        CHECK(after.atom_count == before.atom_count);
    }
    JS_SetMemoryLimit(rt, 12u * 1024 * 1024);
    auto code = JS_Eval(ctx, source.c_str(), source.size(), "classes.js",
                        JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
    CHECK(!JS_IsException(code));
    // Serialized code must contain ordinary executable instructions, never
    // the temporary parser representation.
    size_t length = 0;
    auto* bytes = JS_WriteObject(ctx, &length, code, JS_WRITE_OBJ_BYTECODE);
    CHECK(bytes && length);
    JS_FreeValue(ctx, code);
    code = JS_ReadObject(ctx, bytes, length, JS_READ_OBJ_BYTECODE);
    js_free(ctx, bytes);
    CHECK(!JS_IsException(code));
    auto result = JS_EvalFunction(ctx, code);
    CHECK(JS_IsNumber(result) && JS_VALUE_GET_INT(result) == 44544);
    JS_FreeValue(ctx, result);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
}

void completed_definitions() {
    auto* rt = JS_NewRuntime();
    CHECK(rt);
    auto* ctx = JS_NewContext(rt);
    CHECK(ctx);
    // Many siblings keep completed definitions alive until the forward
    // declaration is available. This used to need over 9 MiB to compile.
    std::string source = "(function(){const f=[";
    for (int i = 0; i < 16000; ++i)
        source += "function(a){return late+a+" + std::to_string(i) + "},";
    source += "];var late=40;return f[15999](2)})()";
    JSMemoryUsage before{}, after{};
    JS_ComputeMemoryUsage(rt, &before);
    // OOM must release packed descriptors without allocating a decoder.
    for (auto extra : {262144, 1048576, 2097152}) {
        JS_SetMemoryLimit(rt, before.malloc_size + extra);
        auto failed = JS_Eval(ctx, source.c_str(), source.size(), "siblings.js",
                              JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
        CHECK(JS_IsException(failed));
        JS_SetMemoryLimit(rt, 0);
        JS_FreeValue(ctx, JS_GetException(ctx));
        JS_RunGC(rt);
        JS_ComputeMemoryUsage(rt, &after);
        CHECK(after.js_func_count == before.js_func_count);
        CHECK(after.atom_count == before.atom_count);
    }
    JS_SetMemoryLimit(rt, 8u * 1024 * 1024);
    auto code = JS_Eval(ctx, source.c_str(), source.size(), "siblings.js",
                        JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
    CHECK(!JS_IsException(code));
    auto result = JS_EvalFunction(ctx, code);
    CHECK(JS_IsNumber(result) && JS_VALUE_GET_INT(result) == 16041);
    JS_FreeValue(ctx, result);
    // Exercise fields that are sparse in simple sibling functions: eval,
    // argument scopes, nested captures, generators and private class names.
    std::string mixed = R"JS((function(){
        const late=40; let finalized=0;
        const make=(a=2,...rest)=>{let x=a;{const y=rest[0]??0;return ()=>late+x+y}};
        function direct(a){return eval('late+a')}
        function* sequence(a){try{yield late+a;return 'done'}finally{finalized++}}
        class Base{value(){return 2}}
        class Child extends Base{
            #x=late; static #n=1; static offset;
            static{this.offset=this.#n+1}
            value(){return this.#x+super.value()}
            capture(){return ()=>this.#x}
        }
        async function later(a){return await Promise.resolve(late+a)}
        globalThis.descriptorAsync=false;
        later(2).then(value=>descriptorAsync=value===42);
        const iterator=sequence(2), child=new Child;
        return make(1,1)()===42 && direct(2)===42 && iterator.next().value===42 &&
            iterator.next().value==='done' && finalized===1 && child.value()===42 &&
            child.capture()()===40 && Child.offset===2 &&
            make.toString().includes('...rest') && sequence.toString().includes('finally');
    })())JS";
    mixed += "/*" + std::string(70000, 'x') + "*/";
    result = JS_Eval(ctx, mixed.c_str(), mixed.size(), "mixed.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(JS_IsBool(result) && JS_ToBool(ctx, result));
    JS_FreeValue(ctx, result);
    JSContext* job = nullptr;
    while (JS_IsJobPending(rt)) CHECK(JS_ExecutePendingJob(rt, &job) > 0);
    result = JS_Eval(ctx, "descriptorAsync", 15, "async.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(JS_IsBool(result) && JS_ToBool(ctx, result));
    JS_FreeValue(ctx, result);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
}

void discarded_compiler_tables() {
    auto* rt = JS_NewRuntime();
    CHECK(rt);
    auto* ctx = JS_NewContext(rt);
    CHECK(ctx);
    JSMemoryUsage before{}, after{};
    JS_ComputeMemoryUsage(rt, &before);
    // Fail after accumulating sibling definitions, without creating bytecode.
    // Repeated identifiers keep the atom table small across the parse.
    std::string input = "[";
    for (int i = 0; i < 4096; ++i)
        input += "function(x,y){let a=x,b=y; if(a)return b; return a},";
    input += "] + ;";
    auto value = JS_Eval(ctx, input.data(), input.size(), "discard.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(JS_IsException(value));
    JS_FreeValue(ctx, JS_GetException(ctx));
    JS_RunGC(rt);
    JS_ComputeMemoryUsage(rt, &after);
    CHECK(after.js_func_count == before.js_func_count);
    CHECK(after.malloc_size - before.malloc_size < 32768);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
}

void collector_regions() {
    auto* rt = JS_NewRuntime();
    CHECK(rt);
    auto* ctx = JS_NewContext(rt);
    CHECK(ctx);
    // Mix small cycles with large shapes and bytecode. Keep half the graph
    // rooted while the collector releases and reuses the other regions.
    std::string source = "(function(){const nodes=[];function read(x){";
    for (int i = 0; i < 300; ++i) source += "x++;";
    source += R"JS(return x;}
        for (let i = 0; i < 1024; i++) {
            const obj = {i, run: () => read(obj.i)};
            obj.self = obj;
            for (let j = 0; j < 64; j++) obj['k' + j] = j;
            Object.defineProperty(obj, 'i', {writable: false});
            if (i % 2) nodes.push(obj);
        }
        return () => nodes.every((n, i) => n.self === n && n.k63 === 63 && n.run() === 301 + 2*i);
    })())JS";
    JSMemoryUsage before{};
    JS_ComputeMemoryUsage(rt, &before);
    JS_SetMemoryLimit(rt, before.malloc_size + 256 * 1024);
    auto failed = JS_Eval(ctx, source.data(), source.size(), "regions.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(JS_IsException(failed));
    JS_SetMemoryLimit(rt, 0);
    JS_FreeValue(ctx, JS_GetException(ctx));
    JS_RunGC(rt);
    for (int i = 0; i < 3; ++i) {
        auto read = JS_Eval(ctx, source.data(), source.size(), "regions.js", JS_EVAL_TYPE_GLOBAL);
        CHECK(JS_IsFunction(ctx, read));
        JS_RunGC(rt);
        auto result = JS_Call(ctx, read, JS_UNDEFINED, 0, nullptr);
        CHECK(JS_IsBool(result) && JS_ToBool(ctx, result));
        JS_FreeValue(ctx, result);
        JS_FreeValue(ctx, read);
        JS_RunGC(rt);
        JSMemoryUsage after{};
        JS_ComputeMemoryUsage(rt, &after);
        // The first execution materializes lazy built-ins in the realm.
        if (i == 0) before.obj_count = after.obj_count;
        CHECK(after.obj_count == before.obj_count);
        CHECK(after.js_func_count == before.js_func_count);
    }
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
}

void compiler_recovery() {
    auto* rt = JS_NewRuntime();
    CHECK(rt);
    auto* ctx = JS_NewContext(rt);
    CHECK(ctx);
    // Keep sibling definitions live together, with growing argument, local,
    // label and constant tables. Retry in the same context after each OOM.
    std::string source = "(function(){return [";
    for (int i = 0; i < 1024; ++i) {
        source += "function(a,b,c,d){let x=a+b,y=c+d,z=x+y;"
                  "if(x>y)return 1.25;if(z<0)return 2.75;return z+" + std::to_string(i) + "},";
    }
    source += "][1023](1,2,3,4)})()";
    for (auto extra : {32768, 131072, 262144}) {
        JSMemoryUsage before{};
        JS_ComputeMemoryUsage(rt, &before);
        JS_SetMemoryLimit(rt, before.malloc_size + extra);
        auto code = JS_Eval(ctx, source.data(), source.size(), "siblings.js",
                            JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
        CHECK(JS_IsException(code));
        JS_SetMemoryLimit(rt, 0);
        JS_FreeValue(ctx, JS_GetException(ctx));
        JS_RunGC(rt);
        JSMemoryUsage after{};
        JS_ComputeMemoryUsage(rt, &after);
        CHECK(after.js_func_count == before.js_func_count);
    }
    auto result = JS_Eval(ctx, source.data(), source.size(), "siblings.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(JS_VALUE_GET_TAG(result) == JS_TAG_INT && JS_VALUE_GET_INT(result) == 1033);
    JS_FreeValue(ctx, result);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
}

void local_indices() {
    auto* rt = JS_NewRuntime();
    CHECK(rt);
    auto* ctx = JS_NewContext(rt);
    CHECK(ctx);
    // A full local table needs 131072 hash slots. Redeclaring its last
    // variable must find index 65534 without allocating another local.
    std::string source = "function many(){var x0";
    for (int i = 1; i < 65535; ++i) source += ",x" + std::to_string(i);
    source += ";var x0,x26,x32768,x65534;return x65534}";
    auto compile = [&] {
        return JS_Eval(ctx, source.data(), source.size(), "locals.js",
                       JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
    };
    auto code = compile();
    CHECK(!JS_IsException(code));
    JS_FreeValue(ctx, code);
    source.insert(source.find(";return"), ",overflow");
    CHECK(JS_IsException(compile()));
    auto error = JS_GetException(ctx);
    auto message = JS_ToCString(ctx, error);
    CHECK(message && std::string_view(message).find("too many variables") != std::string_view::npos);
    JS_FreeCString(ctx, message);
    JS_FreeValue(ctx, error);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
}

void weak_targets() {
    auto* rt = JS_NewRuntime();
    CHECK(rt);
    auto* ctx = JS_NewContext(rt);
    CHECK(ctx);
    auto check = [&](const std::string& source) {
        auto result = JS_Eval(ctx, source.data(), source.size(), "weak.js", JS_EVAL_TYPE_GLOBAL);
        CHECK(JS_IsBool(result) && JS_ToBool(ctx, result));
        JS_FreeValue(ctx, result);
    };
    check(R"JS(
        const tiny = new Map([[undefined, 1], [NaN, 2], [-0, 3]]);
        const iter = tiny.keys();
        if (iter.next().value !== undefined || !tiny.delete(undefined) || tiny.has(undefined))
            throw Error('deleted iterator entry');
        tiny.set(undefined, 4).set('fourth', 5);
        const rest = [...iter];
        rest.length === 4 && Number.isNaN(rest[0]) && Object.is(rest[1], 0) &&
            rest[2] === undefined && rest[3] === 'fourth' && tiny.get(undefined) === 4 &&
            tiny.get(NaN) === 2 && tiny.get(0) === 3 && tiny.size === 4
    )JS");
    check(R"JS(
        const map = new WeakMap(), set = new WeakSet(), token = {};
        let finalized = 0;
        const registry = new FinalizationRegistry(n => finalized += n);
        const keys = Array.from({length: 2048}, (_, i) => ({i}));
        const refs = keys.map(key => {
            map.set(key, key.i);
            set.add(key);
            registry.register(key, 1, token);
            return new WeakRef(key);
        });
        const sym = Symbol();
        set.add(sym);
        registry.unregister(token) && keys.every((key, i) =>
            set.delete(key) && refs[i].deref() === key && map.get(key) === i)
    )JS");
    check(R"JS(
        for (let i = 0; i < keys.length; i += 2) {
            registry.register(keys[i], 1);
            keys[i] = null;
        }
        true
    )JS");
    JS_RunGC(rt);
    JSContext* job = nullptr;
    while (JS_IsJobPending(rt)) CHECK(JS_ExecutePendingJob(rt, &job) > 0);
    check(R"JS(
        finalized === 1024 && set.has(sym) && refs.every((ref, i) =>
            i % 2 ? map.get(ref.deref()) === i : ref.deref() === undefined)
    )JS");
    // Force growth to fail with all 4095 usable slots occupied. The
    // original keys must survive and the same insertion must be retryable.
    check(R"JS(
        if (!set.delete(sym)) throw Error('symbol slot');
        const pool = Array.from({length: 3072}, (_, i) => i % 2 ? Symbol(i) : {});
        for (let i = 0; i < 3071; ++i) set.add(pool[i]);
        function grow() { set.add(pool[3071]); }
        true
    )JS");
    auto global = JS_GetGlobalObject(ctx);
    auto grow = JS_GetPropertyStr(ctx, global, "grow");
    JSMemoryUsage usage{};
    JS_ComputeMemoryUsage(rt, &usage);
    JS_SetMemoryLimit(rt, usage.malloc_size + 4096);
    auto failed = JS_Call(ctx, grow, JS_UNDEFINED, 0, nullptr);
    CHECK(JS_IsException(failed));
    JS_SetMemoryLimit(rt, 0);
    JS_FreeValue(ctx, JS_GetException(ctx));
    check("!set.has(pool[3071]) && (grow(), pool.every(k => set.has(k) && set.delete(k)))");
    check(R"JS(
        const symbols = Array.from({length: 4200}, (_, i) => Symbol('key' + i));
        const witnesses = symbols.map((s, i) => {
            map.set(s, i);
            registry.register(s, 1, token);
            return new WeakRef(s);
        });
        registry.unregister(token) && symbols.every((s, i) =>
            witnesses[i].deref() === s && map.get(s) === i && map.delete(s))
    )JS");
    check("symbols.length = 0; true");
    JS_RunGC(rt);
    check("witnesses.every(ref => ref.deref() === undefined)");
    JS_FreeValue(ctx, grow);
    JS_FreeValue(ctx, global);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
}

void value_roundtrips() {
#if defined(_WIN64) && defined(_M_X64)
    static_assert(sizeof(JSValue) == 8);
#endif
    auto* rt = JS_NewRuntime();
    CHECK(rt);
    auto* ctx = JS_NewContext(rt);
    CHECK(ctx);
    // Sweep every exponent and every possible high tag word. This includes
    // signed zero, infinities, subnormal numbers, and both signs of NaN.
    for (uint64_t hi = 0; hi < (1u << 17); ++hi) {
        for (uint64_t lo : {0ull, 1ull, 0x7fffffffffffull}) {
            const uint64_t bits = (hi << 47) | lo;
            const auto d = std::bit_cast<double>(bits);
            const auto v = JS_NewFloat64(ctx, d);
            CHECK(JS_IsNumber(v) && !JS_VALUE_HAS_REF_COUNT(v));
            double result;
            CHECK(JS_ToFloat64(ctx, &result, v) == 0);
            CHECK(std::isnan(d) ? std::isnan(result) : std::bit_cast<uint64_t>(result) == bits);
        }
    }
    const std::string source = R"JS((() => {
        const values = [-0, -Infinity, Infinity, 1.7976931348623157e308, 5e-324,
            2147483648, -2147483649, 9007199254740991, -9007199254740991, NaN];
        const floats = new Float64Array(values), words = new BigUint64Array(floats.buffer);
        if (!values.every((v,i) => Object.is(floats[i],v))) return false;
        if (words[0] !== 0x8000000000000000n || words[4] !== 1n || 1/floats[0] !== -Infinity) return false;
        for (const bits of [0x7ff0000000000001n, 0x7ff5000000000000n, 0xffffffffffffffffn]) {
            words[0] = bits;
            if (!Number.isNaN(floats[0]) || typeof floats[0] !== 'number') return false;
        }
        const big = 0xffffffffffffffffn;
        if (BigInt.asIntN(64,big) !== -1n || (big + 1n) !== 2n ** 64n) return false;
        return Object.is(-0,-(0)) && !Object.is(-0,0) && (2147483647n+1n) === 2147483648n;
    })())JS";
    auto code = JS_Eval(ctx, source.c_str(), source.size(), "values.js", JS_EVAL_FLAG_COMPILE_ONLY);
    CHECK(!JS_IsException(code));
    size_t len = 0;
    auto* bytes = JS_WriteObject(ctx, &len, code, JS_WRITE_OBJ_BYTECODE);
    CHECK(bytes && len);
    auto copy = JS_ReadObject(ctx, bytes, len, JS_READ_OBJ_BYTECODE);
    js_free(ctx, bytes);
    CHECK(!JS_IsException(copy));
    for (auto program : {code, copy}) {
        auto v = JS_EvalFunction(ctx, program);
        CHECK(JS_IsBool(v) && JS_ToBool(ctx, v) == 1);
        JS_FreeValue(ctx, v);
    }
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
}

void property_transitions() {
    auto* rt = JS_NewRuntime();
    CHECK(rt);
    auto* ctx = JS_NewContext(rt);
    CHECK(ctx);
    const std::string source = R"JS((function () {
        'use strict';
        const dense = [1, 2];
        dense.push(3);
        dense.label = 'stored';
        dense.push(4);
        dense.length = 2;
        if (dense.label !== 'stored' || dense.join() !== '1,2' || 2 in dense) return false;
        const sparse = [7, 8];
        sparse[100000] = 9;
        if (sparse.length !== 100001 || sparse[1] !== 8) return false;
        sparse.length = 1;
        if (100000 in sparse || sparse[0] !== 7) return false;
        const fixed = [4];
        Object.defineProperty(fixed, 'length', {writable: false});
        fixed.label = 42;
        if (Reflect.set(fixed, 1, 5) || fixed.length !== 1 || fixed[0] !== 4) return false;
        const proto = {base: 10};
        const literal = {__proto__: proto, a: 1, b: 2, c: 3, d: 4, e: 5,
                         f: {a: 8, b: 9, c: 10}, sum() { return super.base + this.f.c }};
        const peer = {__proto__: proto, ...literal};
        for (let i = 0; i < 32; i++) literal['key' + i] = i;
        delete literal.a;
        if (literal.sum() !== 20 || peer.sum() !== 20 || peer.a !== 1 || literal.key31 !== 31)
            return false;
        const mixed = {a: 0, ['a']: 1, ...literal, get value() { return this.a + this.key31 }};
        if (mixed.value !== 32 || Object.keys(peer).length !== 7) return false;
        const obj = {x: 1}, get = () => obj.y, set = v => obj.y = v;
        Object.defineProperty(obj, 'x', {get});
        Object.defineProperty(obj, 'x', {set});
        for (let i = 0; i < 64; ++i) obj[i + 'z'] = i;
        for (let i = 0; i < 50; ++i) delete obj[i + 'z'];
        obj.x = 10;
        if (obj.x !== 10 || Object.getOwnPropertyDescriptor(obj, 'x').get !== get) return false;
        Object.defineProperty(obj,'x',{value:43});
        if (obj.x !== 43 || !delete obj.x) return false;
        Object.defineProperty(obj, 'x', {get, set});
        if (Reflect.defineProperty(obj, 'x', {get: () => 0})) return false;
        const f = function() {};
        if (f.prototype.constructor !== f || !(new f instanceof f)) return false;
        const desc = Object.getOwnPropertyDescriptor(arguments, 'callee');
        try { arguments.callee; } catch (e) { return e instanceof TypeError && desc.get === desc.set; }
        return false;
    })())JS";
    for (int i = 0; i < 12; ++i) {
        auto v = JS_Eval(ctx, source.c_str(), source.size(), "properties.js", JS_EVAL_TYPE_GLOBAL);
        CHECK(JS_IsBool(v) && JS_ToBool(ctx, v) == 1);
        JS_FreeValue(ctx, v);
        JS_RunGC(rt);
    }
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
}

void inferred_constructor_names() {
    auto* rt = JS_NewRuntime();
    CHECK(rt);
    auto* ctx = JS_NewContext(rt);
    CHECK(ctx);
    const auto run = [&](const std::string& source) {
        auto value = JS_Eval(ctx, source.data(), source.size(), "names.js", JS_EVAL_TYPE_GLOBAL);
        CHECK(JS_IsBool(value) && JS_ToBool(ctx, value) == 1);
        JS_FreeValue(ctx, value);
        JS_RunGC(rt);
    };
    run(R"JS(
        function make(n) { const Item = function(x) { this.value = n + x }; return Item }
        const a = make(1), b = make(2), c = make(3);
        const different = {Item: function(x,y) {}}.Item;
        a !== b && b.name === 'Item' && different.length === 2 && b.length === 1
    )JS");
    // Force collisions while earlier functions still own their property storage.
    std::string many = "(function(){const all = {";
    for (int i = 0; i < 1024; ++i)
        many += "item" + std::to_string(i) + ": function(x){},";
    run(many + "}; return Object.keys(all).every(k => all[k].name === k)})()");
    run(R"JS(
        Object.defineProperty(a, 'name', {value:'changed'});
        delete b.length;
        b.extra = b;
        a.prototype.test = 8;
        const d = make(4);
        a.name === 'changed' && b.name === 'Item' && !Object.hasOwn(b,'length') &&
        c.length === 1 && c.name === 'Item' && !('extra' in c) &&
        c.prototype !== a.prototype && !('test' in c.prototype) &&
        new c(7).value === 10 && new d(7).value === 11 && d.name === 'Item'
    )JS");
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
}

void collect_suspended_bindings() {
    auto* rt = JS_NewRuntime();
    CHECK(rt);
    auto* ctx = JS_NewContext(rt);
    CHECK(ctx);
    const std::string source = R"JS((function () {
        function* sequence(a, seed = 1, read = () => seed) {
            let b = 10;
            yield () => ++a + ++b;
            return read() === 1 ? a + b : -1;
        }
        const iterator = sequence(1);
        const step = iterator.next().value;
        let resumed = false;
        return () => {
            const sum = step();
            if (resumed) return sum;
            resumed = true;
            return iterator.next().value === sum ? sum : -1;
        };
    })())JS";
    auto fn = JS_Eval(ctx, source.data(), source.size(), "bindings.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(JS_IsFunction(ctx, fn));
    for (int expected : {13, 15, 17}) {
        JS_RunGC(rt);
        auto result = JS_Call(ctx, fn, JS_UNDEFINED, 0, nullptr);
        int32_t actual = 0;
        CHECK(JS_IsNumber(result) && JS_ToInt32(ctx, &actual, result) == 0);
        CHECK(actual == expected);
        JS_FreeValue(ctx, result);
    }
    JS_FreeValue(ctx, fn);
    JS_RunGC(rt);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
}

void closure_storage() {
    auto* rt = JS_NewRuntime();
    CHECK(rt);
    JS_SetMemoryLimit(rt, 12u * 1024 * 1024);
    auto* ctx = JS_NewContext(rt);
    CHECK(ctx);
    // An odd number of captures in a standalone allocation. Forward them
    // through another closure, then read and update them after collection.
    std::string wide = "(function(){";
    for (int i = 0; i < 513; ++i)
        wide += "let v" + std::to_string(i) + "=" + std::to_string(i) + ";";
    wide += "return () => () => 0";
    for (int i = 0; i < 513; ++i)
        wide += " + ++v" + std::to_string(i);
    wide += "})()";
    auto outer = JS_Eval(ctx, wide.data(), wide.size(), "wide.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(JS_IsFunction(ctx, outer));
    JS_RunGC(rt);
    auto inner = JS_Call(ctx, outer, JS_UNDEFINED, 0, nullptr);
    CHECK(JS_IsFunction(ctx, inner));
    JS_FreeValue(ctx, outer);
    for (int step = 1; step <= 2; ++step) {
        JS_RunGC(rt);
        auto sum = JS_Call(ctx, inner, JS_UNDEFINED, 0, nullptr);
        CHECK(JS_VALUE_GET_TAG(sum) == JS_TAG_INT && JS_VALUE_GET_INT(sum) == 513 * (256 + step));
        JS_FreeValue(ctx, sum);
    }
    JS_FreeValue(ctx, inner);
    // Growing the weak table moves the bytecode links of observed functions.
    // Removing their last observer must restore each link before slot reuse.
    const char observed[] = R"JS((() => {
        const map = new WeakMap(), set = new WeakSet();
        const methods = Array.from({length: 1024}, (_, i) =>
            ({__proto__: {base: 42}, read() { return super.base + i; }}).read);
        for (const fn of methods) { map.set(fn, fn); set.add(fn); }
        return phase => methods.every((fn, i) => {
            if (fn() !== i + 42) return false;
            if (phase === 0) return map.get(fn) === fn && map.delete(fn);
            if (phase === 1) return set.delete(fn) && fn() === i + 42;
            map.set(fn, i);
            return map.get(fn) === i && fn() === i + 42;
        });
    })())JS";
    auto check = JS_Eval(ctx, observed, sizeof(observed) - 1, "observed.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(JS_IsFunction(ctx, check));
    for (int phase = 0; phase < 3; ++phase) {
        JS_RunGC(rt);
        auto arg = JS_NewInt32(ctx, phase);
        auto result = JS_Call(ctx, check, JS_UNDEFINED, 1, &arg);
        CHECK(JS_IsBool(result) && JS_ToBool(ctx, result) == 1);
        JS_FreeValue(ctx, result);
    }
    JS_FreeValue(ctx, check);
    JS_RunGC(rt);
    auto obj = JS_NewObject(ctx);
    const auto id = JS_GetClassID(obj);
    JSClassID actual = 0;
    CHECK(JS_SetPropertyStr(ctx, obj, "value", JS_NewInt32(ctx, 42)) > 0);
    CHECK(!JS_GetAnyOpaque(obj, &actual) && actual == id && !JS_GetOpaque(obj, id));
    CHECK(JS_SetOpaque(obj, &actual) < 0);
    JS_FreeValue(ctx, obj);
    const char spill[] = R"JS((function () {
        const buffer = new ArrayBuffer(24);
        const view = new DataView(buffer, 4, 12);
        const words = new Uint32Array(buffer, 4, 3);
        const list = [view, words];
        const owner = {__proto__: {base: 40}, read() { return super.base + list[1][0]; }};
        for (const value of [view, words, list, owner, owner.read]) {
            value.self = value;
            for (let i = 0; i < 40; ++i) value['p' + i] = i;
            for (let i = 0; i < 36; ++i) delete value['p' + i];
        }
        return () => {
            view.setUint32(0, 2, true);
            return list.length === 2 && words.buffer === view.buffer && owner.read() === 42 &&
                [view, words, list, owner, owner.read].every(x => x.self === x && x.p39 === 39);
        };
    })())JS";
    auto verify = JS_Eval(ctx, spill, sizeof(spill) - 1, "spill.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(JS_IsFunction(ctx, verify));
    JS_RunGC(rt);
    auto checked = JS_Call(ctx, verify, JS_UNDEFINED, 0, nullptr);
    CHECK(JS_IsBool(checked) && JS_ToBool(ctx, checked));
    JS_FreeValue(ctx, checked);
    JS_FreeValue(ctx, verify);
    JS_RunGC(rt);
    const std::string source = R"JS((function () {
        'use strict';
        function make(x) { return function (y) { return x += y; }; }
        const a = make(3), b = make(5), c = make(9), d = make(11);
        const weak = new WeakMap([[a, 'a'], [b, 'b']]);
        if (a === b || a(2) !== 5 || b(3) !== 8 || weak.get(b) !== 'b') return false;
        if (Reflect.ownKeys(a).join(',') !== 'length,name,prototype') return false;
        if (Reflect.set(a, 'name', 'bad') || Reflect.set(a, 'length', 5)) return false;
        Object.defineProperty(a, 'length', {value: 20, writable: true});
        a.length++;
        Object.defineProperty(a, 'name', {get() { return 'only a'; }});
        if (a.name !== 'only a' || a.length !== 21 || b.name !== '' || b.length !== 1) return false;
        delete b.name;
        if (Object.hasOwn(b, 'name') || !Object.hasOwn(c, 'name')) return false;
        c.prototype = {x: 1};
        if (new c(0).x !== 1 || new d(0).x || d.prototype.constructor !== d) return false;
        const e = make(0), f = make(0), g = make(0);
        Object.freeze(e);
        f.extra = f;
        Object.setPrototypeOf(g, null);
        if ('extra' in g || !Object.isFrozen(e) || !Object.isExtensible(f)) return false;
        if (g.prototype === e.prototype || g(2) !== 2) return false;
        const shared = {a, b, c};
        for (let i = 0; i < 30; i++) shared[i + 'k'] = () => i;
        for (let i = 0; i < 27; i++) delete shared[i + 'k'];
        if (shared.a(1) !== 6 || shared['29k']() !== 29) return false;
        class Parent { get n() { return shared.b(1); } }
        class Child extends Parent { get n() { return super.n + shared.a(1); } }
        function scoped(x, y = eval('x + 1')) {
            const z = y * 2;
            let read;
            {
                let x = z + 3;
                read = eval('() => ++x + y');
            }
            return eval('x + z') + read() + read();
        }
        if (scoped(2) !== 35) return false;
        // Exercise both packed and full scope links, including parameter
        // scope termination and a local index above the four-bit range.
        function compact(a, b = eval('a + 1')) {
            let x = 4;
            { let x = 6; return eval('a + b + x'); }
        }
        function wide(a, b = eval('a + 1')) {
            let x0 = 1, x1, x2, x3, x4, x5, x6, x7, x8, x9, x10, x11, x12, x13, x14, x15 = 7;
            { let x = 6; return eval('a + b + x + x0 + x15'); }
        }
        if (compact(2) !== 11 || wide(2) !== 19) return false;
        // Grow properties without disturbing the home pointer or captures.
        const bare = () => 42;
        const derived = {__proto__: {x: 42}, getX() { return super.x; }};
        for (const fn of [bare, derived.getX, make(8)]) {
            fn.first = fn;
            fn.second = 12;
            fn.third = fn.second + 1;
            if (fn.first !== fn || fn.third !== 13) return false;
        }
        if (bare() !== 42 || derived.getX() !== 42) return false;
        const data = new DataView(new ArrayBuffer(16), 4, 8);
        data.setUint32(0, 0x12345678, true);
        const bytes = new Uint8Array(data.buffer, 4, 4);
        if (bytes.join() !== '120,86,52,18' || data.byteLength !== 8) return false;
        const pattern = new RegExp('a(b+)', 'g');
        if (pattern.exec('abb')[1] !== 'bb' || pattern.lastIndex !== 3) return false;
        function factory(x, y, z) {
            const base = { get offset() { return this.value; } };
            return {
                __proto__: base, value: 10,
                pair: () => ++x + y,
                triple: () => x + y + z,
                method() { return super.offset + ++x + y + z; },
                *steps() { yield super.offset + x; yield ++y + z; }
            };
        }
        const first = factory(1, 2, 3), second = factory(4, 5, 6);
        const steps = first.steps();
        if (steps.next().value !== 11 || first.pair() !== 4 || first.method() !== 18 ||
            steps.next().value !== 6 || first.triple() !== 9 || second.method() !== 26) return false;
        class Branded {
            #sum() { return first.triple() + second.pair(); }
            read() { return this.#sum(); }
        }
        if (new Branded().read() !== 20) return false;
        try { Branded.prototype.read.call({}); return false; } catch (error) {
            if (!(error instanceof TypeError)) return false;
        }
        // Use a non-strict function so arguments aliases the parameter.
        const mapped = Function('a', 'b', `
            let local = 10;
            const update = () => ++local + ++b;
            arguments[1] = 4;
            if (update() !== 16 || arguments[1] !== 5) throw Error('open binding');
            return [arguments, update];
        `);
        const [args, update] = mapped(1, 2);
        args[1] = 7;
        if (update() !== 20 || args[1] !== 8 || args[0] !== 1) return false;
        function* suspended(x) { yield () => ++x; return x; }
        const iterator = suspended(6), increment = iterator.next().value;
        return new Child().n === 16 && increment() === 7 && iterator.next().value === 7 && increment() === 8;
    })())JS";
    // Preserve the constant pool, locals and captured bindings when rebuilding
    // the packed tables from bytecode, including the stripped bridge format.
    auto code = JS_Eval(ctx, source.c_str(), source.size(), "closures.js", JS_EVAL_FLAG_COMPILE_ONLY);
    CHECK(!JS_IsException(code));
    for (int i = 0; i < 8; ++i) {
        auto program = JS_DupValue(ctx, code);
        if (i % 2) {
            const int flags = JS_WRITE_OBJ_BYTECODE | (i & 2 ? JS_WRITE_OBJ_STRIP_DEBUG : 0);
            size_t size = 0;
            auto* bytes = JS_WriteObject(ctx, &size, program, flags);
            JS_FreeValue(ctx, program);
            CHECK(bytes && size);
            program = JS_ReadObject(ctx, bytes, size, JS_READ_OBJ_BYTECODE);
            js_free(ctx, bytes);
            CHECK(!JS_IsException(program));
        }
        auto result = JS_EvalFunction(ctx, program);
        CHECK(JS_IsBool(result) && JS_ToBool(ctx, result));
        JS_FreeValue(ctx, result);
        JS_RunGC(rt);
    }
    JS_FreeValue(ctx, code);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
}

void growing_source() {
    auto* rt = JS_NewRuntime();
    CHECK(rt);
    auto* ctx = JS_NewContext(rt);
    CHECK(ctx);
    // Enough entropy to force several growth steps. The heap can hold the
    // packed result plus scratch, but cannot reserve 75% of the input.
    std::string inner = "function child(){/*";
    uint32_t state = 1;
    for (int i = 0; i < 1024 * 1024; ++i) {
        state = state * 1664525u + 1013904223u;
        inner += char('a' + (state >> 29));
    }
    inner += "*/return 42}";
    const auto source = "(function outer(){return " + inner + "})()";
    JSMemoryUsage before{}, after{};
    JS_ComputeMemoryUsage(rt, &before);
    JS_SetMemoryLimit(rt, before.malloc_size + 720 * 1024);
    auto child = JS_Eval(ctx, source.data(), source.size(), "grow.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(JS_IsFunction(ctx, child));
    JS_ComputeMemoryUsage(rt, &after);
    CHECK(after.malloc_size - before.malloc_size > 350 * 1024);
    JS_SetMemoryLimit(rt, 0);
    auto* text = JS_ToCString(ctx, child);
    CHECK(text && inner == text);
    JS_FreeCString(ctx, text);
    JS_FreeValue(ctx, child);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
}

void shared_source(bool packed) {
    auto* rt = JS_NewRuntime();
    CHECK(rt);
    auto* ctx = JS_NewContext(rt);
    CHECK(ctx);
    // Both plain and packed slices outlive the parent and input. Start the
    // packed slice near a chunk boundary and span multiple complete chunks.
    const std::string inner = "function child(){/*" + std::string(packed ? 35000 : 70, 'x') + "π*/return 42}";
    std::string source = "(function outer(){/*" + std::string(packed ? 16320 : 10, 'a') +
        "*/return function middle(){return " + inner + "}/*" + std::string(packed ? 30000 : 10, 'b') + "*/})()()";
    JSMemoryUsage before{}, after{};
    JS_ComputeMemoryUsage(rt, &before);
    auto code = JS_Eval(ctx, source.c_str(), source.size(), "packed.js", JS_EVAL_FLAG_COMPILE_ONLY);
    CHECK(!JS_IsException(code));
    JS_ComputeMemoryUsage(rt, &after);
    CHECK(after.malloc_size - before.malloc_size < 32768);
    source.assign(source.size(), '!');
    size_t size = 0;
    auto* bytes = JS_WriteObject(ctx, &size, code, JS_WRITE_OBJ_BYTECODE);
    CHECK(bytes && size);
    auto restored = JS_ReadObject(ctx, bytes, size, JS_READ_OBJ_BYTECODE);
    js_free(ctx, bytes);
    CHECK(!JS_IsException(restored));
    for (auto program : {code, restored}) {
        auto child = JS_EvalFunction(ctx, program);
        CHECK(JS_IsFunction(ctx, child));
        JS_RunGC(rt);
        auto stringify = JS_GetPropertyStr(ctx, child, "toString");
        CHECK(JS_IsFunction(ctx, stringify));
        JS_SetMemoryLimit(rt, 1);
        CHECK(JS_IsException(JS_Call(ctx, stringify, child, 0, nullptr)));
        JS_SetMemoryLimit(rt, 12u * 1024 * 1024);
        JS_FreeValue(ctx, JS_GetException(ctx));
        auto string = JS_Call(ctx, stringify, child, 0, nullptr);
        CHECK(JS_IsString(string));
        auto* text = JS_ToCString(ctx, string);
        CHECK(text && inner == text);
        JS_FreeCString(ctx, text);
        JS_FreeValue(ctx, string);
        JS_FreeValue(ctx, stringify);

        auto result = JS_Call(ctx, child, JS_UNDEFINED, 0, nullptr);
        CHECK(JS_IsNumber(result) && JS_VALUE_GET_INT(result) == 42);
        JS_FreeValue(ctx, result);
        JS_FreeValue(ctx, child);
    }
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
}

struct Checkpoints {
    unsigned stop, seen = 0;
    static int poll(JSContext*, void* opaque) {
        auto& checks = *static_cast<Checkpoints*>(opaque);
        return ++checks.seen == checks.stop;
    }
};

// Count polls without a wall clock, then cancel at each one. Compile-only
// keeps execution loop polls from hiding a missing parser checkpoint.
enum class Input { Script, Json, Module };
unsigned parse(const std::string& input, Input kind, unsigned stop = 0) {
    auto* rt = JS_NewRuntime();
    CHECK(rt);
    JS_SetMemoryLimit(rt, 12u * 1024 * 1024);
    auto* ctx = JS_NewContext(rt);
    CHECK(ctx);
    JSMemoryUsage initial{};
    JS_ComputeMemoryUsage(rt, &initial);
    Checkpoints checks{stop};
    JS_SetInterruptHandler(rt, Checkpoints::poll, &checks);
    auto result = JS_UNDEFINED;
    if (kind == Input::Json) result = JS_ParseJSON(ctx, input.c_str(), input.size(), "data.json");
    else if (kind == Input::Module) {
        if (SBL_ScanModule(ctx, input.c_str(), input.size()) < 0) result = JS_EXCEPTION;
    } else result = JS_Eval(ctx, input.c_str(), input.size(), "bundle.js",
                            JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
    JS_SetInterruptHandler(rt, nullptr, nullptr);
    if (JS_IsException(result) != (stop != 0))
        std::fprintf(stderr, "input %d, stop %u, reached %u polls\n", int(kind), stop, checks.seen);
    CHECK(JS_IsException(result) == (stop != 0));
    if (stop) {
        const auto error = JS_GetException(ctx);
        CHECK(JS_IsUncatchableError(error));
        JS_FreeValue(ctx, error);
    }
    JS_FreeValue(ctx, result);
    JS_RunGC(rt);
    JSMemoryUsage usage{};
    JS_ComputeMemoryUsage(rt, &usage);
    CHECK(usage.js_func_count == 0);
    if (stop) CHECK(usage.atom_count == initial.atom_count);
    const auto fresh = JS_Eval(ctx, "6*7", 3, "fresh.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(JS_IsNumber(fresh) && JS_VALUE_GET_INT(fresh) == 42);
    JS_FreeValue(ctx, fresh);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    return checks.seen;
}

void single_function_checkpoints() {
    // A single function has only two function boundaries (including the
    // top-level wrapper). Force interrupts during each bytecode rewrite,
    // as well as the debug-table and stack passes. Unique property names
    // expose leaked atoms on either side of a partially rewritten buffer.
    std::string input = "function bundle(obj,n){let x=0;try{\n";
    for (int i = 0; i < 2400; ++i) {
        input += "if(n){obj.k" + std::to_string(i) + "++;x+=obj?.value??0;}else{x--;}\n";
    }
    input += "}finally{obj.done=x;}return x}";
    const auto scan = parse(input, Input::Module);
    const auto full = parse(input, Input::Script);
    std::printf("single function: %u scan polls, %u full polls\n", scan, full);
    // The lexer sees fewer than 70,000 tokens. A scan finishes after
    // resolving names, while a full compile must keep polling past that.
    CHECK(scan > 8 && full > scan + 5);
    for (unsigned i = 1; i <= scan; ++i) CHECK(parse(input, Input::Module, i) == i);
    for (unsigned i = 1; i <= full; ++i) CHECK(parse(input, Input::Script, i) == i);
}

void module_validation() {
    // Check the worker against normal compilation, including errors found
    // during scope resolution after a successful parse.
    for (std::string input : {
        "export const answer = 42; throw new Error('must not run')",
        "class C { #x = 1; m() { return () => this.#x } } export {C}",
        "const f = (x = 1) => () => eval('x'); export default await f()?.()",
        "let x; {let x; function y() { return x; }} export {x as default}",
        "export default /(?<item>[a-z]+)/u; import('./dynamic.js')",
        "export { missing };", "function f() { return this.#missing; }",
        "class C { #x; get() { return () => this.#y } }", "class C { #x; #x; }",
        "let x = 1; const x = 2;", "function f(a,a) {}", "export default /[/;",
        "export default 1; export default 2;", "with ({}) {}", "return 1;"}) {
        auto* rt = JS_NewRuntime();
        CHECK(rt);
        auto* ctx = JS_NewContextRaw(rt);
        CHECK(ctx);
        JS_AddIntrinsicRegExpCompiler(ctx);
        const bool accepted = SBL_ScanModule(ctx, input.c_str(), input.size()) == 0;
        if (!accepted) JS_FreeValue(ctx, JS_GetException(ctx));
        JSMemoryUsage usage{};
        JS_ComputeMemoryUsage(rt, &usage);
        CHECK(!usage.js_func_count && !usage.js_func_code_size && !usage.js_func_pc2line_count);
        JS_FreeContext(ctx);
        ctx = JS_NewContext(rt);
        CHECK(ctx);
        auto full = JS_Eval(ctx, input.c_str(), input.size(), "full.js", JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
        CHECK(accepted == !JS_IsException(full));
        JS_FreeValue(ctx, full);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
    }
}

void branch_offsets() {
    auto* rt = JS_NewRuntime();
    CHECK(rt);
    JS_SetMemoryLimit(rt, 12u * 1024 * 1024);
    auto* ctx = JS_NewContext(rt);
    CHECK(ctx);
    // Mix shortened forward jumps with backward loops, catch/finally,
    // lexical closures and with-scope jumps whose operands follow an atom.
    for (int count : {1, 6, 17, 31, 63, 128, 12000}) {
        std::string input = R"JS((function test() {
            let x = 0;
            for (let i=0; i<3; ++i) {
                try {
                    if (i===1) throw 13;
                    if (i===0) { x++;x++;x++;x++;x++;x++; }
                    if (i===2) {
        )JS";
        for (int i = 0; i < count; ++i) input += "x++;\n";
        input += R"JS(}
                } catch(e) { x+=e; continue; }
                finally { x+=2; }
                with({n: 5}) { x += n; }
            }
            return (()=>x)();
        })())JS";
        auto code = JS_Eval(ctx, input.c_str(), input.size(), "branches.js", JS_EVAL_FLAG_COMPILE_ONLY);
        CHECK(!JS_IsException(code));
        size_t bytes = 0;
        auto* data = JS_WriteObject(ctx, &bytes, code, JS_WRITE_OBJ_BYTECODE);
        CHECK(data && bytes);
        auto restored = JS_ReadObject(ctx, data, bytes, JS_READ_OBJ_BYTECODE);
        js_free(ctx, data);
        CHECK(!JS_IsException(restored));
        for (auto program : {code, restored}) {
            auto result = JS_EvalFunction(ctx, program);
            CHECK(JS_IsNumber(result) && JS_VALUE_GET_INT(result) == count + 35);
            JS_FreeValue(ctx, result);
        }
    }
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
}

void debug_positions(bool large) {
    auto* rt = JS_NewRuntime();
    CHECK(rt);
    JS_SetMemoryLimit(rt, 12u * 1024 * 1024);
    auto* ctx = JS_NewContext(rt);
    CHECK(ctx);
    const int statements = large ? 3500 : 3;
    std::string source = "(function outer(){\nfunction inner(n){\n";
    for (int i = 0; i < statements; ++i) source += i % 10 ? "n += 1;\n" : "if(n) {n++;n++;n++;n++;n++;n++;}\n";
    source += "throw new Error('marker');\n}\nreturn inner(0);\n})()";
    auto code = JS_Eval(ctx, source.c_str(), source.size(), "lines.js",
                        JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
    CHECK(!JS_IsException(code));
    JSMemoryUsage usage{};
    JS_ComputeMemoryUsage(rt, &usage);
    CHECK(usage.js_func_pc2line_count && (usage.js_func_pc2line_size > 4096) == large);
    size_t bytes = 0;
    auto* data = JS_WriteObject(ctx, &bytes, code, JS_WRITE_OBJ_BYTECODE);
    CHECK(data && bytes);
    auto restored = JS_ReadObject(ctx, data, bytes, JS_READ_OBJ_BYTECODE);
    js_free(ctx, data);
    CHECK(!JS_IsException(restored));
    // Deserialized functions own separate line tables. Both paths must retain
    // the original line number and release all their storage after execution.
    for (auto program : {code, restored}) {
        CHECK(JS_IsException(JS_EvalFunction(ctx, program)));
        auto error = JS_GetException(ctx);
        auto stack = JS_GetPropertyStr(ctx, error, "stack");
        const auto* text = JS_ToCString(ctx, stack);
        CHECK(text && std::string(text).find("lines.js:" + std::to_string(statements + 3) + ":") != std::string::npos);
        JS_FreeCString(ctx, text);
        JS_FreeValue(ctx, stack);
        JS_FreeValue(ctx, error);
        JS_RunGC(rt);
    }
    JS_ComputeMemoryUsage(rt, &usage);
    CHECK(!usage.js_func_count && !usage.js_func_pc2line_count);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
}

void disposal_labels() {
    auto* rt = JS_NewRuntime();
    CHECK(rt);
    auto* ctx = JS_NewContext(rt);
    CHECK(ctx);
    const std::string input = R"JS(
        let log = "";
        function resource(id) {
            return { [Symbol.dispose]() { log += id; } };
        }
        function run() {
            using outer = resource("a");
            try {
                using first = resource("b"), second = resource("c");
                throw 42;
            } catch (e) {
                log += e;
            }
            for (using item of [resource("d"), resource("e")]) {
                log += ".";
            }
            for (using once = resource("f"); false;) {}
            return 1;
        }
        run() === 1 && log === "cb42.d.efa"
    )JS";
    auto result = JS_Eval(ctx, input.data(), input.size(), "using.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(JS_IsBool(result) && JS_ToBool(ctx, result));
    JS_FreeValue(ctx, result);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
}

void forward_label_chains() {
    auto* rt = JS_NewRuntime();
    CHECK(rt);
    JS_SetMemoryLimit(rt, 12u * 1024 * 1024);
    auto* ctx = JS_NewContext(rt);
    CHECK(ctx);
    // A chain of forward gotos is redirected by find_jump_target before the
    // first pass assigns addresses. Also exercise the label address reuse
    // across a backward loop and with-scope jumps.
    const std::string input = R"JS((function() {
        let x = 0, i = 0;
        loop: for (;;) {
            if (i === 3) break;
            i++;
            if (i === 1) continue loop;
            x += i;
        }
        return x + (() => 1)();
    })())JS";
    auto code = JS_Eval(ctx, input.c_str(), input.size(), "labels.js",
                        JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
    CHECK(!JS_IsException(code));
    size_t bytes = 0;
    auto* data = JS_WriteObject(ctx, &bytes, code, JS_WRITE_OBJ_BYTECODE);
    CHECK(data && bytes);
    auto restored = JS_ReadObject(ctx, data, bytes, JS_READ_OBJ_BYTECODE);
    js_free(ctx, data);
    CHECK(!JS_IsException(restored));
    for (auto program : {code, restored}) {
        auto result = JS_EvalFunction(ctx, program);
        CHECK(JS_IsNumber(result) && JS_VALUE_GET_INT(result) == 6);
        JS_FreeValue(ctx, result);
    }
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
}

void packed_positions() {
    auto* rt = JS_NewRuntime();
    CHECK(rt);
    JS_SetMemoryLimit(rt, 12u * 1024 * 1024);
    auto* ctx = JS_NewContext(rt);
    CHECK(ctx);
    // Exercise both packed layouts and a location too wide for either one.
    for (int line : {2, 2047, 2048, 65001}) {
        for (int column : {1, 2047, 2048, 100000}) {
            std::string source = "(function f(){" + std::string(line-1, '\n') +
                                 std::string(column-1, ' ') + "missing();})()";
            auto result = JS_Eval(ctx, source.c_str(), source.size(), "wide.js", JS_EVAL_TYPE_GLOBAL);
            CHECK(JS_IsException(result));
            auto error = JS_GetException(ctx);
            auto stack = JS_GetPropertyStr(ctx, error, "stack");
            const auto* text = JS_ToCString(ctx, stack);
            const auto position = "wide.js:" + std::to_string(line) + ":" + std::to_string(column) + ")";
            if (text && std::string_view(text).find(position) == std::string_view::npos)
                std::fprintf(stderr, "Expected %s in %s\n", position.c_str(), text);
            CHECK(text && std::string_view(text).find(position) != std::string_view::npos);
            JS_FreeCString(ctx, text);
            JS_FreeValue(ctx, stack);
            JS_FreeValue(ctx, error);
        }
    }
    JS_RunGC(rt);
    // The simultaneous parse and rewrite buffers used to exceed the page heap.
    std::string source = "(function run(x,n){";
    for (int i = 0; i < 140000; ++i) source += "x+=n;";
    source += "return x;})(1,3)";
    auto result = JS_Eval(ctx, source.c_str(), source.size(), "large.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(JS_IsNumber(result) && JS_VALUE_GET_INT(result) == 420001);
    JS_FreeValue(ctx, result);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
}
}

int main() {
    completed_class_bodies();
    completed_definitions();
    discarded_compiler_tables();
    collector_regions();
    compiler_recovery();
    local_indices();
    weak_targets();
    value_roundtrips();
    property_transitions();
    inferred_constructor_names();
    closure_storage();
    collect_suspended_bindings();
    growing_source();
    shared_source(false);
    shared_source(true);
    const std::string bundle = "function pack(){/*" + std::string(120000, 'a') +
                               "*/return function nested(){return 42}}";
    const auto stops = parse(bundle, Input::Script);
    CHECK(stops >= 7);
    for (unsigned i = 1; i <= stops; ++i) CHECK(parse(bundle, Input::Script, i) >= i);
    packed_positions();
    single_function_checkpoints();
    branch_offsets();
    disposal_labels();
    forward_label_chains();
    module_validation();
    debug_positions(false);
    debug_positions(true);
    std::string script = "(function bundle(n){return [", json = "[";
    for (int i = 0; i < 1400; ++i) script += "function inner(x){return n+x},";
    script += "]})(1)";
    for (int i = 0; i < 6000; ++i) json += R"({"s":"text","x":[1,2]},)";
    json.back() = ']';
    for (auto kind : {Input::Script, Input::Json, Input::Module}) {
        const auto& input = kind == Input::Json ? json : script;
        const auto polls = parse(input, kind);
        std::printf("input %d: %u polls\n", int(kind), polls);
        // The JS lexer alone sees fewer than 20,000 tokens. More polls
        // must come from the pass compiling the nested functions.
        CHECK(polls >= 6);
        for (unsigned i = 1; i <= polls; ++i) CHECK(parse(input, kind, i) >= i);
    }
}
