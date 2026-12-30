#include "app.hpp"
#include <cmath>

namespace clashy {
void notify(string const& title, string const& message) {
    auto bus = g_application_get_dbus_connection(g_application_get_default());
    if (!bus) return;
    auto text = take(g_markup_escape_text(message.c_str(),-1));
    g_dbus_connection_call(bus,"org.freedesktop.Notifications","/org/freedesktop/Notifications",
        "org.freedesktop.Notifications","Notify",
        g_variant_new("(susssasa{sv}i)","Clashy",0u,app_id,title.c_str(),text.c_str(),nullptr,nullptr,-1),
        nullptr,G_DBUS_CALL_FLAGS_NONE,3000,nullptr,nullptr,nullptr);
}

namespace {
constexpr auto watcher_name = "org.kde.StatusNotifierWatcher";
constexpr auto item_name = "org.kde.StatusNotifierItem";
constexpr auto menu_name = "com.canonical.dbusmenu";
constexpr auto item_path = "/StatusNotifierItem";
constexpr auto menu_path = "/Menu";

using Pixmap = std::array<guchar,32*32*4>;
enum class Badge { tun, proxy, warning };

float glyph_coverage(Badge badge, float x, float y) {
    if (badge == Badge::tun) {
        bool bar = std::abs(x) < 5 && y > -5 && y < -2;
        bool stem = std::abs(x) < 2 && y >= -2 && y < 5;
        return bar || stem;
    }
    if (badge == Badge::warning) {
        // Keep a full pixel between the stem and dot at 16px panel size.
        return std::abs(x) < 2 && ((y > -6 && y < 2) || (y > 4 && y < 6));
    }
    // Distance to each stroke of the checkmark, measured from the joint.
    auto stroke = [x=x+1,y=y-3](float dx, float dy) {
        float t = std::clamp((x*dx + y*dy) / (dx*dx + dy*dy),0.f,1.f);
        return std::hypot(x-t*dx,y-t*dy);
    };
    float distance = std::min(stroke(-3.5f,-3.5f),stroke(5.5f,-5.5f));
    return std::clamp(2.f-distance,0.f,1.f);
}

// Some panels ignore StatusNotifier overlays. Bake both badges into the ARGB icon.
void draw_badge(Pixmap& bytes, Badge badge, bool above_proxy = false) {
    constexpr std::array<guchar,3> purple{125,84,215}, green{21,161,15}, red{215,48,48};
    bool tun = badge == Badge::tun;
    auto color = tun ? purple : badge == Badge::proxy ? green : red;
    int radius = tun ? 7 : 8;
    int cx = 32 - radius, cy = above_proxy ? radius : cx;
    for (int y=std::max(0,cy-radius-2); y<std::min(32,cy+radius+2); ++y) {
        for (int x=cx-radius-2; x<32; ++x) {
            auto pixel = bytes.data() + 4*(y*32+x);
            float dx = x + 0.5f - cx, dy = y + 0.5f - cy;
            // Signed distance from the rounded T tile or circle, with a 2px gutter.
            float edge = tun ? std::hypot(std::max(0.f,std::abs(dx)-3),std::max(0.f,std::abs(dy)-3)) - 4
                             : std::hypot(dx,dy) - radius;
            if (edge >= 0.5f) {
                pixel[0] = static_cast<guchar>(pixel[0] * std::clamp(edge - 1.5f,0.f,1.f));
                continue;
            }
            float white = glyph_coverage(badge,dx,dy);
            pixel[0] = static_cast<guchar>(255 * std::min(1.f,0.5f-edge));
            for (int i=0; i<3; ++i) pixel[i+1] = static_cast<guchar>(std::lerp(color[i],255.f,white));
        }
    }
}

struct Item {
    string title;
    std::function<void()> run;
    int active = -1;
    std::vector<int> children;

