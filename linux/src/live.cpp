#include "app.hpp"
#include <nlohmann/json.hpp>

namespace clashy {
namespace {
GtkWidget* search(const char* hint, auto fn) {
    auto w = gtk_search_entry_new();
    gtk_search_entry_set_placeholder_text(GTK_SEARCH_ENTRY(w),hint);
    on(w,"search-changed",[w,fn] { fn(wide(gtk_editable_get_text(GTK_EDITABLE(w)))); });
    return expand(w);
}

GtkWidget* table(GtkStringList* model) {
    auto selection = gtk_no_selection_new(G_LIST_MODEL(g_object_ref(model)));
    auto view = gtk_column_view_new(GTK_SELECTION_MODEL(selection));
    gtk_column_view_set_show_row_separators(GTK_COLUMN_VIEW(view),true);
    return view;
}

GtkColumnViewColumn* add_column(GtkWidget* table, const char* title, int width, auto cell) {
    auto factory = gtk_signal_list_item_factory_new();
    on<void,GtkListItem*>(factory,"bind",[cell](GtkListItem* item) {
        auto w = cell(gtk_list_item_get_position(item));
        gtk_list_item_set_child(item,w);
    });
    auto column = gtk_column_view_column_new(title,factory);
    gtk_column_view_column_set_fixed_width(column,std::abs(width));
    gtk_column_view_column_set_expand(column,width < 0);
    gtk_column_view_column_set_resizable(column,true);
    gtk_column_view_append_column(GTK_COLUMN_VIEW(table),column);
    g_object_unref(column); // The view owns the column.
    return column;
}

GtkWidget* cell(wstring const& value) {
    auto text = utf8(value);
    auto w = label(text);
    gtk_widget_set_tooltip_text(w,text.c_str());
    return w;
}

void resize(GtkStringList* model, size_t n, guint keep = 0) {
    // The immutable snapshot owns cell data. GTK only binds visible rows.
    auto count = g_list_model_get_n_items(G_LIST_MODEL(model));
    if (keep == n && count == n) return;
    std::vector<const char*> positions(n-keep+1,"");
    positions.back() = nullptr;
    gtk_string_list_splice(model,keep,count-keep,positions.data());
}

string log_message(LogEntry const& entry) {
    auto message = utf8(entry.message);
    if (entry.level != L"CORE" && message.starts_with('"')) {
        auto parsed = nlohmann::json::parse(message,nullptr,false);
        if (parsed.is_string()) return parsed.get<string>();
    }
    return message;
}

void setup_log_row(GtkListItem* item) {
    auto box = row(11);
    auto time = label("","dim-label");
    auto level = label("","log-level");
    gtk_widget_set_size_request(time,75,-1);
    gtk_widget_set_size_request(level,59,-1);
    gtk_widget_set_valign(time,GTK_ALIGN_START);
    gtk_widget_set_valign(level,GTK_ALIGN_START);
    auto message = gtk_label_new(nullptr);
    auto attrs = pango_attr_list_new();
    pango_attr_list_insert(attrs,pango_attr_insert_hyphens_new(false));
    gtk_label_set_attributes(GTK_LABEL(message),attrs);
    pango_attr_list_unref(attrs);
    gtk_label_set_xalign(GTK_LABEL(message),0);
    gtk_label_set_selectable(GTK_LABEL(message),true);
    gtk_label_set_wrap(GTK_LABEL(message),true);
    gtk_label_set_wrap_mode(GTK_LABEL(message),PANGO_WRAP_WORD_CHAR);
    add(box,time);
    add(box,level);
    add(box,expand(message));
    gtk_list_item_set_activatable(item,false);
    gtk_list_item_set_selectable(item,false);
    gtk_list_item_set_child(item,box);
}

int index_of(GtkWidget* drop) { return gtk_drop_down_get_selected(GTK_DROP_DOWN(drop)); }
}

void App::setup_live() {
    auto top = style(row(),"body");
    add(widget("rules"),top);
    add(top,search("Search rules",[this](wstring text) {
        query = {std::move(text),0};
        observe(false);
    }));
    add(top,icon_button("view-refresh-symbolic","Reload rules",[this] { observe(); }));
    previous = icon_button("go-previous-symbolic","Previous page",[this] {
        if (query.page) { --query.page; observe(false); }
    });
    next = icon_button("go-next-symbolic","Next page",[this] {
        if (query.page+1 < rules.pages()) { ++query.page; observe(false); }
    });
    add(top,icon_button("go-first-symbolic","First page",[this] { query.page = 0; observe(false); }));
    add(top,previous);
    add(top,page_number = label("","numeric"));
    add(top,next);
    add(top,icon_button("go-last-symbolic","Last page",[this] { query.page = rules.pages()-1; observe(false); }));
    rule_model.reset(gtk_string_list_new(nullptr));
    auto view = table(rule_model.get());
    add_column(view,"#",70,[this](auto i) { return label(std::to_string(rules.rows.at(i).order),"dim-label"); });
    add_column(view,"Type",170,[this](auto i) { return cell(rules.rows.at(i).type); });
    add_column(view,"Value",-230,[this](auto i) { return cell(rules.rows.at(i).value); });
    add_column(view,"Policy",175,[this](auto i) { return cell(rules.rows.at(i).policy); });
    add(widget("rules"),scroll(view,true));
    render_rules({});

    top = style(row(),"body");
    add(widget("connections"),top);
    add(top,search("Filter connections",[this](wstring text) {
        { std::lock_guard lock(filter_mutex); filter.filter = std::move(text); }
        observe(false);
    }));
    add(top,close_filtered = button("Close Matches",[this] {
        std::vector<wstring> ids;
        for (auto i : sessions.visible) ids.push_back(sessions.traffic->rows.at(i).id);
        if (!ids.empty()) submit(Client::close_connections(std::move(ids)));
    }));
    add(top,button("Close All",[this] {
        if (state.running) ask("Close all connections?","This includes sessions hidden by the filter.","Close All",
            [this](bool yes) { if (yes) submit(Client::close_all()); });
    }));
    session_model.reset(gtk_string_list_new(nullptr));
    view = style(table(session_model.get()),"data-table");
    auto session = [this](size_t i) -> Connection const& {
        return sessions.traffic->rows.at(sessions.visible.at(i));
    };
    add_column(view,"",38,[this,session](auto i) {
        return icon_button("window-close-symbolic","Close connection",[this,id=session(i).id] {
            submit(Client::close_connections({id}));
        });
    });

    // GTK tracks header clicks and arrows. Traffic::visible sorts the snapshot on the worker.
    Ref<GtkCustomSorter> header_sorter(gtk_custom_sorter_new(nullptr,nullptr,nullptr));
    std::map<GtkColumnViewColumn*,Column> keys;
    auto sortable = [&](Column key, const char* title, int width, auto bind) {
        auto column = add_column(view,title,width,bind);
        keys.emplace(column,key);
        gtk_column_view_column_set_sorter(column,GTK_SORTER(header_sorter.get()));
        if (key == filter.sort)
            gtk_column_view_sort_by_column(GTK_COLUMN_VIEW(view),column,
                filter.descending ? GTK_SORT_DESCENDING : GTK_SORT_ASCENDING);
    };
    sortable(Column::destination,"Destination",-162,[session](auto i) {
        auto& c = session(i);
        auto result = cell(c.host);
        gtk_widget_set_tooltip_text(result,utf8(c.host+L":"+c.port+L" · "+c.network+L"\n"+c.rule).c_str());
        return result;
    });
    sortable(Column::download,"Download",100,[session](auto i) { return cell(bytes(session(i).download)+L"/s"); });
    sortable(Column::upload,"Upload",100,[session](auto i) { return cell(bytes(session(i).upload)+L"/s"); });
    sortable(Column::process,"Process",100,[session](auto i) { return cell(session(i).process); });
    sortable(Column::route,"Route",134,[session](auto i) { return cell(session(i).route); });
    sortable(Column::received,"Received",92,[session](auto i) { return cell(bytes(session(i).received)); });
    sortable(Column::sent,"Sent",82,[session](auto i) { return cell(bytes(session(i).sent)); });
    auto sorter = GTK_COLUMN_VIEW_SORTER(gtk_column_view_get_sorter(GTK_COLUMN_VIEW(view)));
    on<void,GtkSorterChange>(sorter,"changed",[this,sorter,keys=std::move(keys)](auto) {
        auto column = gtk_column_view_sorter_get_primary_sort_column(sorter);
        if (!column || !client) return;
        {
            std::lock_guard lock(filter_mutex);
            filter.sort = keys.at(column);
            filter.descending = gtk_column_view_sorter_get_primary_sort_order(sorter) == GTK_SORT_DESCENDING;
        }
        observe(false);
    });
    add(widget("connections"),scroll(view,true));
    add(widget("connections"),session_count = style(label("","dim-label"),"footer"));
    render_sessions({});

    top = style(row(),"body");
    add(widget("logs"),top);
    add(top,log_search = search("Filter messages",[this](auto const&) { render_log(); }));
    add(top,level = choice({"All levels","Debug","Info","Warning","Error"}));
    on<void,GParamSpec*>(level,"notify::selected",[this](auto){ render_log(); });
    add(top,follow = gtk_check_button_new_with_label("Follow"));
    gtk_check_button_set_active(GTK_CHECK_BUTTON(follow),true);
    on(follow,"toggled",[this] {
        observe(false);
        if (gtk_check_button_get_active(GTK_CHECK_BUTTON(follow))) render_log();
    });
    add(top,button("Clear",[this] { submit(Client::clear_logs(),[this] { log.clear(); render_log(); }); }));
    log_model.reset(gtk_string_list_new(nullptr));
    auto selection = gtk_no_selection_new(G_LIST_MODEL(g_object_ref(log_model.get())));
    auto factory = gtk_signal_list_item_factory_new();
    on<void,GtkListItem*>(factory,"setup",setup_log_row);
    on<void,GtkListItem*>(factory,"bind",[this](GtkListItem* item) {
        LogEntry entry(log.at(visible_log.at(gtk_list_item_get_position(item))));
        auto time = gtk_widget_get_first_child(gtk_list_item_get_child(item));
        auto severity = gtk_widget_get_next_sibling(time);
        set_label(time,utf8(entry.time));
        set_label(severity,utf8(entry.level));
        toggle_style(severity,"warning",entry.level == L"WARNING");
        toggle_style(severity,"error",entry.level == L"ERROR");
        set_label(gtk_widget_get_next_sibling(severity),log_message(entry));
    });
    auto list = gtk_list_view_new(GTK_SELECTION_MODEL(selection),factory);
    gtk_widget_set_valign(list,GTK_ALIGN_END);
    log_pane = style(scroll(list),"log-pane");
    // GtkListView's natural height excludes wrapping. Use the measured height
    // for short histories and remeasure when the available width changes.
    auto pane = GTK_SCROLLED_WINDOW(log_pane);
    on(gtk_scrolled_window_get_hadjustment(pane),"changed",[list] {
        post([view=retain(list)] { gtk_widget_set_size_request(view.get(),-1,-1); });
    });
    auto vertical = gtk_scrolled_window_get_vadjustment(pane);
    on(vertical,"changed",[this,list,vertical] {
        auto page_size = gtk_adjustment_get_page_size(vertical);
        auto content = gtk_adjustment_get_upper(vertical);
        if (page_size < gtk_widget_get_height(log_pane) && page_size < content)
            gtk_widget_set_size_request(list,-1,int(content));
        if (page_size < content && gtk_check_button_get_active(GTK_CHECK_BUTTON(follow)))
            gtk_adjustment_set_value(vertical,content-page_size);
    });
    gtk_widget_set_overflow(log_pane,GTK_OVERFLOW_HIDDEN);
    add(widget("logs"),log_pane);
    log_empty = adw_status_page_new();
    adw_status_page_set_icon_name(ADW_STATUS_PAGE(log_empty),"utilities-terminal-symbolic");
    gtk_widget_set_vexpand(log_empty,true);
    add(widget("logs"),log_empty);
    render_log();
}

void App::render_rules(RulePage value) {
    rules = std::move(value);
    query.page = rules.index;
    gtk_widget_set_sensitive(previous,rules.index > 0);
    gtk_widget_set_sensitive(next,rules.index + 1 < rules.pages());
    set_label(page_number,state.running ? std::format("{} rules   ·   {} / {}",rules.count,
        rules.index+1,rules.pages()) : "Start Clash to view rules");
    resize(rule_model.get(),rules.rows.size());
    auto pane = gtk_widget_get_last_child(widget("rules"));
    gtk_adjustment_set_value(gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(pane)),0);
}

