#include "app.hpp"
#include <clashy/network.hpp>
#include <clashy/overwrite_examples.hpp>
#include <clashy/syntax.hpp>

namespace clashy {
namespace {
GtkWidget* entry(string const& initial, const char* hint = nullptr) {
    auto w = gtk_entry_new();
    gtk_editable_set_text(GTK_EDITABLE(w),initial.c_str());
    if (hint) gtk_entry_set_placeholder_text(GTK_ENTRY(w),hint);
    gtk_widget_set_valign(w,GTK_ALIGN_CENTER);
    return w;
}
string value(GtkWidget* w) { return gtk_editable_get_text(GTK_EDITABLE(w)); }
int index(GtkWidget* w) { return gtk_drop_down_get_selected(GTK_DROP_DOWN(w)); }
bool checked(GtkWidget* w) { return gtk_check_button_get_active(GTK_CHECK_BUTTON(w)); }

GtkWidget* icon_picker(int selected) {
    auto picker = choice({"Default","Swift","Summit","Relay"},selected);
    Ref<GtkListItemFactory> factory(gtk_signal_list_item_factory_new());
    on<void,GtkListItem*>(factory.get(),"bind",[](GtkListItem* item) {
        auto name = gtk_string_object_get_string(GTK_STRING_OBJECT(gtk_list_item_get_item(item)));
        auto preview = gtk_image_new_from_resource(icon_resource(gtk_list_item_get_position(item)).c_str());
        gtk_image_set_pixel_size(GTK_IMAGE(preview),18);
        auto mark = gtk_image_new_from_icon_name("object-select-symbolic");
        g_object_bind_property(item,"selected",mark,"visible",G_BINDING_SYNC_CREATE);
        auto line = row();
        add(line,preview);
        add(line,expand(label(name)));
        add(line,mark);
        gtk_list_item_set_child(item,line);
    });
    gtk_drop_down_set_factory(GTK_DROP_DOWN(picker),factory.get());
    return picker;
}

GtkWidget* check(string const& title, bool active) {
    auto w = gtk_check_button_new_with_label(title.c_str());
    gtk_check_button_set_active(GTK_CHECK_BUTTON(w),active);
    return w;
}

GtkWidget* field(GtkWidget* parent, string const& title, GtkWidget* editor) {
    auto line = row(16);
    auto l = label(title);
    gtk_widget_set_size_request(l,145,-1);
    gtk_label_set_mnemonic_widget(GTK_LABEL(l),editor);
    add(line,l);
    add(line,expand(editor));
    add(parent,line);
    return editor;
}

GtkWidget* group(GtkWidget* parent, const char* title) {
    auto block = column(8);
    add(block,label(title,"heading"));
    auto list = style(style(column(10),"card"),"inset");
    add(block,list);
    add(parent,block);
    return list;
}

void choose(GtkWindow* window, GtkWidget* destination) {
    Ref<GtkFileDialog> picker(gtk_file_dialog_new());
    gtk_file_dialog_open(picker.get(),window,nullptr,[](GObject* object,GAsyncResult* result,gpointer data) {
        Ref<GtkWidget> edit(static_cast<GtkWidget*>(data));
        Error error;
        Ref<GFile> selected(gtk_file_dialog_open_finish(GTK_FILE_DIALOG(object),result,error));
        if (!selected) return;
        auto path = take(g_file_get_path(selected.get()));
        if (!path.empty()) gtk_editable_set_text(GTK_EDITABLE(edit.get()),path.c_str());
    },g_object_ref(destination));
}

struct Editor {
    App& app;
    AdwDialog* dialog = adw_dialog_new();
    GtkWidget* body = style(column(14),"body");
    GtkWidget* save = style(gtk_button_new_with_label("Save"),"suggested-action");
    GtkWidget* bar = adw_header_bar_new();
    Editor(App& owner, const char* title, int width, int height) : app(owner) {
        adw_dialog_set_title(dialog,title);
        adw_dialog_set_content_width(dialog,width);
        adw_dialog_set_content_height(dialog,height);
        auto toolbar = ADW_TOOLBAR_VIEW(adw_toolbar_view_new());
        adw_header_bar_set_show_end_title_buttons(ADW_HEADER_BAR(bar),false);
        adw_header_bar_set_show_start_title_buttons(ADW_HEADER_BAR(bar),false);
        adw_header_bar_pack_start(ADW_HEADER_BAR(bar),button("Cancel",[d=dialog] { adw_dialog_close(d); }));
        adw_header_bar_pack_end(ADW_HEADER_BAR(bar),save);
        adw_toolbar_view_add_top_bar(toolbar,bar);
        adw_toolbar_view_set_content(toolbar,scroll(body));
        adw_dialog_set_child(dialog,GTK_WIDGET(toolbar));
    }
    void present(auto action, bool allow_apply = false) {
        auto commit = [&app=app,d=dialog,action=std::move(action)](bool close) {
            try {
                auto job = action();
                gtk_widget_set_sensitive(GTK_WIDGET(d),false);
                adw_dialog_set_can_close(d,false);
                g_object_ref(d);
                app.client->submit(std::move(job),[&app,d,close](wstring error) {
                    post([&app,d,close,error=std::move(error)] {
                        Ref<AdwDialog> guard(d);
                        gtk_widget_set_sensitive(GTK_WIDGET(d),true);
                        adw_dialog_set_can_close(d,true);
                        if (!error.empty()) app.warn(utf8(error));
                        else if (close) adw_dialog_close(d);
                    });
                });
            } catch (std::exception const& e) { app.warn(e.what()); }
        };
        if (allow_apply)
            adw_header_bar_pack_end(ADW_HEADER_BAR(bar),button("Apply",[commit] { commit(false); }));
        on(save,"clicked",[commit] { commit(true); });
        adw_dialog_present(dialog,GTK_WIDGET(app.window));
    }
};

string content(GtkTextBuffer* buffer) {
    GtkTextIter start,end;
    gtk_text_buffer_get_bounds(buffer,&start,&end);
    return take(gtk_text_buffer_get_text(buffer,&start,&end,false));
}

void insert_example(App& app, GtkTextBuffer* buffer, const wchar_t* source) {
    auto insert = [buffer,source](bool yes) {
        if (!yes) return;
        // Keep the replacement undoable as a single edit.
        gtk_text_buffer_begin_user_action(buffer);
        GtkTextIter start,end;
        gtk_text_buffer_get_bounds(buffer,&start,&end);
        gtk_text_buffer_delete(buffer,&start,&end);
        gtk_text_buffer_insert(buffer,&start,utf8(source).c_str(),-1);
        gtk_text_buffer_end_user_action(buffer);
    };
    if (!gtk_text_buffer_get_char_count(buffer)) insert(true);
    else app.ask("Replace the current text?","This will insert the selected example.","Replace",insert);
}

void syntax(GtkTextBuffer* buffer, OverwriteMode mode) {
    GtkTextIter start,end;
    gtk_text_buffer_get_bounds(buffer,&start,&end);
    gtk_text_buffer_remove_all_tags(buffer,&start,&end);
    constexpr std::array names{"comment","string","keyword","name","number"};
    if (gtk_text_buffer_get_char_count(buffer) > 200000) return;
    auto source = wide(content(buffer));
    wstring_view rest(source);
    int offset{};
    while (!rest.empty()) {
        auto length = rest.find(L'\n');
        highlight_line(rest.substr(0,length),mode,[&](size_t a, size_t b, Token token) {
            gtk_text_buffer_get_iter_at_offset(buffer,&start,offset+a);
            gtk_text_buffer_get_iter_at_offset(buffer,&end,offset+b);
            gtk_text_buffer_apply_tag_by_name(buffer,names[int(token)],&start,&end);
        });
        if (length == rest.npos) break;
        offset += length+1;
        rest.remove_prefix(length+1);
    }
}
}

void App::edit(Subscription sub) {
    Editor form(*this,sub.id.empty() ? "Add Subscription" : "Edit Subscription",560,470);
    auto name = field(form.body,"Name",entry(utf8(sub.name)));
    auto line = field(form.body,"URL or file",row());
    auto source = entry(utf8(sub.source),"https://…");
    add(line,expand(source));
    add(line,button("Choose…",[this,source]{ choose(window,source); }));
    auto hours = field(form.body,"Auto-refresh (hours)",entry(std::to_string(sub.hours)));
    add(form.body,label("Use 0 to turn off automatic refresh.","dim-label"));
    std::map<wstring,GtkWidget*> assignments;
    if (!state.settings.overwrites().empty()) {
        auto items = group(form.body,"Overwrites");
        for (auto const& item : state.settings.overwrites()) {
            auto mark = check(item.name + (item.global ? "  ·  Global" : ""),
                              item.global || sub.overwrites.contains(item.id));
            if (item.global) gtk_widget_set_sensitive(mark,false);
            else assignments.emplace(item.id,mark);
            add(items,mark);
        }
    }
    form.present([=,id=sub.id] {
        Assignments assigned;
        for (auto const& [key,w] : assignments) if (checked(w)) assigned.insert(key);
        auto interval = parse_priority(value(hours));
        if (interval > INT_MAX) throw runtime_error("The refresh interval is too large.");
        return Client::save_subscription(id,wide(value(name)),wide(value(source)),interval,std::move(assigned));
    });
}

void App::edit(Overwrite item) {
    Editor form(*this,item.id.empty() ? "Add Overwrite" : "Edit Overwrite",690,600);
    auto name = field(form.body,"Name",entry(item.name));
    auto priority = field(form.body,"Priority",entry(std::to_string(item.priority)));
    auto type = field(form.body,"Format",choice({"YAML Overlay","JavaScript"},int(item.mode)));
    auto global = check("Apply to all subscriptions",item.global);
    auto tools = row();
    add(tools,expand(global));
    auto examples = GTK_MENU_BUTTON(gtk_menu_button_new());
    gtk_menu_button_set_label(examples,"Insert Example");
    add(tools,GTK_WIDGET(examples));
    add(form.body,tools);
    auto editor = style(gtk_text_view_new(),"code");
    gtk_text_view_set_monospace(GTK_TEXT_VIEW(editor),true);
    auto buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(editor));
    gtk_text_buffer_create_tag(buffer,"comment","foreground","#828282",nullptr);
    gtk_text_buffer_create_tag(buffer,"string","foreground","#25945a",nullptr);
    gtk_text_buffer_create_tag(buffer,"keyword","foreground","#ab63c9",nullptr);
    gtk_text_buffer_create_tag(buffer,"name","foreground","#3584e4",nullptr);
    gtk_text_buffer_create_tag(buffer,"number","foreground","#d17b12",nullptr);
    gtk_text_buffer_set_text(buffer,item.source.data(),item.source.size());
    on(buffer,"changed",[buffer,type] { syntax(buffer,OverwriteMode(index(type))); });
    auto update_format = [this,editor,buffer,type,examples] {
        auto mode = OverwriteMode(index(type));
        syntax(buffer,mode);
        auto yaml = mode == OverwriteMode::yaml;
        gtk_accessible_update_property(GTK_ACCESSIBLE(editor),GTK_ACCESSIBLE_PROPERTY_LABEL,
                                       yaml ? "YAML overlay source" : "JavaScript overwrite source",-1);
        auto menu = GTK_POPOVER(gtk_popover_new());
        auto items = column(2);
        gtk_popover_set_child(menu,items);
        for (auto const& example : yaml ? yaml_examples : javascript_examples) {
            auto choice = button(utf8(example.name),[this,menu,buffer,source=example.source] {
                gtk_popover_popdown(menu);
                insert_example(*this,buffer,source);
            },"flat");
            gtk_label_set_xalign(GTK_LABEL(gtk_button_get_child(GTK_BUTTON(choice))),0);
            add(items,choice);
        }
        gtk_menu_button_set_popover(examples,GTK_WIDGET(menu));
    };
    on<void,GParamSpec*>(type,"notify::selected",[update_format](auto){ update_format(); });
    update_format();
    auto pane = style(scroll(editor,true),"card");
    gtk_widget_set_size_request(pane,-1,230);
    add(form.body,pane);
    auto read = [=,id=item.id] {
        return Overwrite{{value(name),OverwriteMode(index(type)),content(buffer)},
            id,parse_priority(value(priority)),checked(global)};
    };
    auto test = button("Test",[this,read] {
        try {
            submit(Client::test_overwrite(read()),[this] {
                auto alert = adw_alert_dialog_new("Configuration valid","The overwrite ran on the active subscription.");
                adw_alert_dialog_add_response(ADW_ALERT_DIALOG(alert),"ok","OK");
                adw_dialog_present(alert,GTK_WIDGET(window));
            });
        } catch (std::exception const& e) { warn(e.what()); }
    });
    adw_header_bar_pack_end(ADW_HEADER_BAR(form.bar),test);
    form.present([read] { return Client::save_overwrite(read()); });
}

