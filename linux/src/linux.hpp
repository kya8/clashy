#pragma once
#include <clashy/desktop/platform.hpp>
#include <gio/gio.h>
#include <stdexcept>
#include <utility>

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

template<class F> void post(F fn) {
    g_idle_add_full(G_PRIORITY_DEFAULT, [](gpointer p) -> gboolean {
        (*static_cast<F*>(p))();
        return G_SOURCE_REMOVE;
    }, new F(std::move(fn)), [](gpointer p) { delete static_cast<F*>(p); });
}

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