void App::render_sessions(SessionRows value) {
    sessions = std::move(value);
    resize(session_model.get(),sessions.visible.size());
    gtk_widget_set_sensitive(close_filtered,!sessions.visible.empty());
    set_label(session_count,sessions.traffic ? std::format("{} of {} connections     ↓ {}/s     ↑ {}/s",
        sessions.visible.size(),sessions.traffic->count,utf8(bytes(sessions.traffic->download)),
        utf8(bytes(sessions.traffic->upload))) : state.running ? "Loading…" : "Start Clash to view connections");
}

void App::render_totals(Traffic const& t) {
    set_label(widget("metric0"),utf8(bytes(t.download))+"/s");
    set_label(widget("metric1"),utf8(bytes(t.upload))+"/s");
    set_label(widget("metric2"),std::to_string(t.count));
    set_label(widget("total0"),utf8(bytes(t.received))+" received");
    set_label(widget("total1"),utf8(bytes(t.sent))+" sent");
}

void App::render_log(size_t first) {
    auto search = take(g_utf8_casefold(gtk_editable_get_text(GTK_EDITABLE(log_search)),-1));
    auto selected = index_of(level);
    if (!first) visible_log.clear();
    auto keep = visible_log.size();
    for (size_t i = first; i < log.size(); ++i) {
        if (selected || !search.empty()) {
            LogEntry entry(log[i]);
            if (!entry.matches_level(selected)) continue;
            if (!search.empty()) {
                auto text = utf8(entry.time) + "  " + utf8(entry.level) + "  " + log_message(entry);
                if (!take(g_utf8_casefold(text.c_str(),-1)).contains(search)) continue;
            }
        }
        visible_log.push_back(i);
    }
    auto list = gtk_scrolled_window_get_child(GTK_SCROLLED_WINDOW(log_pane));
    gtk_widget_set_size_request(list,-1,-1);
    resize(log_model.get(),visible_log.size(),keep);
    gtk_widget_set_visible(log_pane,!visible_log.empty());
    gtk_widget_set_visible(log_empty,visible_log.empty());
    if (visible_log.empty()) {
        auto status = ADW_STATUS_PAGE(log_empty);
        adw_status_page_set_title(status,log.empty() ? "No log messages" : "No matching messages");
        adw_status_page_set_description(status,log.empty() ? "Messages from the Clash core will appear here." :
                                                        "Try a different search or log level.");
    } else if (gtk_check_button_get_active(GTK_CHECK_BUTTON(follow))) {
        gtk_list_view_scroll_to(GTK_LIST_VIEW(list),visible_log.size()-1,GTK_LIST_SCROLL_NONE,nullptr);
    }
}
}