void App::render_options() {
    auto& o = state.settings.options;
    if (form_settings == o) return;
    form_settings = o;
    clear(core_form);
    auto list = group(core_form,"Clash core");
    auto path = entry(utf8(o.executable),"Bundled mihomo");
    add(list,path);
    auto controls = row();
    add(controls,button("Choose…",[this,path] { choose(window,path); }));
    add(controls,button("Use Bundled",[path] { gtk_editable_set_text(GTK_EDITABLE(path),""); }));
    add(controls,expand(label("Takes effect on next start","dim-label")));
    add(list,controls);
    if (!state.binary_available) add(list,label("The selected executable is missing or cannot run.","error"));
    add(list,core_toggle = button("Start Clash",[this] { submit(Client::toggle_core()); }));
    auto option = [&](string const& name, std::optional<bool> setting) {
        return field(list,name,choice({"From configuration","On","Off"},flag_index(setting)));
    };
    list = group(core_form,"Overrides");
    auto mode = field(list,"Routing mode",choice({"From configuration","Rule","Global","Direct"},mode_index(o.mode)+1));
    constexpr std::array levels{""sv,"silent"sv,"error"sv,"warning"sv,"info"sv,"debug"sv};
    auto level = field(list,"Log level",choice({"From configuration","Silent","Error","Warning","Info","Debug"},
        std::ranges::find(levels,log_level_key(o.log_level))-levels.begin()));
    auto ipv6 = option("IPv6",o.ipv6);
    auto tcp = option("TCP concurrent",o.tcp);
    list = group(core_form,"Local listeners");
    auto port = [&](const char* title, std::optional<uint16_t> initial) {
        return field(list,title,entry(port_text(initial),"From configuration"));
    };
    auto mixed = port("Mixed port",o.mixed);
    auto http = port("HTTP port",o.http);
    auto socks = port("SOCKS port",o.socks);
    auto hint = label("Leave a field empty to use the configuration. 0 to disable a port.","dim-label");
    gtk_label_set_ellipsize(GTK_LABEL(hint),PANGO_ELLIPSIZE_NONE);
    gtk_label_set_wrap(GTK_LABEL(hint),true);
    add(list,hint);
    auto lan = option("Allow LAN",o.lan);
    string ranges;
    for (auto const& cidr : o.allowed_ranges()) ranges += (ranges.empty() ? "" : "; ") + cidr;
    auto allowed = field(list,"Allowed networks",entry(ranges,"CIDRs separated by semicolons"));
    list = group(core_form,"TUN");
    auto stack_it = std::ranges::find(tun_stack_keys,o.tun_stack);
    auto stack = field(list,"Stack",choice({"From configuration","Mips","System","gVisor","Mixed"},
        stack_it == tun_stack_keys.end() ? 0 : stack_it-tun_stack_keys.begin()+1));
    auto mtu = field(list,"MTU",entry(port_text(o.tun_mtu),"From configuration"));
    auto routes = option("Auto-route",o.tun_auto_route);
    auto detect = option("Auto-detect interface",o.tun_auto_detect_interface);
    auto strict = option("Strict route",o.tun_strict_route);
    string exclusions;
    for (auto const& cidr : o.tun_exclusions) exclusions += (exclusions.empty() ? "" : "; ") + cidr;
    auto excluded = field(list,"Route exclusions",entry(exclusions,"CIDRs separated by semicolons"));
    add(list,label("Leave blank to use exclusions from the configuration.","dim-label"));
    auto actions = row();
    gtk_widget_set_halign(actions,GTK_ALIGN_END);
    add(actions,button("Revert",[this] { form_settings.reset(); render_options(); }));
    add(actions,button("Apply",[=,this] {
        try {
            Options next;
            next.executable = wide(value(path));
            next.mode = routing_mode(index(mode)-1);
            next.mixed = parse_port(value(mixed));
            next.http = parse_port(value(http));
            next.socks = parse_port(value(socks));
            next.log_level = parse_log_level(levels.at(index(level)));
            next.ipv6 = flag_value(index(ipv6));
            next.tcp = flag_value(index(tcp));
            next.lan = flag_value(index(lan));
            for (auto& network : network_list(wide(value(allowed)))) next.add_allowed(utf8(network));
            if (int i = index(stack)) next.tun_stack = tun_stack_keys.at(i-1);
            next.tun_mtu = parse_mtu(value(mtu));
            next.tun_auto_route = flag_value(index(routes));
            next.tun_auto_detect_interface = flag_value(index(detect));
            next.tun_strict_route = flag_value(index(strict));
            for (auto& network : network_list(wide(value(excluded)))) {
                auto cidr = utf8(network);
                (void)Prefix(cidr);
                next.tun_exclusions.push_back(std::move(cidr));
            }
            submit(Client::configure(std::move(next)),[this] {
                adw_toast_overlay_add_toast(ADW_TOAST_OVERLAY(widget("toasts")),adw_toast_new("Applied core settings"));
            });
        } catch (std::exception const& e) { warn(e.what()); }
    },"suggested-action"));
    add(core_form,actions);
}