    GVariant* properties() const {
        GVariantBuilder props;
        g_variant_builder_init(&props,G_VARIANT_TYPE_VARDICT);
        g_variant_builder_add(&props,"{sv}","label",g_variant_new_string(title.c_str()));
        if (!run && children.empty()) g_variant_builder_add(&props,"{sv}","enabled",g_variant_new_boolean(false));
        if (!children.empty()) g_variant_builder_add(&props,"{sv}","children-display",g_variant_new_string("submenu"));
        if (active >= 0) {
            g_variant_builder_add(&props,"{sv}","toggle-type",g_variant_new_string("checkmark"));
            g_variant_builder_add(&props,"{sv}","toggle-state",g_variant_new_int32(active));
        }
        return g_variant_builder_end(&props);
    }
};

class Indicator final : public Tray {
    App& app;
    GDBusConnection* bus;
    guint revision{}, watch{}, object{}, menu{};
    bool connected{};
    std::vector<Item> items;

    void build() {
        items.clear();
        // A panel can deliver a click from the previous layout after TUN
        // recovery. Reserve separate IDs for enabling and disabling it.
        constexpr int root = 0, tun_on = 1, tun_off = 2;
        items.resize(tun_off + 1);
        auto insert = [&](int parent,string name,std::function<void()> run = {},int active = -1) {
            int id = items.size();
            items[parent].children.push_back(id);
            items.push_back({std::move(name),std::move(run),active,{}});
            return id;
        };
        auto job = [this](Client::Job j) { return [this,j] { app.submit(j); }; };
        auto& s = app.state;
        insert(0,status());
        if (auto sub = s.settings.current()) insert(0,utf8(sub->name));
        insert(0,"Open Clashy",[this] { app.open(); });
        insert(0,s.running ? "Stop Clash" : "Start Clash",job(Client::toggle_core()));
        insert(0,"System Proxy",[this] { app.toggle_proxy(); },s.proxy);
        int id = s.tun ? tun_off : tun_on;
        items[root].children.push_back(id);
        auto& tun = items[id];
        tun.title = s.tun_transition.empty() ? "TUN" : utf8(s.tun_transition)+" TUN…";
        tun.active = s.tun;
        if (s.running && s.tun_transition.empty())
            tun.run = [this,enabled=!s.tun] { app.set_tun(enabled); };
        auto mode = insert(0,"Routing");
        for (int i=0; i<3; ++i)
            insert(mode,utf8(wstring(modes[i])),job(Client::set_mode(i)),i == s.displayed_mode());
        if (!s.settings.subscriptions.empty()) {
            auto list = insert(0,"Subscriptions");
            for (auto const& sub : s.settings.subscriptions)
                insert(list,utf8(sub.name),job(Client::activate(sub.id)),sub.id == s.settings.active);
            insert(list,"Refresh All",job(Client::refresh_all()));
        }
        if (s.settings.preferences.tray_proxies) {
            auto proxies = insert(0,"Proxies");
            for (auto const& group : s.proxies.groups) {
                if (!group.manual()) continue;
                auto list = insert(proxies,utf8(group.name));
                for (auto const& target : group.targets)
                    insert(list,utf8(target),job(Client::select(group.name,target)),target == group.target);
            }
        }
        insert(0,"Settings…",[this] { app.open(); app.preferences(); });
        insert(0,"Quit Clashy",[this] { app.quit(); });
    }

    bool valid(int id) const { return id >= 0 && size_t(id) < items.size(); }
    GVariant* layout(int id, int depth) const {
        GVariantBuilder children;
        g_variant_builder_init(&children,G_VARIANT_TYPE("av"));
        if (depth != 0)
            for (auto child : items[id].children)
                g_variant_builder_add(&children,"v",layout(child,depth < 0 ? -1 : depth-1));
        return g_variant_new("(i@a{sv}av)",id,items[id].properties(),&children);
    }

    void event(GVariant* args) {
        int id{};
        const char* action{};
        g_variant_get_child(args,0,"i",&id);
        g_variant_get_child(args,1,"&s",&action);
        if (action == "clicked"sv && valid(id) && items[id].run) items[id].run();
    }

