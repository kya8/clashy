#pragma once
#include <clashy/desktop/platform.hpp>
#include <gio/gio.h>
#include <stdexcept>

namespace clashy {
using std::string;
using std::string_view;
using std::runtime_error;
inline constexpr char app_id[] = "io.github.kya8.Clashy";

template<class T> struct Unref {
    void operator()(T* value) const { g_object_unref(value); }
};
template<class T> using Ref = std::unique_ptr<T, Unref<T>>;
template<class T> Ref<T> retain(T* value) { return Ref<T>(static_cast<T*>(g_object_ref(value))); }

struct Error {
    GError* value{};
    ~Error() { g_clear_error(&value); }
    operator GError**() { return &value; }
    void check() const { if (value) throw runtime_error(value->message); }
};

wstring wide(string_view text);
string take(char* owned);
void integrate(bool install);
bool desktop_supported();
struct ProxyRoute {
    string address, bypass;
};
ProxyRoute subscription_proxy(bool https);
void notify(string const& title, string const& message);
}
