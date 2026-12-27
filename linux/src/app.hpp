#pragma once
#include "linux.hpp"
#include <adwaita.h>
#include <mutex>
#include <utility>

namespace clashy {
// Each closure belongs to the signal's emitter. GTK owns child widgets.
template<class R = void, class... Args, class F>
void on(gpointer emitter, const char* name, F fn) {
    auto call = +[](gpointer, Args... args, gpointer context) -> R {
        return (*static_cast<F*>(context))(args...);
    };
    g_signal_connect_data(emitter, name, G_CALLBACK(call), new F(std::move(fn)),
        [](gpointer p, GClosure*) { delete static_cast<F*>(p); }, G_CONNECT_DEFAULT);
}

template<class F> void post(F fn) {
    g_idle_add_full(G_PRIORITY_DEFAULT, [](gpointer p) -> gboolean {
        (*static_cast<F*>(p))();
        return G_SOURCE_REMOVE;
    }, new F(std::move(fn)), [](gpointer p) { delete static_cast<F*>(p); });
}

inline GtkWidget* style(GtkWidget* w, const char* name) {
    gtk_widget_add_css_class(w, name);
    return w;
}
inline void toggle_style(GtkWidget* w, const char* name, bool active) {
    if (active) gtk_widget_add_css_class(w, name);
    else gtk_widget_remove_css_class(w, name);
}
inline GtkWidget* expand(GtkWidget* w) {
    gtk_widget_set_hexpand(w, true);
    return w;
}
inline GtkWidget* row(int space = 8) { return gtk_box_new(GTK_ORIENTATION_HORIZONTAL, space); }
inline GtkWidget* column(int space = 10) { return gtk_box_new(GTK_ORIENTATION_VERTICAL, space); }
inline void add(GtkWidget* parent, GtkWidget* w) { gtk_box_append(GTK_BOX(parent), w); }
inline void clear(GtkWidget* parent) {
    while (auto w = gtk_widget_get_first_child(parent)) gtk_box_remove(GTK_BOX(parent), w);
}
inline void set_label(GtkWidget* w, string const& text) { gtk_label_set_text(GTK_LABEL(w), text.c_str()); }
inline GtkWidget* label(string const& text, const char* css = nullptr) {
    auto result = gtk_label_new(text.c_str());
    gtk_label_set_xalign(GTK_LABEL(result), 0);
    gtk_label_set_ellipsize(GTK_LABEL(result), PANGO_ELLIPSIZE_END);
    return css ? style(result,css) : result;
}
inline GtkWidget* button(string const& title, auto fn, const char* css = nullptr) {
    auto result = gtk_button_new_with_label(title.c_str());
    gtk_widget_set_valign(result, GTK_ALIGN_CENTER);
    on(result, "clicked", std::move(fn));
    return css ? style(result,css) : result;
}
inline GtkWidget* icon_button(const char* icon, const char* tip, auto fn) {
    auto result = button("",std::move(fn),"flat");
    gtk_button_set_icon_name(GTK_BUTTON(result),icon);
    gtk_widget_set_tooltip_text(result,tip);
    return result;
}
inline GtkWidget* scroll(GtkWidget* child, bool horizontal = false) {
    auto result = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(result),
        horizontal ? GTK_POLICY_AUTOMATIC : GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(result),child);
    gtk_widget_set_vexpand(result, true);
    return result;
}
GtkWidget* choice(std::initializer_list<const char*> items, int selected = 0);
string page_title(wstring_view section);
string updated(int64_t timestamp);
string icon_resource(int index);

struct Tray {
    virtual ~Tray() = default;
    virtual void refresh() = 0;
};

struct ConnectionQuery {
    wstring filter;
    Column sort = Column::download;
    bool descending = true;
};
struct SessionRows {
    std::shared_ptr<Traffic> traffic;
    std::vector<uint32_t> visible;
};
struct TargetTile {
    wstring name;
    GtkWidget *root, *select, *title, *detail, *test;
};
struct App {
    AdwApplication* application;
    std::map<GtkListItem*,TargetTile> bound_targets;
    Ref<GtkBuilder> builder;
    GtkWindow* window{};
    State state;
    std::unique_ptr<Tray> tray;
    std::unique_ptr<Client> client;
    wstring page = L"Home";
    RuleQuery query;
    uint64_t generation{};
    bool shown{}, loaded{}, syncing{}, quitting{}, proxy_pending{}, open_on_load{}, failed{};
    string pending_warning;
    std::map<wstring,GtkListBoxRow*> sidebar;

    GtkWidget* sub_list{}, *overwrite_list{}, *groups{}, *targets{}, *core_form{};
    GtkWidget* refresh_all{}, *target_search{}, *test_group{}, *core_toggle{};
    std::vector<wstring> matching_targets;
    Ref<GtkStringList> target_model;
    GtkWidget* target_summary{}, *current_target{};
    guint current_position = GTK_INVALID_LIST_POSITION;
    bool target_cards{};
    wstring selected_group;
    std::optional<Options> form_settings;
    GtkWidget* log_view{}, *follow{}, *level{}, *log_search{};
    std::vector<wstring> log;
    GtkWidget* previous{}, *next{}, *page_number{}, *session_count{}, *close_filtered{};
    Ref<GtkStringList> rule_model, session_model;
    RulePage rules;
    SessionRows sessions;
    std::mutex filter_mutex;
    ConnectionQuery filter;
    std::shared_ptr<Traffic> last_traffic;

    explicit App(AdwApplication* app) : application(app) {}
    GtkWidget* widget(const char* name) const {
        return GTK_WIDGET(gtk_builder_get_object(builder.get(),name));
    }
    void submit(Client::Job job, std::function<void()> done = {});
    void open();
    void hide();
    void quit();
    void warn(string const& message);
    void ask(string title, string body, const char* action, std::function<void(bool)> answer);
    void toggle_proxy();
    void change_page(wstring name);
    void observe(bool reload = true);
    void build_window();
    void build_sidebar();
    void refresh(bool navigation = false);
    void publish(Update);
    void receive(Update, SessionRows);
    void setup_views();
    void render_subscriptions();
    void render_overwrites();
    void render_proxies();
    void bind_target(GtkListItem* item);
    void update_target(TargetTile const& tile, Group const& group);
    void jump_to_target();
    void render_options();
    void preferences();
    void edit(Subscription);
    void edit(Overwrite);
    void setup_live();
    void render_log();
    void render_rules(RulePage);
    void render_sessions(SessionRows);
    void render_totals(Traffic const&);
};
std::unique_ptr<Tray> create_tray(App&);
}
