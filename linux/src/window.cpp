#include "app.hpp"

namespace clashy {
string page_title(wstring_view section) {
    return section == L"Home" ? "Overview" : utf8(wstring(section));
}

string updated(int64_t timestamp) {
    if (!timestamp) return "Never updated";
    auto value = g_date_time_new_from_unix_local(timestamp);
    if (!value) return {};
    auto text = take(g_date_time_format(value, "Updated %b %e, %H:%M"));
    g_date_time_unref(value);
    return text;
}

static const char* icon_name(int index) {
    constexpr std::array icons{app_id, "clashy-swift", "clashy-summit", "clashy-relay"};
    return icons[std::clamp(index,0,3)];
}

string icon_resource(int index) {
    return std::format("/io/github/kya8/Clashy/icons/{}/apps/{}.png",
                       index > 0 ? "512x512" : "128x128", icon_name(index));
}

void App::submit(Client::Job job, std::function<void()> done) {
    if (quitting) return;
    if (!done) return client->submit(std::move(job));
    client->submit(std::move(job), [this,done=std::move(done)](wstring error) {
        post([this,error=std::move(error),done] {
            if (error.empty()) done();
            else warn(utf8(error));
        });
    });
}

void App::warn(string const& message) {
    if (!shown) { pending_warning = message; return; }
    auto dialog = adw_alert_dialog_new("Clashy",message.c_str());
    adw_alert_dialog_add_response(ADW_ALERT_DIALOG(dialog),"ok","OK");
    adw_dialog_present(dialog,GTK_WIDGET(window));
}

void App::ask(string title, string body, const char* action, std::function<void(bool)> answer) {
    auto dialog = adw_alert_dialog_new(title.c_str(),body.c_str());
    auto alert = ADW_ALERT_DIALOG(dialog);
    adw_alert_dialog_add_responses(alert,"cancel","Cancel","accept",action,nullptr);
    adw_alert_dialog_set_response_appearance(alert,"accept",ADW_RESPONSE_DESTRUCTIVE);
    adw_alert_dialog_set_close_response(alert,"cancel");
    on<void,const char*>(alert,"response",[answer=std::move(answer)](const char* id) {
        answer(id == "accept"sv);
    });
    adw_dialog_present(dialog,GTK_WIDGET(window));
}

void App::open() {
    if (!window) build_window();
    if (!shown) {
        shown = true;
        refresh(true);
        observe();
    }
    gtk_window_present(window);
    if (!pending_warning.empty()) warn(std::exchange(pending_warning,{}));
}

void App::hide() {
    if (!state.settings.preferences.close_to_tray) return quit();
    shown = false;
    gtk_widget_set_visible(GTK_WIDGET(window),false);
    observe();
    render_sessions({});
    if (target_model) gtk_string_list_splice(target_model.get(),0,g_list_model_get_n_items(G_LIST_MODEL(target_model.get())),nullptr);
    render_rules({});
    log.clear();
    render_log();
}

void App::quit() {
    if (!client || quitting) return;
    quitting = true;
    client->shutdown();
}

void App::observe(bool reload) {
    bool paused = shown && page == L"Logs" && !gtk_check_button_get_active(GTK_CHECK_BUTTON(follow));
    generation = client->observe(shown && !paused ? monitor_for(page) : Monitor::none, query, reload);
    if (!shown || (page != L"Home" && page != L"Connections")) {
        std::lock_guard lock(filter_mutex);
        last_traffic.reset();
    }
}

static void update_proxy_controls(App const& app) {
    if (!app.shown) return;
    auto const& state = app.state;
    string reason;
    if (!state.proxy) {
        if (!desktop_supported()) reason = "System proxy control requires GNOME or KDE Plasma.";
        else if (!state.running) reason = "Start Clash to enable the system proxy.";
        else reason = utf8(state.status.proxy_error);
    }
    bool enabled = app.loaded && state.transition.empty() && !app.proxy_pending && reason.empty();
    for (auto id : {"proxy","proxy_switch"}) {
        gtk_widget_set_sensitive(app.widget(id),enabled);
        gtk_widget_set_tooltip_text(app.widget(id),reason.empty() ? nullptr : reason.c_str());
    }
}

void App::toggle_proxy() {
    if (proxy_pending || quitting) return;
    proxy_pending = true;
    refresh();
    client->submit(Client::toggle_proxy(),[this](wstring error) {
        post([this,error=std::move(error)] {
            proxy_pending = false;
            update_proxy_controls(*this);
            if (!error.empty()) warn(utf8(error));
        });
    });
}

void App::set_tun(bool enabled) {
    if (quitting || tun_pending || enabled == state.tun || !state.running || !state.tun_transition.empty()) return;
    tun_pending = true;
    refresh();
    auto complete = [this](wstring error) {
        post([this,error=std::move(error)] {
            tun_pending = false;
            refresh();
            if (!error.empty()) warn(utf8(error));
        });
    };
    if (!enabled || state.tun_helper.installed) return client->submit(Client::set_tun(enabled),complete);
    if (!shown) open();
    auto dialog = adw_alert_dialog_new("Install the TUN helper?",
        "Clashy needs administrator approval to set up the tunnel and its routes. Enabling TUN restarts the core.");
    auto alert = ADW_ALERT_DIALOG(dialog);
    adw_alert_dialog_add_responses(alert,"cancel","Cancel","install","Install and Enable",nullptr);
    adw_alert_dialog_set_response_appearance(alert,"install",ADW_RESPONSE_SUGGESTED);
    adw_alert_dialog_set_close_response(alert,"cancel");
    on<void,const char*>(alert,"response",[this,complete](const char* response) {
        if (response != "install"sv) return complete({});
        client->submit(Client::manage_tun(true),[this,complete](wstring error) {
            post([this,complete,error=std::move(error)] {
                if (quitting || !error.empty() || state.tun || !state.running) return complete(error);
                client->submit(Client::set_tun(true),complete);
            });
        });
    });
    adw_dialog_present(dialog,GTK_WIDGET(window));
}

void App::change_page(wstring name) {
    if (!shown) open();
    if (page == name) return;
    if (page == L"Connections") render_sessions({});
    if (page == L"Rules") render_rules({});
    page = std::move(name);
    refresh();
    observe();
}

void App::build_window() {
    Ref<GtkCssProvider> css(gtk_css_provider_new());
    gtk_css_provider_load_from_resource(css.get(),"/io/github/kya8/Clashy/style.css");
    gtk_style_context_add_provider_for_display(gdk_display_get_default(),GTK_STYLE_PROVIDER(css.get()),
        GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    builder.reset(gtk_builder_new_from_resource("/io/github/kya8/Clashy/window.ui"));
    window = GTK_WINDOW(widget("window"));
    gtk_window_set_application(window,GTK_APPLICATION(application));
    gtk_window_set_icon_name(window,app_id);
    g_object_bind_property(widget("toggle_sidebar"),"active",widget("split"),"show-sidebar",
        G_BINDING_BIDIRECTIONAL);
    auto breakpoint = adw_breakpoint_new(adw_breakpoint_condition_parse("max-width: 860px"));
    adw_breakpoint_add_setters(breakpoint,G_OBJECT(widget("split")),"collapsed",TRUE,
                               widget("split"),"show-sidebar",FALSE,nullptr);
    gtk_widget_set_size_request(GTK_WIDGET(window),680,440);
    adw_application_window_add_breakpoint(ADW_APPLICATION_WINDOW(window),breakpoint);
    on<gboolean>(window,"close-request",[this] { hide(); return TRUE; });
    on(widget("core"),"clicked",[this] { submit(Client::toggle_core()); });
    on(widget("proxy"),"clicked",[this] { toggle_proxy(); });
    on(widget("tun"),"clicked",[this] { set_tun(!state.tun); });
    on<gboolean,gboolean>(widget("tun_switch"),"state-set",[this](gboolean enabled) -> gboolean {
        if (syncing) return FALSE;
        set_tun(enabled);
        return TRUE;
    });
    on<gboolean,gboolean>(widget("proxy_switch"),"state-set",[this](gboolean) -> gboolean {
        if (syncing) return FALSE;
        toggle_proxy();
        return TRUE;
    });
    for (int i = 0; i < 3; ++i) {
        auto control = GTK_TOGGLE_BUTTON(widget(utf8(wstring(modes[i])).c_str()));
        on(control,"clicked",[this,i,control] {
            if (!syncing && gtk_toggle_button_get_active(control)) submit(Client::set_mode(i));
            else refresh();
        });
    }
    on(widget("goto0"),"clicked",[this] { change_page(L"Subscriptions"); });
    on(widget("goto1"),"clicked",[this] { change_page(L"Rules"); });
    on(widget("quit"),"clicked",[this] { quit(); });
    on(widget("about"),"clicked",[this] {
        auto dialog = adw_about_dialog_new();
        auto about = ADW_ABOUT_DIALOG(dialog);
        adw_about_dialog_set_application_name(about,"Clashy");
        adw_about_dialog_set_application_icon(about,icon_name(state.settings.preferences.icon));
        adw_about_dialog_set_version(about,CLASHY_REVISION);
        adw_about_dialog_set_comments(about,CLASHY_BUILD);
        adw_about_dialog_add_link(about,"Clashy on GitHub","https://github.com/kya8/clashy");
        adw_dialog_present(dialog,GTK_WIDGET(window));
    });
    on(widget("settings"),"clicked",[this] { preferences(); });
    on<void,GtkListBoxRow*>(widget("sidebar"),"row-activated",[this](auto r) {
        if (adw_overlay_split_view_get_collapsed(ADW_OVERLAY_SPLIT_VIEW(widget("split"))))
            adw_overlay_split_view_set_show_sidebar(ADW_OVERLAY_SPLIT_VIEW(widget("split")),false);
        for (auto const& [key,entry] : sidebar)
            if (entry == r) return change_page(key);
    });
    auto shortcut = [&](const char* name, const char* key, auto handler) {
        Ref<GSimpleAction> action(g_simple_action_new(name,nullptr));
        on<void,GVariant*>(action.get(),"activate",[handler](auto) { handler(); });
        g_action_map_add_action(G_ACTION_MAP(window),G_ACTION(action.get()));
        const char* keys[]{key,nullptr};
        gtk_application_set_accels_for_action(GTK_APPLICATION(application),("win."+string(name)).c_str(),keys);
    };
    shortcut("quit","<Control>q",[this]{ quit(); });
    shortcut("settings","<Control>comma",[this]{ preferences(); });
    shortcut("close","<Control>w",[this]{ gtk_window_close(window); });
    setup_views();
    setup_live();
    render_totals({});
}

void App::build_sidebar() {
    constexpr std::array icons{"view-grid-symbolic","network-transmit-receive-symbolic",
        "folder-download-symbolic","text-editor-symbolic","preferences-other-symbolic",
        "view-list-symbolic","network-wired-symbolic","utilities-terminal-symbolic"};
    auto list = GTK_LIST_BOX(widget("sidebar"));
    gtk_list_box_remove_all(list);
    sidebar.clear();
    auto const& prefs = state.settings.preferences;
    for (auto const& key : prefs.sidebar) {
        if (prefs.hidden.contains(key)) continue;
        auto entry = gtk_list_box_row_new();
        auto box = row(9);
        auto index = std::ranges::find(sections,key)-sections.begin();
        add(box,gtk_image_new_from_icon_name(icons[index]));
        add(box,label(page_title(key)));
        gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(entry),box);
        sidebar[key] = GTK_LIST_BOX_ROW(entry);
        gtk_list_box_append(list,entry);
    }
}

void App::refresh(bool navigation) {
    if (!shown) return;
    syncing = true;
    auto const& settings = state.settings;
    auto const& prefs = settings.preferences;
    if (navigation) {
        build_sidebar();
        for (auto id : {"hero","logo"}) gtk_image_set_from_resource(GTK_IMAGE(widget(id)),icon_resource(prefs.icon).c_str());
    }
    gtk_list_box_select_row(GTK_LIST_BOX(widget("sidebar")),sidebar.contains(page) ? sidebar.at(page) : nullptr);
    string name = utf8(page);
    for (auto& c : name) c = g_ascii_tolower(c);
    gtk_stack_set_visible_child(GTK_STACK(widget("pages")),widget(name.c_str()));
    set_label(widget("title"),page_title(page));
    auto busy = !loaded || !state.transition.empty();
    auto status = !loaded ? "Loading…" : busy ? utf8(state.transition)+"…" :
        state.running ? "Running" : state.failed ? "Failed" : "Stopped";
    for (auto id : {"status","badge","dot"}) {
        if (id != "dot"sv) set_label(widget(id),status);
        toggle_style(widget(id),"success",state.running);
        toggle_style(widget(id),"error",state.failed || (!state.running && state.proxy));
    }
    set_label(widget("version"),state.running ? utf8(state.status.version) :
        !state.binary_available ? "Choose a core in Clash" :
        settings.options.executable.empty() ? "Bundled mihomo" : "Custom executable");
    auto core = widget("core");
    gtk_button_set_label(GTK_BUTTON(core),state.running ? "Stop Clash" : "Start Clash");
    gtk_widget_set_sensitive(core,!busy && (state.running || (settings.current() && state.binary_available)));
    int mode = state.displayed_mode();
    for (int i = 0; i < 3; ++i) {
        auto control = widget(utf8(wstring(modes[i])).c_str());
        gtk_widget_set_sensitive(control,!busy);
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(control),i == mode);
    }
    auto proxy = widget("proxy");
    gtk_image_set_from_icon_name(GTK_IMAGE(widget("proxy_icon")),
        state.proxy ? "clashy-proxy-on-symbolic" : "clashy-proxy-off-symbolic");
    set_label(widget("proxy_label"),state.proxy ? "Proxy On" : "Proxy Off");
    toggle_style(proxy,"active",state.proxy);
    gtk_switch_set_active(GTK_SWITCH(widget("proxy_switch")),state.proxy);
    gtk_switch_set_state(GTK_SWITCH(widget("proxy_switch")),state.proxy);
    update_proxy_controls(*this);
    auto tun = widget("tun");
    gtk_widget_set_visible(tun,state.tun_button_visible());
    auto changing_tun = !state.tun_transition.empty();
    auto caption = changing_tun ? utf8(state.tun_transition)+" TUN…" : state.tun ? "TUN On" : "TUN Off";
    gtk_widget_set_visible(widget("tun_icon"),!changing_tun);
    set_label(widget("tun_label"),caption);
    toggle_style(tun,"active",state.tun && !changing_tun);
    auto tip = changing_tun ? caption : !state.running ? "Start Clash to enable TUN." :
        !state.tun_error.empty() ? utf8(state.tun_error) : state.tun ? "Disable TUN" : "Enable TUN and restart the core";
    for (auto control : {tun,widget("tun_switch")}) {
        gtk_widget_set_sensitive(control,!busy && state.running && !tun_pending && !changing_tun);
        gtk_widget_set_tooltip_text(control,tip.c_str());
    }
    gtk_switch_set_active(GTK_SWITCH(widget("tun_switch")),state.tun);
    gtk_switch_set_state(GTK_SWITCH(widget("tun_switch")),state.tun);
    auto sub = settings.current();
    set_label(widget("detail0"),sub ? utf8(sub->name) : "No subscription");
    set_label(widget("hint0"),sub ? updated(sub->updated_seconds()) : "Add a URL or file");
    set_label(widget("detail1"),mode >= 0 ? utf8(wstring(modes.at(mode))) : "Automatic");
    set_label(widget("hint1"),!state.running ? "Clash is stopped" : state.rule_count ?
        std::format("{} rules",*state.rule_count) : std::format("{} proxy groups",state.proxies.groups.size()));
    if (!state.running) {
        render_totals({});
        if (page == L"Rules") render_rules({});
        if (page == L"Connections") render_sessions({});
    }
    if (page == L"Subscriptions") render_subscriptions();
    if (page == L"Overwrites") render_overwrites();
    if (page == L"Proxies") render_proxies();
    if (page == L"Clash") {
        render_options();
        gtk_button_set_label(GTK_BUTTON(core_toggle),gtk_button_get_label(GTK_BUTTON(core)));
        gtk_widget_set_sensitive(core_toggle,gtk_widget_get_sensitive(core));
    }
    syncing = false;
}

