#include "pch.h"
#include "MainWindow.xaml.h"
namespace winrt::Clashy::implementation {
using namespace Microsoft::UI::Xaml;
using namespace Microsoft::UI::Xaml::Controls;
using clashy::Client;
using std::wstring;
using std::wstring_view;

static Visibility shown(bool visible) {
    return visible ? Visibility::Visible : Visibility::Collapsed;
}

void WorkspaceView::setup_proxies() {
    resize_groups(group_width);
    GroupDivider().DragStarted(listen([this](auto&&, auto&&) { divider_position = GroupColumn().ActualWidth(); }));
    GroupDivider().DragDelta(listen([this](auto&&, Primitives::DragDeltaEventArgs const& args) {
        // Keep tracking the pointer even when a column reaches its minimum width.
        divider_position += args.HorizontalChange();
        double width = ProxyColumns().ActualWidth() - GroupDivider().ActualWidth();
        double min_width = GroupColumn().MinWidth(), max_width = width - TargetColumn().MinWidth();
        if (min_width < max_width) resize_groups(std::clamp(divider_position, min_width, max_width) / width);
    }));
    GroupDivider().DragCompleted(listen([this](auto&&, auto&&) { save_preferences(); }));
    Groups().ContainerContentChanging(listen([this](auto&&, ContainerContentChangingEventArgs const& args) {
        if (!args.InRecycleQueue()) paint_group(args.ItemContainer(), args.ItemIndex());
    }));
    Groups().SelectionChanged(listen([this](auto&&, auto&&) {
        if (!updating) show_targets();
    }));
    ProxyFilter().Text(prefs.proxy_filter);
    ProxyFilter().TextChanged(listen([this](auto&&, auto&&) {
        prefs.proxy_filter = ProxyFilter().Text();
        show_targets();
    }));
    ProxyLayout().SelectionChanged(listen([this](auto&&, auto&&) {
        show_targets();
        save_preferences();
    }));
    CurrentTarget().Click(listen([this](auto&&, auto&&) {
        ProxyFilter().Text(L"");
        auto list = ProxyLayout().SelectedIndex() ? TargetCards().as<ListViewBase>() : Targets().as<ListViewBase>();
        if (auto selected = list.SelectedItem()) list.ScrollIntoView(selected);
    }));
    TestGroup().Click(listen([this](auto&&, auto&&) {
        owner.submit(Client::test(prefs.group, target_names));
    }));
    RefreshGroups().Click(listen([this](auto&&, auto&&) { owner.generation = owner.client->observe(clashy::monitor_for(prefs.page)); }));
    for (auto const& list : {Targets().as<ListViewBase>(), TargetCards().as<ListViewBase>()}) {
        list.ContainerContentChanging(listen([this](auto&&, ContainerContentChangingEventArgs const& args) {
            if (!args.InRecycleQueue()) paint_target(args.ItemContainer(), args.ItemIndex());
        }));
        list.SelectionChanged(listen([this](IInspectable const& sender, auto&&) {
            auto i = Groups().SelectedIndex(), j = sender.as<ListViewBase>().SelectedIndex();
            if (updating || i < 0 || j < 0 || static_cast<size_t>(j) >= target_names.size()) return;
            auto const& group = state.proxies.groups.at(i);
            if (group.manual() && !owner.pending && target_names.at(j) != group.target)
                owner.submit(Client::select(group.name, target_names.at(j)));
            else show_targets();
        }));
    }
}

void WorkspaceView::resize_groups(double ratio) {
    group_width = std::clamp(ratio, 0.15, 0.85);
    GroupColumn().Width({group_width, GridUnitType::Star});
    TargetColumn().Width({1 - group_width, GridUnitType::Star});
}

void WorkspaceView::show_groups() {
    updating = true;
    auto items = Groups().Items();
    int index = state.proxies.groups.empty() ? -1 : 0;
    uint32_t i{};
    for (auto const& group : state.proxies.groups) {
        if (group.name == prefs.group) index = static_cast<int>(i);
        auto label = hstring(group.name);
        if (i == items.Size()) items.Append(box_value(label));
        else if (unbox_value<hstring>(items.GetAt(i)) != label) items.SetAt(i, box_value(label));
        ++i;
    }
    while (items.Size() > i) items.RemoveAtEnd();
    GroupCount().Text(std::format(L"Groups · {}", items.Size()));
    Groups().SelectedIndex(index);
    if (auto panel = Groups().ItemsPanelRoot()) {
        for (auto const& child : panel.Children()) {
            if (auto item = child.try_as<Primitives::SelectorItem>()) paint_group(item, Groups().IndexFromContainer(item));
        }
    }
    show_targets();
}

void WorkspaceView::paint_group(Primitives::SelectorItem const& item, int index) {
    if (index < 0 || static_cast<size_t>(index) >= state.proxies.groups.size()) return;
    auto grid = item.ContentTemplateRoot().try_as<StackPanel>();
    if (!grid) return;
    auto const& group = state.proxies.groups[index];
    auto label = group.type + (group.target.empty() ? L"" : L" · " + group.target);
    grid.Children().GetAt(1).as<TextBlock>().Text(label);
    ToolTipService::SetToolTip(grid, box_value(hstring(group.name + L" · " + label)));
}

void WorkspaceView::show_targets() {
    updating = true;
    int index = Groups().SelectedIndex();
    bool cards = ProxyLayout().SelectedIndex() == 1;
    auto list = cards ? TargetCards().as<ListViewBase>() : Targets().as<ListViewBase>();
    auto other = !cards ? TargetCards().as<ListViewBase>() : Targets().as<ListViewBase>();
    other.Visibility(Visibility::Collapsed);
    other.ItemsSource(nullptr);
    list.Visibility(Visibility::Visible);
    std::vector<wstring> names;
    int selected = -1;
    bool available = false, testing = false;
    CurrentTarget().Visibility(shown(index >= 0));
    if (index < 0) ProxyHint().Text(state.running ? L"No proxy groups" : L"Start Clash to see proxy groups.");
    else {
        auto const& group = state.proxies.groups.at(index);
        prefs.group = group.name;
        CurrentTarget().Content(box_value(hstring(L"Current · " + group.target)));
        CurrentTarget().IsEnabled(!group.target.empty());
        auto filter = ProxyFilter().Text();
        for (auto const& item : group.targets) {
            if (!filter.empty() && FindNLSStringEx(LOCALE_NAME_USER_DEFAULT, FIND_FROMSTART | NORM_IGNORECASE,
                item.c_str(), -1, filter.c_str(), -1, nullptr, nullptr, nullptr, 0) < 0) continue;
            if (item == group.target) selected = static_cast<int>(names.size());
            auto it = state.proxies.targets.find(item);
            available |= it != state.proxies.targets.end() && it->second.endpoint;
            testing |= state.testing.contains(item);
            names.push_back(item);
        }
        ProxyHint().Text(std::format(L"{} · {} of {}{}", group.type, names.size(), group.targets.size(),
                                     group.manual() ? L"" : L" · Automatic"));
    }
    RefreshGroups().IsEnabled(!owner.pending && state.running);
    TestGroup().IsEnabled(!owner.pending && available && !testing);
    TestGroup().Content(box_value(testing ? L"Testing…" : L"Test Latency"));
    if (target_names != names || !list.ItemsSource()) {
        target_names = std::move(names);
        std::vector<IInspectable> items;
        items.reserve(target_names.size());
        for (auto const& name : target_names) items.push_back(box_value(hstring(name)));
        list.ItemsSource(single_threaded_vector<IInspectable>(std::move(items)));
    }
    list.SelectedIndex(selected);
    if (auto panel = list.ItemsPanelRoot()) {
        for (auto const& child : panel.Children()) {
            if (auto item = child.try_as<Primitives::SelectorItem>()) paint_target(item, list.IndexFromContainer(item));
        }
    }
    updating = false;
}

void WorkspaceView::paint_target(Primitives::SelectorItem const& item, int index) {
    if (index < 0 || static_cast<size_t>(index) >= target_names.size()) return;
    auto grid = item.ContentTemplateRoot().try_as<Grid>();
    if (!grid) return;
    auto const& name = target_names[index];
    auto target = state.proxies.targets.find(name);
    auto group = std::ranges::find(state.proxies.groups, prefs.group, &clashy::Group::name);
    if (group == state.proxies.groups.end()) return;
    auto parts = grid.Children();
    auto detail = parts.GetAt(0).as<StackPanel>().Children().GetAt(1).as<TextBlock>();
    auto button = parts.GetAt(1).as<Button>();
    bool endpoint = target != state.proxies.targets.end() && target->second.endpoint;
    wstring type = target == state.proxies.targets.end() ? L"Proxy" : target->second.type;
    if (!endpoint) {
        auto child = std::ranges::find(state.proxies.groups, name, &clashy::Group::name);
        if (child != state.proxies.groups.end() && !child->target.empty()) type += L" · " + child->target;
    }
    detail.Text(type);
    ToolTipService::SetToolTip(grid, box_value(hstring(name + L" · " + type)));
    button.Visibility(shown(endpoint));
    if (!endpoint) return;
    if (!button.Tag()) {
        button.Click(listen([this](auto&& sender, auto&&) {
            auto key = unbox_value<hstring>(sender.template as<Button>().Tag());
            owner.submit(Client::test(prefs.group, {wstring(key)}));
        }));
    }
    button.Tag(box_value(hstring(name)));
    bool testing = state.testing.contains(name);
    auto delay = target->second.latency(group->test_url);
    auto label = testing ? L"Testing…" : delay < 0 ? L"Test" : delay == 0 ? L"Failed" : std::format(L"{} ms", delay);
    button.Content(box_value(hstring(label)));
    Automation::AutomationProperties::SetItemStatus(button, label);
    if (delay < 0 || testing) button.ClearValue(Control::ForegroundProperty());
    else button.Foreground(Media::SolidColorBrush(Windows::UI::Color{255,
        static_cast<uint8_t>(delay ? 31 : 229), static_cast<uint8_t>(delay ? 160 : 84), 78}));
    button.IsEnabled(!testing && !owner.pending);
    ToolTipService::SetToolTip(button, box_value(hstring(L"Test latency for " + name)));
    Automation::AutomationProperties::SetName(button, L"Test latency for " + name);
}
}
