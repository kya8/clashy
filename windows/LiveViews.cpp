#include "pch.h"
#include "MainWindow.xaml.h"
#include <winrt/Windows.System.h>
#include <winrt/Windows.Data.Json.h>

namespace winrt::Clashy::implementation {
using namespace Microsoft::UI::Xaml;
using namespace Microsoft::UI::Xaml::Controls;
using clashy::Client;
using std::wstring;
using std::wstring_view;

static Visibility shown(bool visible) {
    return visible ? Visibility::Visible : Visibility::Collapsed;
}

static hstring log_message(clashy::LogEntry const& entry) {
    using namespace Windows::Data::Json;
    JsonValue parsed{nullptr};
    if (entry.level != L"CORE" && entry.message.starts_with(L'"') &&
        JsonValue::TryParse(entry.message, parsed) && parsed.ValueType() == JsonValueType::String)
        return parsed.GetString();
    return hstring(entry.message);
}

void WorkspaceView::setup_text() {
    Follow().IsOn(prefs.follow);
    LogLevel().SelectedIndex(prefs.log_level);
    LogLevel().SelectionChanged(listen([this](auto&&, auto&&) {
        prefs.log_level = LogLevel().SelectedIndex();
        show_text();
    }));
    Follow().Toggled(listen([this](auto&&, auto&&) {
        prefs.follow = Follow().IsOn();
        show_text();
    }));
    ClearLogs().Click(listen([this](auto&&, auto&&) { owner.submit(Client::clear_logs()); }));
    RuleRows().ContainerContentChanging(listen([this](auto&&, ContainerContentChangingEventArgs const& args) {
        if (args.InRecycleQueue() || args.ItemIndex() < 0 ||
            static_cast<size_t>(args.ItemIndex()) >= rule_page.rows.size()) return;
        auto const& rule = rule_page.rows[args.ItemIndex()];
        auto grid = args.ItemContainer().ContentTemplateRoot().as<Grid>();
        auto cells = grid.Children();
        cells.GetAt(0).as<TextBlock>().Text(to_hstring(rule.order));
        cells.GetAt(1).as<TextBlock>().Text(rule.type);
        cells.GetAt(2).as<TextBlock>().Text(rule.value.empty() ? L"—" : rule.value);
        cells.GetAt(3).as<TextBlock>().Text(rule.policy);
        ToolTipService::SetToolTip(grid, box_value(hstring(rule.type + L" · " + rule.value + L" → " + rule.policy)));
        args.Handled(true);
    }));
    RefreshRules().Click(listen([this](auto&&, auto&&) { load_rules(rule_page.index, true); }));
    Filter().TextChanged(listen([this](auto&&, auto&&) {
        if (loading_text) return;
        if (prefs.page == L"Logs") {
            prefs.log_filter = Filter().Text();
            show_text();
        } else if (prefs.page == L"Rules") {
            prefs.rule_filter = Filter().Text();
            load_rules(0);
        }
    }));
    Previous().Click(listen([this](auto&&, auto&&) { if (rule_page.index) load_rules(rule_page.index - 1); }));
    Next().Click(listen([this](auto&&, auto&&) { load_rules(rule_page.index + 1); }));
    FirstPage().Click(listen([this](auto&&, auto&&) { load_rules(0); }));
    LastPage().Click(listen([this](auto&&, auto&&) { load_rules(rule_page.pages() - 1); }));
    Jump().KeyDown(listen([this](auto&&, Input::KeyRoutedEventArgs const& args) {
        if (args.Key() != Windows::System::VirtualKey::Enter) return;
        args.Handled(true);
        wchar_t* end{};
        auto text = Jump().Text();
        auto number = std::wcstol(text.c_str(), &end, 10);
        if (!*end && number > 0) load_rules(static_cast<size_t>(number - 1));
        else Jump().Text(to_hstring(rule_page.index + 1));
    }));
}

void WorkspaceView::log_row(FrameworkElement const& sender, DataContextChangedEventArgs const& args) {
    if (!attached || !args.NewValue()) return;
    clashy::LogEntry entry(unbox_value<hstring>(args.NewValue()));
    auto cells = sender.as<Grid>().Children();
    cells.GetAt(0).as<TextBlock>().Text(entry.time);
    auto level = cells.GetAt(1).as<TextBlock>();
    level.Text(entry.level);
    auto key = entry.level == L"ERROR" ? L"ErrorLevel" :
               entry.level == L"WARNING" ? L"WarningLevel" : L"NormalLevel";
    level.Foreground(Lines().Resources().Lookup(box_value(hstring(key))).as<Media::Brush>());
    cells.GetAt(2).as<TextBlock>().Text(log_message(entry));
}

void WorkspaceView::load_rules(size_t index, bool reload) {
    owner.generation = owner.client->observe(clashy::Monitor::rules, {wstring(prefs.rule_filter), index}, reload);
}

void WorkspaceView::show_text() {
    bool logs = Nav().SelectedItem() == Logs();
    LogTools().Visibility(shown(logs));
    Pages().Visibility(shown(!logs));
    RefreshRules().Visibility(shown(!logs));
    RuleTable().Visibility(shown(!logs));
    Lines().Visibility(shown(logs));
    if (!logs) {
        RefreshRules().IsEnabled(state.running);
        auto const& page = rule_page;
        auto start = page.index * page.capacity;
        Previous().IsEnabled(page.index > 0);
        FirstPage().IsEnabled(page.index > 0);
        Next().IsEnabled(page.index + 1 < page.pages());
        LastPage().IsEnabled(page.index + 1 < page.pages());
        PageCount().Text(std::format(L"{}–{} of {}", page.count ? start + 1 : 0, start + page.rows.size(), page.count));
        Jump().Text(to_hstring(page.index + 1));
        PageTotal().Text(std::format(L"of {}", page.pages()));
        EmptyText().Visibility(shown(!page.count));
        EmptyText().Text(!state.running ? L"Start Clash to inspect its rules." :
                         prefs.rule_filter.empty() ? L"No rules" : L"No matching rules");
        std::vector<IInspectable> rows;
        rows.reserve(page.rows.size());
        for (auto const& rule : page.rows) rows.push_back(box_value(rule.order));
        RuleRows().ItemsSource(single_threaded_vector<IInspectable>(std::move(rows)));
        if (!page.rows.empty()) RuleRows().ScrollIntoView(RuleRows().Items().GetAt(0), ScrollIntoViewAlignment::Leading);
        return;
    }

    ClearLogs().IsEnabled(!lines.empty());
    auto filter = Filter().Text();
    auto items = Lines().Items();
    uint32_t count{};
    for (auto const& line : lines) {
        if (prefs.log_level || !filter.empty()) {
            clashy::LogEntry entry(line);
            if (!entry.matches_level(prefs.log_level)) continue;
            if (!filter.empty()) {
                auto text = std::format(L"{}  {:7}  {}", entry.time, entry.level, wstring_view(log_message(entry)));
                if (FindNLSStringEx(LOCALE_NAME_USER_DEFAULT, FIND_FROMSTART | NORM_IGNORECASE,
                    text.c_str(), -1, filter.c_str(), -1, nullptr, nullptr, nullptr, 0) < 0) continue;
            }
        }
        if (count >= items.Size()) items.Append(box_value(hstring(line)));
        else if (unbox_value<hstring>(items.GetAt(count)) != line) items.SetAt(count, box_value(hstring(line)));
        ++count;
    }
    while (items.Size() > count) items.RemoveAtEnd();
    EmptyText().Visibility(shown(!count));
    EmptyText().Text(lines.empty() ? L"No log messages" : L"No matching messages");
    if (count && prefs.follow) Lines().ScrollIntoView(items.GetAt(count - 1));
}
}