void App::publish(Update update) {
    SessionRows rows;
    if (update.traffic) {
        auto snapshot = std::make_shared<Traffic>(std::move(*update.traffic));
        std::shared_ptr<Traffic> previous;
        ConnectionQuery selection;
        {
            std::lock_guard lock(filter_mutex);
            selection = filter;
            previous = std::exchange(last_traffic,snapshot);
        }
        if (previous) snapshot->measure_since(*previous);
        rows.traffic = snapshot;
        rows.visible = snapshot->visible(selection.filter,selection.sort,selection.descending);
    } else if (update.state && !update.state->running) {
        std::lock_guard lock(filter_mutex);
        last_traffic.reset();
    }
    post([this,u=std::move(update),rows=std::move(rows)]() mutable {
        receive(std::move(u),std::move(rows));
    });
}

void App::receive(Update update, SessionRows rows) {
    if (update.confirm_quit) {
        open();
        ask("Could not restore the system proxy",utf8(update.error),"Quit Anyway",[this](bool force) {
            if (force) client->shutdown(true);
            else { quitting = false; client->resume(); }
        });
        return;
    }
    if (update.shutdown) {
        if (!update.error.empty()) {
            auto error = utf8(update.error);
            failed = true;
            g_printerr("%s\n",error.c_str());
            notify("Clashy",error);
        }
        g_application_quit(G_APPLICATION(application));
        return;
    }
    if (update.state) {
        auto& prefs = update.state->settings.preferences;
        auto& old = state.settings.preferences;
        auto navigation = !loaded || old.sidebar != prefs.sidebar || old.hidden != prefs.hidden || old.icon != prefs.icon;
        if (!loaded || old.theme != prefs.theme)
            adw_style_manager_set_color_scheme(adw_style_manager_get_default(),
                prefs.theme == 2 ? ADW_COLOR_SCHEME_FORCE_DARK :
                prefs.theme == 1 ? ADW_COLOR_SCHEME_FORCE_LIGHT : ADW_COLOR_SCHEME_DEFAULT);
        auto& next = *update.state;
        auto tray_changed = !tray || old.icon != prefs.icon || old.tray_proxies != prefs.tray_proxies ||
            next.running != state.running || next.proxy != state.proxy || next.status.mode != state.status.mode ||
            next.tun != state.tun || next.tun_transition != state.tun_transition || next.tun_error != state.tun_error ||
            next.settings.options.mode != state.settings.options.mode ||
            next.settings.active != state.settings.active || (prefs.tray_proxies && next.proxies.groups != state.proxies.groups) ||
            !std::ranges::equal(next.settings.subscriptions,state.settings.subscriptions,[](auto& a, auto& b) {
                return a.id == b.id && a.name == b.name;
            });
        loaded = true;
        state = std::move(next);
        if (state.settings.preferences.show_tray) {
            if (!tray) tray = create_tray(*this);
            if (tray_changed) tray->refresh();
        } else tray.reset();
        if (navigation && state.settings.preferences.hidden.contains(page)) {
            for (auto& section : state.settings.preferences.sidebar) {
                if (!state.settings.preferences.hidden.contains(section)) { page = section; break; }
            }
            if (shown) observe();
        }
        if (std::exchange(open_on_load,false) && !state.settings.preferences.minimized && !shown) open();
        else refresh(navigation);
    }
    if (!update.error.empty()) {
        if (update.notice != Update::Notice::none || !shown) notify("Clashy",utf8(update.error));
        warn(utf8(update.error));
    }
    if (!shown || generation != update.generation) return;
    if (rows.traffic) {
        render_totals(*rows.traffic);
        if (page == L"Connections") render_sessions(std::move(rows));
    }
    if (update.rules) render_rules(std::move(*update.rules));
    if (update.log && log != *update.log) {
        // Keep existing rows and text selection when new lines arrive.
        auto first = std::ranges::starts_with(*update.log,log) ? log.size() : 0;
        log = std::move(*update.log);
        render_log(first);
    }
}
}