void App::preferences() {
    if (!loaded) return;
    Editor form(*this,"Settings",570,620);
    auto p = state.settings.preferences;
    auto list = group(form.body,"General");
    auto add_check = [&](string const& title, bool enabled) {
        auto control = check(title,enabled);
        add(list,control);
        return control;
    };
    auto login = add_check("Launch at login in the background",state.login);
    auto minimized = add_check("Start in the background on first launch",p.minimized);
    auto close = add_check("Keep running when the window closes",p.close_to_tray);
    auto tray = add_check("Show a tray icon where supported",p.show_tray);
    auto tray_proxies = add_check("Show “Proxies” in the tray menu",p.tray_proxies);
    gtk_widget_set_margin_start(tray_proxies,24);
    g_object_bind_property(tray,"active",tray_proxies,"sensitive",G_BINDING_SYNC_CREATE);
    auto direct = add_check("Download subscriptions without a proxy",p.direct_fetch);
    list = group(form.body,"Appearance");
    auto theme = field(list,"Theme",choice({"System","Light","Dark"},p.theme));
    auto icon = field(list,"Clashy icon",icon_picker(p.icon));
    list = group(form.body,"System proxy");
    auto enable = add_check("Enable when the core starts",p.enable_proxy);
    auto restore = add_check("Restore previous settings on stop and quit",p.restore_proxy);
    auto bypass = field(list,"Bypass",entry(utf8(p.bypass)));
    add(list,label("Separate hosts and networks with semicolons.","dim-label"));
    add(list,button("Reset Bypass List",[bypass] {
        gtk_editable_set_text(GTK_EDITABLE(bypass),utf8(Preferences{}.bypass).c_str());
    }));
    list = group(form.body,"TUN");
    auto enable_tun = add_check("Enable TUN when the Clash core starts",p.enable_tun);
    auto show_tun_button = add_check("Always show the TUN button in the toolbar",p.show_tun_button);
    auto status = label("");
    gtk_label_set_selectable(GTK_LABEL(status),true);
    add(list,status);
    auto actions = row();
    auto install = gtk_button_new();
    auto remove = gtk_button_new_with_label("Remove Helper…");
    auto result = label("","success");
    auto update = [=,this] {
        auto const& helper = state.tun_helper;
        set_label(status,utf8(helper.status()));
        set_label(result,utf8(state.tun_helper_result));
        gtk_button_set_label(GTK_BUTTON(install),helper.installed ? "Update Helper…" : "Install Helper…");
        gtk_widget_set_visible(remove,helper.installed);
        gtk_widget_set_sensitive(actions,!state.tun && state.tun_transition.empty());
    };
    for (auto control : {install,remove}) {
        add(actions,control);
        on(control,"clicked",[this,list,actions,result,update,enable=control==install] {
            gtk_widget_set_sensitive(actions,false);
            set_label(result,"");
            g_object_ref(list);
            client->submit(Client::manage_tun(enable),[this,list,update](wstring error) {
                post([this,list,update,error=std::move(error)] {
                    Ref<GtkWidget> guard(list);
                    update();
                    if (!error.empty()) warn(utf8(error));
                });
            });
        });
    }
    update();
    add(actions,expand(result));
    add(list,actions);
    auto hint = label("Stop TUN before changing the helper. Administrator approval is required.","dim-label");
    gtk_label_set_ellipsize(GTK_LABEL(hint),PANGO_ELLIPSIZE_NONE);
    gtk_label_set_wrap(GTK_LABEL(hint),true);
    add(list,hint);
    list = group(form.body,"Sidebar");
    std::map<GtkWidget*,std::pair<wstring,GtkWidget*>> entries;
    for (auto const& key : p.sidebar) {
        auto line = row();
        auto mark = check(page_title(key),!p.hidden.contains(key));
        entries.emplace(line,std::pair(key,mark));
        add(line,expand(mark));
        add(line,icon_button("go-up-symbolic","Move up",[list,line] {
            if (auto above = gtk_widget_get_prev_sibling(line))
                gtk_box_reorder_child_after(GTK_BOX(list),line,gtk_widget_get_prev_sibling(above));
        }));
        add(line,icon_button("go-down-symbolic","Move down",[list,line] {
            if (auto below = gtk_widget_get_next_sibling(line))
                gtk_box_reorder_child_after(GTK_BOX(list),line,below);
        }));
        add(list,line);
    }
    form.present([=,this] {
        auto prefs = state.settings.preferences;
        prefs.close_to_tray = checked(close);
        prefs.show_tray = checked(tray);
        prefs.tray_proxies = checked(tray_proxies);
        prefs.minimized = checked(minimized);
        prefs.direct_fetch = checked(direct);
        prefs.enable_proxy = checked(enable);
        prefs.enable_tun = checked(enable_tun);
        prefs.show_tun_button = checked(show_tun_button);
        prefs.restore_proxy = checked(restore);
        prefs.bypass = wide(value(bypass));
        prefs.theme = index(theme);
        prefs.icon = index(icon);
        prefs.sidebar.clear();
        prefs.hidden.clear();
        for (auto line = gtk_widget_get_first_child(list); line; line = gtk_widget_get_next_sibling(line)) {
            auto& [key,mark] = entries.at(line);
            prefs.sidebar.push_back(key);
            if (!checked(mark)) prefs.hidden.insert(key);
        }
        if (prefs.hidden.size() == sections.size()) throw runtime_error("Keep at least one section visible.");
        return Client::Job([save=Client::preferences(std::move(prefs)),before=state.login,after=checked(login)]
                           (Client::Worker& worker) {
            if (before != after) Client::login(after)(worker);
            try { save(worker); }
            catch (...) {
                if (before != after) Client::login(before)(worker);
                throw;
            }
        });
    },true);
}
}
