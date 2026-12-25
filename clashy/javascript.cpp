#include "javascript.hpp"
#include <chrono>
#include <memory>
#include <stdexcept>
#include <quickjs.h>

namespace clashy {
namespace {
using Clock = std::chrono::steady_clock;

constexpr char runner[] = R"js(
((source, json) => {
    "use strict";
    function freeze(value) {
        if (value && typeof value === "object") {
            for (const key of Object.keys(value)) freeze(value[key]);
            Object.freeze(value);
        }
        return value;
    }
    const input = freeze(JSON.parse(json));
    const { stringify } = JSON;
    const { isArray } = Array;
    const { getPrototypeOf, prototype } = Object;
    const { isFinite } = Number;

    const apply = Function('"use strict";\n' + source + '\n' +
        'if (typeof overwrite !== "function") throw new TypeError("Define overwrite(upstream).");\n' +
        'return overwrite;')();
    const result = apply(input);
    if (!result || typeof result !== "object" || isArray(result))
        throw new TypeError("overwrite must return a configuration object.");
    return stringify(result, function(key, value) {
        const type = typeof value;
        if (type === "undefined" || type === "function" || type === "symbol" ||
            type === "bigint" || (type === "number" && !isFinite(value)))
            throw new TypeError("The result must contain only JSON-compatible values.");
        if (value && type === "object" && !isArray(value)) {
            const parent = getPrototypeOf(value);
            if (parent !== prototype && parent !== null)
                throw new TypeError("The result must contain plain objects.");
        }
        return value;
    });
})
)js";

int interrupt(JSContext*, void* deadline) {
    return Clock::now() >= *static_cast<Clock::time_point*>(deadline);
}
}

std::string run_javascript(std::string const& source, std::string const& upstream_json) {
    using namespace std::chrono_literals;
    // No host APIs or module loader. Each overwrite gets fresh globals and a bounded heap.
    auto deadline = Clock::now() + 2s;
    std::unique_ptr<JSRuntime, decltype(&JS_FreeRuntime)> runtime(JS_NewRuntime(), JS_FreeRuntime);
    if (!runtime) throw std::bad_alloc();
    JS_SetMemoryLimit(runtime.get(), 256 * 1024 * 1024);
    JS_SetMaxStackSize(runtime.get(), 512 * 1024);
    JS_SetCanBlock(runtime.get(), false);
    JS_SetInterruptHandler(runtime.get(), interrupt, &deadline);
    std::unique_ptr<JSContext, decltype(&JS_FreeContext)> context(JS_NewContext(runtime.get()), JS_FreeContext);
    auto ctx = context.get();
    if (!ctx) throw std::bad_alloc();

    auto fn = JS_Eval(ctx, runner, sizeof(runner) - 1, "clashy://overwrite.js", JS_EVAL_TYPE_GLOBAL);
    JSValue args[]{JS_NewStringLen(ctx, source.data(), source.size()),
                   JS_NewStringLen(ctx, upstream_json.data(), upstream_json.size())};
    auto result = JS_IsException(fn) || JS_IsException(args[0]) || JS_IsException(args[1]) ?
        JS_EXCEPTION : JS_Call(ctx, fn, JS_UNDEFINED, 2, args);
    JS_FreeValue(ctx, fn);
    for (auto arg : args) JS_FreeValue(ctx, arg);

    bool failed = JS_IsException(result);
    if (failed) result = JS_GetException(ctx);
    size_t len{};
    auto release = [ctx](char const* s) { JS_FreeCString(ctx, s); };
    std::unique_ptr<char const, decltype(release)> text(JS_ToCStringLen(ctx, &len, result), release);
    JS_FreeValue(ctx, result);
    if (Clock::now() >= deadline) throw std::runtime_error("JavaScript overwrite timed out.");
    if (!text) throw std::runtime_error("Could not read the JavaScript result.");
    if (failed) throw std::runtime_error(std::string(text.get(), len));
    if (len > 32 * 1024 * 1024) throw std::runtime_error("JavaScript result exceeds 32 MiB.");
    return {text.get(), len};
}
}