    GVariant* invoke(string_view method, GVariant* args) {
        if (method == "Activate" || method == "SecondaryActivate" || method == "ContextMenu") app.open();
        if (method == "GetLayout") {
            int id{},depth{};
            g_variant_get_child(args,0,"i",&id);
            g_variant_get_child(args,1,"i",&depth);
            if (!valid(id)) return nullptr;
            return g_variant_new("(u@(ia{sv}av))",revision,layout(id,depth));
        }
        if (method == "AboutToShow") return g_variant_new("(b)",false);
        if (method == "AboutToShowGroup") return g_variant_new("(aiai)",nullptr,nullptr);
        if (method == "GetGroupProperties") {
            GVariantIter* ids{};
            g_variant_get_child(args,0,"ai",&ids);
            GVariantBuilder result;
            g_variant_builder_init(&result,G_VARIANT_TYPE("a(ia{sv})"));
            auto add = [&](int i) {
                if (valid(i)) g_variant_builder_add(&result,"(i@a{sv})",i,items[i].properties());
            };
            if (!g_variant_iter_n_children(ids)) for (size_t i=0; i<items.size(); ++i) add(i);
            int id{};
            while (g_variant_iter_next(ids,"i",&id)) add(id);
            g_variant_iter_free(ids);
            return g_variant_new("(a(ia{sv}))",&result);
        }
        if (method == "GetProperty") {
            int id{};
            const char* name{};
            g_variant_get(args,"(i&s)",&id,&name);
            if (!valid(id)) return nullptr;
            auto props = g_variant_ref_sink(items[id].properties());
            auto v = g_variant_lookup_value(props,name,nullptr);
            g_variant_unref(props);
            if (!v) return nullptr;
            auto result = g_variant_new("(v)",v);
            g_variant_unref(v);
            return result;
        }
        if (method == "Event") event(args);
        if (method == "EventGroup") {
            GVariantIter* events{};
            g_variant_get(args,"(a(isvu))",&events);
            while (auto e = g_variant_iter_next_value(events)) { event(e); g_variant_unref(e); }
            g_variant_iter_free(events);
            return g_variant_new("(ai)",nullptr);
        }
        return g_variant_new("()");
    }

    string status() const {
        if (app.state.proxy && !app.state.running) return "Proxy on with Clash stopped";
        if (!app.state.running) return "Clash stopped";
        string title = app.state.proxy ? "Running · Proxy on" : "Running · Proxy off";
        return title + (app.state.tun ? " · TUN on" : app.state.tun_error.empty() ? "" : " · TUN failed");
    }

    GVariant* icon() const {
        auto file = icon_resource(app.state.settings.preferences.icon);
        bool tun = app.state.tun_active();
        bool proxy = app.state.proxy;
        int size = tun || proxy ? 28 : 32;
        int top = tun && proxy ? 2 : 0;
        Ref<GdkPixbuf> image(gdk_pixbuf_new_from_resource_at_scale(file.c_str(),size,size,false,nullptr));
        GVariantBuilder images;
        g_variant_builder_init(&images,G_VARIANT_TYPE("a(iiay)"));
        if (image) {
            Pixmap bytes{};
            for (int y=0; y<size; ++y) {
                auto src = gdk_pixbuf_read_pixels(image.get()) + y*gdk_pixbuf_get_rowstride(image.get());
                for (int x=0; x<size; ++x) {
                    auto p = src + x*gdk_pixbuf_get_n_channels(image.get());
                    auto dest = bytes.data() + 4*((y+top)*32+x);
                    dest[0] = gdk_pixbuf_get_has_alpha(image.get()) ? p[3] : 255;
                    std::copy_n(p,3,dest+1);
                }
            }
            if (tun) draw_badge(bytes,Badge::tun,proxy);
            if (proxy) draw_badge(bytes,app.state.running ? Badge::proxy : Badge::warning);
            g_variant_builder_add(&images,"(ii@ay)",32,32,
                g_variant_new_fixed_array(G_VARIANT_TYPE_BYTE,bytes.data(),bytes.size(),1));
        }
        return g_variant_builder_end(&images);
    }

