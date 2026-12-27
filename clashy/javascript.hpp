#pragma once
#include <string>
#include <string_view>

namespace clashy {
inline constexpr char javascript_runner[] = R"js(
((source, json, bindInput) => {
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

    // macOS runs the script inside apply(input), with upstream in its outer scope.
    // QuickJS loads declarations without arguments before calling overwrite.
    const apply = bindInput
        ? Function('"use strict";\nconst upstream = arguments[0];\nreturn function(input) {\n' + source + '\n' +
            'if (typeof overwrite !== "function") throw new TypeError("Define a function named overwrite(upstream).");\n' +
            'return overwrite(input);\n};')(input)
        : Function('"use strict";\n' + source + '\n' +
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

std::string run_javascript(std::string_view source, std::string_view upstream_json);
}
