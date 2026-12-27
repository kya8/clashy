#include "app.hpp"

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

void add_column(GtkWidget* table, const char* title, int width, auto cell) {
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
    g_object_unref(column);
}

GtkWidget* cell(wstring const& value) {
    auto text = utf8(value);
    auto w = label(text);
    gtk_widget_set_tooltip_text(w,text.c_str());
    return w;
}

void resize(GtkStringList* model, size_t n) {
    // The immutable snapshot owns cell data. GTK only binds visible rows.
    std::vector<const char*> positions(n+1,"");
    positions.back() = nullptr;
    gtk_string_list_splice(model,0,g_list_model_get_n_items(G_LIST_MODEL(model)),positions.data());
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
    auto sort = choice({"Destination","Download","Upload","Process","Route","Received","Sent"},1);
    on<void,GParamSpec*>(sort,"notify::selected",[this,sort](auto) {
        { std::lock_guard lock(filter_mutex); filter.sort = Column(index_of(sort)); }
        observe(false);
    });
    add(top,sort);
    auto order = gtk_toggle_button_new();
    gtk_button_set_icon_name(GTK_BUTTON(order),"view-sort-descending-symbolic");
    gtk_widget_set_tooltip_text(order,"Reverse order");
    on(order,"toggled",[this,order] {
        auto up = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(order));
        gtk_button_set_icon_name(GTK_BUTTON(order),up ? "view-sort-ascending-symbolic" : "view-sort-descending-symbolic");
        { std::lock_guard lock(filter_mutex); filter.descending = !up; }
        observe(false);
    });
    add(top,order);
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
    view = table(session_model.get());
    auto session = [this](size_t i) -> Connection const& {
        return sessions.traffic->rows.at(sessions.visible.at(i));
    };
    add_column(view,"",54,[this,session](auto i) {
        return icon_button("window-close-symbolic","Close connection",[this,id=session(i).id] {
            submit(Client::close_connections({id}));
        });
    });
    add_column(view,"Destination",-200,[session](auto i) {
        auto& c = session(i);
        auto result = cell(c.host);
        gtk_widget_set_tooltip_text(result,utf8(c.host+L":"+c.port+L" · "+c.network+L"\n"+c.rule).c_str());
        return result;
    });
    add_column(view,"Download",115,[session](auto i) { return cell(bytes(session(i).download)+L"/s"); });
    add_column(view,"Upload",115,[session](auto i) { return cell(bytes(session(i).upload)+L"/s"); });
    add_column(view,"Process",125,[session](auto i) { return cell(session(i).process); });
    add_column(view,"Route",185,[session](auto i) { return cell(session(i).route); });
    add_column(view,"Received",106,[session](auto i) { return cell(bytes(session(i).received)); });
    add_column(view,"Sent",106,[session](auto i) { return cell(bytes(session(i).sent)); });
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
    log_view = style(gtk_text_view_new(),"code");
    gtk_text_view_set_editable(GTK_TEXT_VIEW(log_view),false);
    gtk_text_view_set_monospace(GTK_TEXT_VIEW(log_view),true);
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(log_view),GTK_WRAP_WORD_CHAR);
    add(widget("logs"),scroll(log_view));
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

void App::render_log() {
    auto buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(log_view));
    auto search = take(g_utf8_casefold(gtk_editable_get_text(GTK_EDITABLE(log_search)),-1));
    auto selected = index_of(level);
    constexpr std::array levels{"","debug","info","warn","error"};
    string text;
    for (auto const& line : log) {
        auto entry = utf8(line);
        if (selected || !search.empty()) {
            auto folded = take(g_utf8_casefold(entry.c_str(),-1));
            if (!folded.contains(search) || !folded.contains(levels[selected])) continue;
        }
        text += entry + '\n';
    }
    gtk_text_buffer_set_text(buffer,text.data(),text.size());
    if (gtk_check_button_get_active(GTK_CHECK_BUTTON(follow))) {
        GtkTextIter end;
        gtk_text_buffer_get_end_iter(buffer,&end);
        auto mark = gtk_text_buffer_create_mark(buffer,nullptr,&end,false);
        gtk_text_view_scroll_to_mark(GTK_TEXT_VIEW(log_view),mark,0,false,0,1);
        gtk_text_buffer_delete_mark(buffer,mark);
    }
}
}