    GVariant* property(string_view interface, string_view key) const {
        if (interface == menu_name) {
            if (key == "Version") return g_variant_new_uint32(4);
            if (key == "IconThemePath") return g_variant_new_strv(nullptr,0);
            return g_variant_new_string(key == "Status" ? "normal" : "ltr");
        }
        if (key == "Id") return g_variant_new_string(app_id);
        if (key == "Title") return g_variant_new_string("Clashy");
        if (key == "Category") return g_variant_new_string("Communications");
        if (key == "WindowId") return g_variant_new_uint32(0);
        if (key == "Menu") return g_variant_new_object_path(menu_path);
        if (key == "ItemIsMenu") return g_variant_new_boolean(false);
        if (key == "ToolTip") return g_variant_new("(sa(iiay)ss)","",nullptr,"Clashy",status().c_str());
        bool warning = app.state.proxy && !app.state.running;
        if (key == "Status") return g_variant_new_string(warning ? "NeedsAttention" : "Active");
        if (key == "IconPixmap" || (key == "AttentionIconPixmap" && warning)) return icon();
        if (key.ends_with("Pixmap")) return g_variant_new_array(G_VARIANT_TYPE("(iiay)"),nullptr,0);
        return g_variant_new_string("");
    }

public:
    explicit Indicator(App& owner) : app(owner),bus(g_application_get_dbus_connection(G_APPLICATION(app.application))) {
        static const GDBusInterfaceVTable methods{
            .method_call = [](auto*,auto*,auto*,auto*,const char* method,GVariant* args,
                              GDBusMethodInvocation* call,gpointer context) {
                auto result = static_cast<Indicator*>(context)->invoke(method,args);
                if (result) g_dbus_method_invocation_return_value(call,result);
                else g_dbus_method_invocation_return_error(call,G_DBUS_ERROR,G_DBUS_ERROR_INVALID_ARGS,"Unknown menu item");
            },
            .get_property = [](auto*,auto*,auto*,const char* iface,const char* key,GError**,gpointer context) {
                return static_cast<Indicator*>(context)->property(iface,key);
            },
            .set_property = nullptr, .padding = {}
        };
        auto xml = g_resources_lookup_data("/io/github/kya8/Clashy/tray.xml",G_RESOURCE_LOOKUP_FLAGS_NONE,nullptr);
        auto node = g_dbus_node_info_new_for_xml(static_cast<const char*>(g_bytes_get_data(xml,nullptr)),nullptr);
        g_bytes_unref(xml);
        object = g_dbus_connection_register_object(bus,item_path,node->interfaces[0],&methods,this,nullptr,nullptr);
        menu = g_dbus_connection_register_object(bus,menu_path,node->interfaces[1],&methods,this,nullptr,nullptr);
        g_dbus_node_info_unref(node);
        watch = g_bus_watch_name_on_connection(bus,watcher_name,G_BUS_NAME_WATCHER_FLAGS_NONE,
            [](GDBusConnection* bus,auto*,auto*,gpointer data) {
                auto& tray = *static_cast<Indicator*>(data);
                tray.connected = true;
                tray.refresh();
                g_dbus_connection_call(bus,watcher_name,"/StatusNotifierWatcher",watcher_name,
                    "RegisterStatusNotifierItem",g_variant_new("(s)",item_path),nullptr,
                    G_DBUS_CALL_FLAGS_NONE,3000,nullptr,nullptr,nullptr);
            },[](auto*,auto*,gpointer data) {
                auto& tray = *static_cast<Indicator*>(data);
                tray.connected = false;
                tray.items.clear();
            },this,nullptr);
    }
    ~Indicator() override {
        if (connected)
            g_dbus_connection_emit_signal(bus,nullptr,item_path,item_name,"NewStatus",
                g_variant_new("(s)","Passive"),nullptr);
        g_bus_unwatch_name(watch);
        if (menu) g_dbus_connection_unregister_object(bus,menu);
        if (object) g_dbus_connection_unregister_object(bus,object);
    }
    void refresh() override {
        if (!connected) return;
        build();
        g_dbus_connection_emit_signal(bus,nullptr,menu_path,menu_name,"LayoutUpdated",
            g_variant_new("(ui)",++revision,0),nullptr);
        for (auto event : {"NewToolTip","NewIcon","NewAttentionIcon"})
            g_dbus_connection_emit_signal(bus,nullptr,item_path,item_name,event,nullptr,nullptr);
        g_dbus_connection_emit_signal(bus,nullptr,item_path,item_name,"NewStatus",
            g_variant_new("(s)",app.state.proxy && !app.state.running ? "NeedsAttention" : "Active"),nullptr);
    }
};
}

std::unique_ptr<Tray> create_tray(App& app) { return std::make_unique<Indicator>(app); }
}
