#include "app.hpp"

namespace clashy {
GtkWidget* choice(std::initializer_list<const char*> items, int selected) {
    std::vector<const char*> strings(items);
    strings.push_back(nullptr);
    auto w = gtk_drop_down_new_from_strings(strings.data());
    gtk_drop_down_set_selected(GTK_DROP_DOWN(w),selected);
    gtk_widget_set_valign(w,GTK_ALIGN_CENTER);
    return w;
}

namespace {
GtkWidget* card(GtkWidget* list, string const& title, string const& subtitle) {
    auto container = style(style(row(8),"card"),"inset");
    auto texts = expand(column(4));
    add(texts,label(title,"heading"));
    auto detail = label(subtitle,"dim-label");
    gtk_widget_set_tooltip_text(detail,subtitle.c_str());
    add(texts,detail);
    add(container,texts);
    add(list,container);
    return container;
}

void empty(GtkWidget* list, const char* icon, const char* title, const char* description) {
    auto status = adw_status_page_new();
    adw_status_page_set_icon_name(ADW_STATUS_PAGE(status),icon);
    adw_status_page_set_title(ADW_STATUS_PAGE(status),title);
    adw_status_page_set_description(ADW_STATUS_PAGE(status),description);
    add(list,status);
}
}

void App::setup_views() {
    auto section = [&](const char* id, GtkWidget*& content) {
        auto body = style(column(16),"body");
        auto head = row();
        gtk_widget_set_halign(head,GTK_ALIGN_END);
        add(body,head);
        add(body,content = column());
        add(widget(id),scroll(body));
        return head;
    };
    auto head = section("subscriptions",sub_list);
    add(head,refresh_all = button("Refresh All",[this] { submit(Client::refresh_all()); }));
    add(head,button("Add Subscription",[this] { edit(Subscription{}); },"suggested-action"));
    head = section("overwrites",overwrite_list);
    add(head,button("Add Overwrite",[this] { edit(Overwrite{}); },"suggested-action"));
    core_form = style(column(18),"body");
    auto clamp = adw_clamp_new();
    adw_clamp_set_child(ADW_CLAMP(clamp),core_form);
    add(widget("clash"),scroll(clamp));

    auto pane = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_paned_set_position(GTK_PANED(pane),216);
    gtk_paned_set_start_child(GTK_PANED(pane),scroll(groups = style(column(4),"footer")));
    auto body = column(0);
    head = style(row(),"footer");
    target_search = expand(gtk_search_entry_new());
    gtk_search_entry_set_placeholder_text(GTK_SEARCH_ENTRY(target_search),"Filter targets");
    on(target_search,"search-changed",[this] { render_proxies(); });
    add(head,target_search);
    add(head,icon_button("view-grid-symbolic","Switch cards and list",[this] {
        auto prefs = state.settings.preferences;
        prefs.cards = !prefs.cards;
        submit(Client::preferences(std::move(prefs)));
    }));
    add(head,icon_button("view-refresh-symbolic","Refresh groups",[this] { observe(); }));
    add(head,test_group = button("Test Latency",[this] {
        submit(Client::test(selected_group,matching_targets));
    }));
    add(body,head);
    auto summary = style(row(),"tile");
    add(summary,target_summary = label("","dim-label"));
    current_target = button("",[this] { jump_to_target(); },"flat");
    gtk_button_set_child(GTK_BUTTON(current_target),style(label(""),"accent"));
    gtk_widget_set_halign(current_target,GTK_ALIGN_END);
    add(summary,expand(current_target));
    add(body,summary);
    targets = gtk_scrolled_window_new();
    gtk_widget_set_vexpand(targets,true);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(targets),GTK_POLICY_NEVER,GTK_POLICY_AUTOMATIC);
    add(body,targets);
    gtk_paned_set_end_child(GTK_PANED(pane),body);
    gtk_widget_set_vexpand(pane,true);
    add(widget("proxies"),pane);
}

void App::render_subscriptions() {
    auto& settings = state.settings;
    clear(sub_list);
    gtk_widget_set_sensitive(refresh_all,!state.refreshing && !settings.subscriptions.empty());
    gtk_button_set_label(GTK_BUTTON(refresh_all),state.refreshing ? "Refreshing…" : "Refresh All");
    if (settings.subscriptions.empty())
        empty(sub_list,"folder-download-symbolic","No subscriptions","Add a URL or YAML file to get started.");
    for (auto const& item : settings.subscriptions) {
        auto id = item.id;
        auto hint = updated(item.updated_seconds());
        if (item.hours) hint += std::format(" · Every {} h",item.hours);
        if (auto it = state.failures.find(id); it != state.failures.end()) hint = utf8(it->second.message);
        auto c = card(sub_list,utf8(item.name),hint);
        if (state.failures.contains(id)) style(gtk_widget_get_last_child(gtk_widget_get_first_child(c)),"error");
        if (id == settings.active) add(c,style(label("Active","badge"),"success"));
        else add(c,button("Activate",[this,id] { submit(Client::activate(id)); }));
        add(c,icon_button("view-refresh-symbolic","Refresh",[this,id] { submit(Client::refresh(id)); }));
        add(c,icon_button("document-open-symbolic","Show cached file",[this,id] { submit(Client::reveal(id)); }));
        add(c,icon_button("edit-copy-symbolic","Duplicate",[this,id] { submit(Client::duplicate(id)); }));
        add(c,icon_button("document-edit-symbolic","Edit",[this,item] { edit(item); }));
        add(c,icon_button("user-trash-symbolic","Remove",[this,id,name=utf8(item.name)] {
            ask("Remove “"+name+"”?","The source will stay in place.","Remove",
                [this,id](bool remove) { if (remove) submit(Client::remove(id)); });
        }));
    }
}

