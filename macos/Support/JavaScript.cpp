#include <clashy/javascript.hpp>
#include <JavaScriptCore/JavaScript.h>
#include <JavaScriptCore/JSStringRefCF.h>
#include <memory>
#include <stdexcept>

namespace clashy {
namespace {
template<auto release, class T>
auto own(T* value) {
    if (!value) throw std::bad_alloc();
    return std::unique_ptr<T, decltype(release)>(value, release);
}

JSValueRef argument(JSContextRef context, std::string_view text) {
    auto bytes = reinterpret_cast<UInt8 const*>(text.data());
    auto string = own<CFRelease>(CFStringCreateWithBytes(nullptr, bytes, text.size(), kCFStringEncodingUTF8, false));
    auto value = own<JSStringRelease>(JSStringCreateWithCFString(string.get()));
    return JSValueMakeString(context, value.get());
}
}

// Each overwrite runs in a fresh context inside the time-limited compiler process.
std::string run_javascript(std::string_view source, std::string_view upstream_json) {
    auto context = own<JSGlobalContextRelease>(JSGlobalContextCreate(nullptr));
    auto ctx = context.get();
    auto script = own<JSStringRelease>(JSStringCreateWithUTF8CString(javascript_runner));
    auto url = own<JSStringRelease>(JSStringCreateWithUTF8CString("clashy://overwrite.js"));
    JSValueRef exception{};
    auto value = JSEvaluateScript(ctx, script.get(), nullptr, url.get(), 1, &exception);
    auto runner = value ? JSValueToObject(ctx, value, &exception) : nullptr;
    JSValueRef args[]{argument(ctx, source), argument(ctx, upstream_json), JSValueMakeBoolean(ctx, true)};
    auto result = runner ? JSObjectCallAsFunction(ctx, runner, nullptr, 3, args, &exception) : nullptr;
    auto text = exception ? exception : result;
    auto string = text ? JSValueToStringCopy(ctx, text, nullptr) : nullptr;
    if (!string) throw std::runtime_error("Couldn’t read the JavaScript result.");
    auto output = own<JSStringRelease>(string);
    constexpr size_t limit = 32 << 20;
    if (JSStringGetLength(string) > limit) throw std::runtime_error("The JavaScript overwrite result is too large.");
    std::string json;
    json.resize_and_overwrite(JSStringGetMaximumUTF8CStringSize(string), [&](char* bytes, size_t size) {
        auto count = JSStringGetUTF8CString(string, bytes, size);
        return count ? count - 1 : 0;
    });
    if (exception) throw std::runtime_error("JavaScript overwrite failed. " + json);
    if (json.empty()) throw std::runtime_error("Couldn’t read the JavaScript result.");
    if (json.size() > limit) throw std::runtime_error("The JavaScript overwrite result is too large.");
    return json;
}
}