void App::render_overwrites() {
    clear(overwrite_list);
    auto const& items = state.settings.overwrites();
    if (items.empty())
        empty(overwrite_list,"text-editor-symbolic","No overwrites","Keep local changes across subscription refreshes.");
    for (auto const& item : items) {
        auto detail = std::format("{} · Priority {} · {}",item.mode == OverwriteMode::yaml ? "YAML" : "JavaScript",
            item.priority,item.global ? "All subscriptions" : "Selected subscriptions");
        auto c = card(overwrite_list,item.name,detail);
        add(c,icon_button("edit-copy-symbolic","Duplicate",[this,item] {
            auto copy = item;
            copy.id.clear();
            copy.name += " Copy";
            edit(std::move(copy));
        }));
        add(c,button("Edit",[this,id=item.id] {
            auto& list = state.settings.overwrites();
            auto it = std::ranges::find(list,id,&Overwrite::id);
            if (it != list.end()) edit(*it);
        }));
        add(c,icon_button("user-trash-symbolic","Remove",[this,id=item.id,name=item.name] {
            ask("Remove “"+name+"”?","This also removes it from all subscriptions.","Remove",
                [this,id](bool remove) { if (remove) submit(Client::remove_overwrite(id)); });
        }));
    }
}

void App::render_proxies() {
    clear(groups);
    matching_targets.clear();
    current_position = GTK_INVALID_LIST_POSITION;
    auto current = std::ranges::find(state.proxies.groups,selected_group,&Group::name);
    if (state.proxies.groups.empty()) {
        gtk_widget_set_sensitive(test_group,false);
        gtk_widget_set_visible(current_target,false);
        target_model.reset();
        auto placeholder = column();
        gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(targets),placeholder);
        set_label(target_summary,"");
        empty(placeholder,"network-transmit-receive-symbolic","No proxy groups",
            state.running ? "The active configuration has no groups." : "Start Clash to view proxy groups.");
        return;
    }
    if (current == state.proxies.groups.end()) current = state.proxies.groups.begin();
    selected_group = current->name;
    for (auto& group : state.proxies.groups) {
        auto select = button("",[this,name=group.name] {
            selected_group = name;
            gtk_editable_set_text(GTK_EDITABLE(target_search),"");
            render_proxies();
        },group.name == selected_group ? "suggested-action" : "flat");
        auto info = column(3);
        add(info,label(utf8(group.name),"heading"));
        add(info,label(utf8(group.target),"caption"));
        gtk_button_set_child(GTK_BUTTON(select),info);
        gtk_widget_set_tooltip_text(select,utf8(group.type+L" · "+group.target).c_str());
        add(groups,select);
    }
    auto cards = state.settings.preferences.cards;
    if (!target_model || cards != target_cards) {
        target_cards = cards;
        target_model.reset(gtk_string_list_new(nullptr));
        auto selection = gtk_no_selection_new(G_LIST_MODEL(g_object_ref(target_model.get())));
        auto factory = gtk_signal_list_item_factory_new();
        on<void,GtkListItem*>(factory,"bind",[this](auto item) { bind_target(item); });
        on<void,GtkListItem*>(factory,"unbind",[this](auto item) { bound_targets.erase(item); });
        auto view = cards ? gtk_grid_view_new(GTK_SELECTION_MODEL(selection),factory) :
                            gtk_list_view_new(GTK_SELECTION_MODEL(selection),factory);
        if (cards) {
            gtk_grid_view_set_min_columns(GTK_GRID_VIEW(view),1);
            gtk_grid_view_set_max_columns(GTK_GRID_VIEW(view),4);
        }
        gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(targets),style(view,"proxy-list"));
    }
    std::vector<string> names;
    auto search = take(g_utf8_casefold(gtk_editable_get_text(GTK_EDITABLE(target_search)),-1));
    bool testing{}, available{}, has_current{};
    for (auto const& name : current->targets) {
        has_current |= name == current->target;
        auto title = utf8(name);
        if (!search.empty() && !take(g_utf8_casefold(title.c_str(),-1)).contains(search)) continue;
        if (name == current->target) current_position = names.size();
        auto it = state.proxies.targets.find(name);
        bool testable = it != state.proxies.targets.end() && it->second.endpoint;
        bool checking = state.testing.contains(name);
        available |= testable;
        testing |= checking;
        if (testable) matching_targets.push_back(name);
        names.push_back(std::move(title));
    }
    // Retain GTK's scroll anchor and focus when only selection or latency changes.
    auto model = target_model.get();
    auto count = g_list_model_get_n_items(G_LIST_MODEL(model));
    bool changed = count != names.size();
    for (guint i = 0; !changed && i < count; ++i)
        changed = names[i] != gtk_string_list_get_string(model,i);
    if (changed) {
        std::vector<const char*> visible;
        visible.reserve(names.size()+1);
        for (auto const& name : names) visible.push_back(name.c_str());
        visible.push_back(nullptr);
        gtk_string_list_splice(model,0,count,visible.data());
    } else {
        for (auto const& [_,tile] : bound_targets) update_target(tile,*current);
    }
    auto target = utf8(current->target);
    gtk_widget_set_visible(current_target,!target.empty());
    gtk_widget_set_sensitive(current_target,has_current);
    set_label(gtk_button_get_child(GTK_BUTTON(current_target)),"Current · "+target);
    gtk_widget_set_tooltip_text(current_target,("Scroll to "+target).c_str());
    set_label(target_summary,std::format("{} · {} of {} targets",utf8(current->type),names.size(),current->targets.size()));
    gtk_widget_set_sensitive(test_group,available && !testing);
    gtk_button_set_label(GTK_BUTTON(test_group),testing ? "Testing…" : "Test Latency");
}

void App::jump_to_target() {
    if (!target_model) return;
    if (current_position == GTK_INVALID_LIST_POSITION) {
        gtk_editable_set_text(GTK_EDITABLE(target_search),"");
        render_proxies();
    }
    if (current_position == GTK_INVALID_LIST_POSITION) return;
    auto view = gtk_scrolled_window_get_child(GTK_SCROLLED_WINDOW(targets));
    if (target_cards)
        gtk_grid_view_scroll_to(GTK_GRID_VIEW(view),current_position,GTK_LIST_SCROLL_NONE,nullptr);
    else
        gtk_list_view_scroll_to(GTK_LIST_VIEW(view),current_position,GTK_LIST_SCROLL_NONE,nullptr);
}

void App::bind_target(GtkListItem* item) {
    auto current = std::ranges::find(state.proxies.groups,selected_group,&Group::name);
    if (current == state.proxies.groups.end()) return;
    auto title = gtk_string_object_get_string(GTK_STRING_OBJECT(gtk_list_item_get_item(item)));
    auto name = wide(title);
    auto tile = style(style(row(6),"card"),"tile");
    auto select = button("",[this,name] { submit(Client::select(selected_group,name)); },"flat");
    auto text = column(3);
    auto heading = label(title,"heading");
    auto detail = label("","dim-label");
    add(text,heading);
    add(text,detail);
    gtk_button_set_child(GTK_BUTTON(select),text);
    gtk_widget_set_tooltip_text(select,title);
    add(tile,expand(select));
    auto test = button("",[this,name] { submit(Client::test(selected_group,{name})); },"flat");
    add(tile,test);
    if (target_cards) gtk_widget_set_size_request(tile,190,-1);
    auto& bound = bound_targets[item];
    bound = {std::move(name),tile,select,heading,detail,test};
    update_target(bound,*current);
    gtk_list_item_set_child(item,tile);
}

void App::update_target(TargetTile const& tile, Group const& group) {
    auto const& name = tile.name;
    bool selected = group.target == name;
    toggle_style(tile.root,"selected",selected);
    toggle_style(tile.title,"accent",selected);
    gtk_widget_set_can_target(tile.select,group.manual() && !selected);
    gtk_widget_set_focusable(tile.select,group.manual() && !selected);
    auto it = state.proxies.targets.find(name);
    bool testable = it != state.proxies.targets.end() && it->second.endpoint;
    auto nested = testable ? state.proxies.groups.end() : std::ranges::find(state.proxies.groups,name,&Group::name);
    set_label(tile.detail,nested != state.proxies.groups.end() ? utf8(nested->target) :
                         it != state.proxies.targets.end() ? utf8(it->second.type) : "");
    gtk_widget_set_visible(tile.test,testable);
    if (!testable) return;
    auto delay = it->second.latency(group.test_url);
    bool checking = state.testing.contains(name);
    auto text = checking ? "…" : delay < 0 ? "Test" : !delay ? "Failed" : std::format("{} ms",delay);
    auto previous = gtk_button_get_label(GTK_BUTTON(tile.test));
    if (!previous || text != previous)
        gtk_button_set_label(GTK_BUTTON(tile.test),text.c_str());
    gtk_widget_set_sensitive(tile.test,!checking);
    toggle_style(tile.test,"error",delay == 0);
    toggle_style(tile.test,"warning",delay > 300);
    toggle_style(tile.test,"success",delay > 0 && delay <= 300);
}
}
