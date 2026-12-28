#include "pch.h"
#include "MainWindow.xaml.h"
#include "WorkspaceView.g.cpp"
#include "WorkspaceView.xaml.g.hpp"

#include <shobjidl.h>
#include <clashy/network.hpp>
#include <ctime>

namespace winrt::Clashy::implementation {
using namespace Microsoft::UI::Xaml;
using namespace Microsoft::UI::Xaml::Controls;
using clashy::Client;
using std::wstring;
using std::wstring_view;

static Visibility shown(bool visible) {
    return visible ? Visibility::Visible : Visibility::Collapsed;
}

wstring WorkspaceView::pick_file(bool executable) {
    auto dialog = create_instance<IFileOpenDialog>(CLSID_FileOpenDialog);
    COMDLG_FILTERSPEC kinds[]{{L"YAML configuration", L"*.yaml;*.yml"}, {L"All files", L"*.*"}};
    COMDLG_FILTERSPEC apps[]{{L"Clash executable", L"*.exe"}};
    if (executable) check_hresult(dialog->SetFileTypes(1, apps));
    else check_hresult(dialog->SetFileTypes(2, kinds));
    check_hresult(dialog->SetOptions(FOS_FILEMUSTEXIST | FOS_FORCEFILESYSTEM | FOS_NOCHANGEDIR));
    if (dialog->Show(owner.hwnd) != S_OK) return {};
    com_ptr<IShellItem> item;
    check_hresult(dialog->GetResult(item.put()));
    PWSTR raw{};
    check_hresult(item->GetDisplayName(SIGDN_FILESYSPATH, &raw));
    std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> path(raw, CoTaskMemFree);
    return path.get();
}

WorkspaceView::WorkspaceView(MainWindow& window)
    : owner(window), prefs(window.preferences), state(window.state) {
    InitializeComponent();
    auto const& settings = state.settings.preferences;
    RequestedTheme(static_cast<ElementTheme>(settings.theme));
    setup_preferences();
    Search().Text(prefs.filter);
    Nav().IsPaneOpen(prefs.pane_open);

    Alert().CloseButtonClick(listen([this](auto&&, auto&&) { owner.error.clear(); }));
    PaneToggle().Click(listen([this](auto&&, auto&&) { Nav().IsPaneOpen(!Nav().IsPaneOpen()); }));
    Nav().SelectionChanged(listen([this](auto&&, auto&&) { navigate(); }));
    auto pane_changed = listen([this](auto&&, auto&&) {
        StatusLabel().Visibility(shown(Nav().IsPaneOpen()));
        ThemeButton().Visibility(shown(Nav().IsPaneOpen()));
    });
    Nav().PaneOpened(pane_changed);
    Nav().PaneClosed(pane_changed);
    pane_changed(nullptr, nullptr);
    ActualThemeChanged(listen([this](auto&&, auto&&) {
        update_theme();
        highlighted.clear();
        highlight_source();
    }));
    SetupBinary().Click(listen([this](auto&&, auto&&) {
        auto path = pick_file(true);
        if (path.empty()) return;
        auto options = state.settings.options;
        options.executable = path;
        owner.submit(Client::configure(std::move(options)));
    }));
    SetupSubscription().Click(listen([this](auto&&, auto&&) { Nav().SelectedItem(Subscriptions()); }));
    Manage().Click(listen([this](auto&&, auto&&) { Nav().SelectedItem(Subscriptions()); }));
    ViewRules().Click(listen([this](auto&&, auto&&) { Nav().SelectedItem(Rules()); }));
    CoreButton().Click(listen([this](auto&&, auto&&) {
        if (!state.settings.current()) Nav().SelectedItem(Subscriptions());
        else if (!state.running && !state.binary_available) Nav().SelectedItem(Clash());
        else owner.submit(Client::toggle_core());
    }));
    ProxyButton().Click(listen([this](auto&&, auto&&) { owner.submit(Client::toggle_proxy()); }));
    ProxySwitch().Toggled(listen([this](auto&&, auto&&) {
        if (!updating && state.proxy != ProxySwitch().IsOn()) owner.submit(Client::toggle_proxy());
    }));
    TunButton().Click(listen([this](auto&&, auto&&) {
        // The helper prompt can be cancelled. Show only confirmed changes.
        TunButton().IsChecked(state.tun);
        owner.toggle_tun();
    }));
    TunSwitch().Toggled(listen([this](auto&&, auto&&) {
        if (!updating && state.tun != TunSwitch().IsOn()) owner.toggle_tun();
    }));
    SetupTun().Click(listen([this](auto&&, auto&&) { open_tun_settings(); }));
    InstallTun().Click(listen([this](auto&&, auto&&) { owner.submit(Client::manage_tun(true)); }));
    RemoveTun().Click(listen([this](auto&&, auto&&) { owner.submit(Client::manage_tun(false)); }));
    Mode().SelectionChanged(listen([this](auto&&, auto&&) {
        auto selected = Mode().SelectedItem();
        uint32_t index{};
        if (updating || !state.running || !selected || !Mode().Items().IndexOf(selected, index)) return;
        if (static_cast<int>(index) != state.status.mode) owner.submit(Client::set_mode(index));
    }));
    setup_proxies();
    setup_overwrites();
    BrowseCore().Click(listen([this](auto&&, auto&&) {
        auto path = pick_file(true);
        if (!path.empty()) Binary().Text(path);
    }));
    UseBundled().Click(listen([this](auto&&, auto&&) { Binary().Text(L""); }));
    HttpEnabled().Click(listen([this](auto&&, auto&&) { HttpPort().IsEnabled(HttpEnabled().IsChecked().Value()); }));
    SocksEnabled().Click(listen([this](auto&&, auto&&) { Socks().IsEnabled(SocksEnabled().IsChecked().Value()); }));
    RevertOptions().Click(listen([this](auto&&, auto&&) { show_options(); }));
    ApplyOptions().Click(listen([this](auto&&, auto&&) {
        auto port = [](TextBox const& box) -> std::optional<uint16_t> {
            if (!box.IsEnabled()) return uint16_t{};
            auto value = to_string(box.Text());
            value.erase(0, value.find_first_not_of(" \t"));
            value.erase(value.find_last_not_of(" \t") + 1);
            return clashy::parse_port(value);
        };
        try {
            clashy::Options next;
            next.executable = Binary().Text();
            next.mixed = port(Mixed());
            next.http = port(HttpPort());
            next.socks = port(Socks());
            next.mode = clashy::routing_mode(Routing().SelectedIndex() - 1);
            next.ipv6 = clashy::flag_value(Ipv6().SelectedIndex());
            next.lan = clashy::flag_value(AllowLan().SelectedIndex());
            next.tcp = clashy::flag_value(Tcp().SelectedIndex());
            for (auto const& value : clashy::network_list(LanRanges().Text())) next.add_allowed(to_string(value));
            if (int stack = TunStack().SelectedIndex(); stack > 0)
                next.tun_stack = clashy::tun_stack_keys.at(stack - 1);
            next.tun_mtu = clashy::parse_mtu(to_string(TunMtu().Text()));
            next.tun_auto_route = clashy::flag_value(TunAutoRoute().SelectedIndex());
            next.tun_auto_detect_interface = clashy::flag_value(TunAutoDetect().SelectedIndex());
            next.tun_strict_route = clashy::flag_value(TunStrict().SelectedIndex());
            for (auto const& value : clashy::network_list(TunExclusions().Text()))
                next.tun_exclusions.push_back(to_string(value));
            if (Level().SelectedIndex() > 0)
                next.log_level = clashy::parse_log_level(to_string(unbox_value<hstring>(Level().SelectedItem())));
            owner.submit(Client::configure(std::move(next)));
        } catch (std::exception const& error) {
            owner.error = to_hstring(error.what());
            update_busy();
        }
    }));
    setup_text();
    setup_profiles();
    setup_table();
    update_status();
    Nav().SelectedItem(prefs.page == L"Settings" ? Settings() : sections.at(prefs.page));
}

void WorkspaceView::detach() {
    attached = false;
    if (profile_clock) profile_clock.Stop();
    if (profile_editor) profile_editor.Hide();
    if (overwrite_editor) overwrite_editor.Hide();
    if (removal_dialog) removal_dialog.Hide();
    prefs.filter = Search().Text();
    prefs.pane_open = Nav().IsPaneOpen();
    Sessions().ItemsSource(nullptr);
}

void WorkspaceView::open_tun_settings() {
    Nav().SelectedItem(Settings());
    // Settings may just have become visible or been created from a tray notification.
    DispatcherQueue().TryEnqueue(listen([this] {
        if (Nav().SelectedItem() != Settings()) return;
        SettingsPage().UpdateLayout();
        TunSection().StartBringIntoView();
    }));
}

void WorkspaceView::navigate() {
    auto page = Nav().SelectedItem().try_as<NavigationViewItem>();
    if (!page) return;
    prefs.page = page.Name();
    PageTitle().Text(unbox_value<hstring>(page.Content()));
    OverviewPage().Visibility(shown(page == Home()));
    ConnectionsPage().Visibility(shown(page == Connections()));
    SettingsPage().Visibility(shown(page == Settings()));
    SubscriptionPage().Visibility(shown(page == Subscriptions()));
    ProxyPage().Visibility(shown(page == Proxies()));
    OverwritePage().Visibility(shown(page == Overwrites()));
    ClashPage().Visibility(shown(page == Clash()));
    TextPage().Visibility(shown(page == Rules() || page == Logs()));
    if (page == Proxies()) show_groups();
    if (page == Overwrites()) show_overwrites();
    if (page == Subscriptions()) update_profiles();
    else if (profile_clock) profile_clock.Stop();
    if (page == Clash()) show_options();
    if (page != Connections()) {
        Sessions().SelectedIndex(-1);
        Sessions().ItemsSource(nullptr);
        visible.clear();
        if (page != Home()) traffic = {};
    }
    RuleRows().ItemsSource(nullptr);
    rule_page = {};
    loading_text = true;
    Filter().Text(page == Rules() ? prefs.rule_filter : prefs.log_filter);
    Filter().PlaceholderText(page == Rules() ? L"Filter rules" : L"Filter messages");
    loading_text = false;
    lines = {};
    Lines().Items().Clear();
    if (page == Rules() || page == Logs()) show_text();
    if (page == Settings()) owner.submit(Client::check_login());
    update_metrics();
    owner.observe();
}

void WorkspaceView::update_cards(ItemsRepeater const& list, size_t count,
                                 std::function<void(Card const&, int)> const& paint) {
    if (!count) {
        list.ItemsSource(nullptr);
        return;
    }
    // Keep the same slots across refreshes so focus and scroll position survive.
    if (!list.ItemsSource() || list.ItemsSourceView().Count() != static_cast<int>(count)) {
        std::vector<IInspectable> slots;
        slots.reserve(count);
        for (size_t i = 0; i < count; ++i) slots.push_back(box_value(static_cast<int>(i)));
        list.ItemsSource(single_threaded_vector<IInspectable>(std::move(slots)));
        return;
    }
    auto children = Media::VisualTreeHelper::GetChildrenCount(list);
    for (int i = 0; i < children; ++i) {
        auto child = Media::VisualTreeHelper::GetChild(list, i).as<FrameworkElement>();
        paint(child, list.GetElementIndex(child));
    }
}

MenuFlyoutItem WorkspaceView::menu_action(MenuFlyout const& menu, PCWSTR text, PCWSTR glyph, std::function<void()> command) {
    MenuFlyoutItem item;
    item.Text(text);
    FontIcon icon;
    icon.Glyph(glyph);
    item.Icon(icon);
    item.Click(listen([this, command = std::move(command)](auto&&, auto&&) {
        if (!owner.pending) command();
    }));
    menu.Items().Append(item);
    return item;
}

void WorkspaceView::confirm_removal(hstring const& title, hstring const& message, std::function<void()> remove) {
    removal_dialog = ContentDialog{};
    removal_dialog.XamlRoot(XamlRoot());
    removal_dialog.RequestedTheme(ActualTheme());
    removal_dialog.Title(box_value(title));
    removal_dialog.Content(box_value(message));
    removal_dialog.PrimaryButtonText(L"Remove");
    removal_dialog.CloseButtonText(L"Cancel");
    removal_dialog.DefaultButton(ContentDialogButton::Close);
    removal_dialog.PrimaryButtonClick(listen([remove = std::move(remove)](auto&&, auto&&) {
        remove();
    }));
    removal_dialog.Closed(listen([this](auto&&, auto&&) { removal_dialog = nullptr; }));
    removal_dialog.ShowAsync();
}

void WorkspaceView::begin_save(EditorSave editor) {
    // Only one modal editor can be open. Keep its draft until the worker finishes applying it.
    saving = std::move(editor);
    saving->error.IsOpen(false);
    saving->progress.Visibility(Visibility::Visible);
    saving->progress.IsIndeterminate(true);
    saving->dialog.IsEnabled(false);
}

void WorkspaceView::finish_save(bool failed) {
    auto editor = std::move(*saving);
    saving.reset();
    editor.progress.IsIndeterminate(false);
    editor.progress.Visibility(Visibility::Collapsed);
    editor.dialog.IsEnabled(true);
    if (!failed) editor.dialog.Hide();
    else {
        editor.error.Message(owner.error);
        editor.error.IsOpen(true);
        owner.error.clear();
    }
}

wstring WorkspaceView::updated(int64_t value) {
    std::tm local{};
    auto time = static_cast<time_t>(value);
    if (localtime_s(&local, &time)) return L"";
    wchar_t label[80]{};
    std::wcsftime(label, std::size(label), L"Updated %Y-%m-%d %H:%M", &local);
    return label;
}

void WorkspaceView::show_options() {
    auto const& o = state.settings.options;
    BinaryLabel().Text(!state.binary_available ? L"Choose a Clash core executable to get started." :
                       o.executable.empty() ? L"Using the bundled Clash core." : o.executable);
    Binary().PlaceholderText(state.bundled_core_available ? L"Bundled Clash core" : L"Path to a Clash core executable");
    UseBundled().IsEnabled(state.bundled_core_available);
    Tcp().SelectedIndex(clashy::flag_index(o.tcp));
    auto ranges = [](auto const& values) {
        wstring result;
        for (auto const& cidr : values) {
            if (!result.empty()) result += L"\r";
            result += to_hstring(cidr);
        }
        return result;
    };
    LanRanges().Text(ranges(o.allowed_ranges()));
    TunExclusions().Text(ranges(o.tun_exclusions));
    auto const& keys = clashy::tun_stack_keys;
    auto key = std::ranges::find(keys, o.tun_stack);
    TunStack().SelectedIndex(key == keys.end() ? 0 : static_cast<int>(key - keys.begin()) + 1);
    TunMtu().Text(to_hstring(clashy::port_text(o.tun_mtu)));
    TunAutoRoute().SelectedIndex(clashy::flag_index(o.tun_auto_route));
    TunAutoDetect().SelectedIndex(clashy::flag_index(o.tun_auto_detect_interface));
    TunStrict().SelectedIndex(clashy::flag_index(o.tun_strict_route));
    Binary().Text(o.executable);
    Mixed().Text(to_hstring(clashy::port_text(o.mixed)));
    auto port = [](TextBox const& box, CheckBox const& enabled, std::optional<uint16_t> value) {
        enabled.IsChecked(value != 0);
        box.IsEnabled(value != 0);
        box.Text(value == 0 ? L"" : to_hstring(clashy::port_text(value)));
    };
    port(HttpPort(), HttpEnabled(), o.http);
    port(Socks(), SocksEnabled(), o.socks);
    Routing().SelectedIndex(clashy::mode_index(o.mode) + 1);
    AllowLan().SelectedIndex(clashy::flag_index(o.lan));
    Ipv6().SelectedIndex(clashy::flag_index(o.ipv6));
    Level().SelectedIndex(0);
    auto level = to_hstring(clashy::log_level_key(o.log_level));
    for (uint32_t i = 1; i < Level().Items().Size(); ++i)
        if (unbox_value<hstring>(Level().Items().GetAt(i)) == level) Level().SelectedIndex(i);
}

void WorkspaceView::update_theme() {
    bool light = ActualTheme() == ElementTheme::Light;
    ThemeIcon().Glyph(light ? L"\uE708" : L"\uE706");
    auto title = owner.AppWindow().TitleBar();
    title.ButtonForegroundColor(light ? Windows::UI::Color{255, 24, 24, 24} : Windows::UI::Color{255, 245, 245, 245});
    title.ButtonBackgroundColor(Windows::UI::Color{0, 0, 0, 0});
    auto color = state.running
        ? (light ? Windows::UI::Color{255, 15, 119, 66} : Windows::UI::Color{255, 112, 225, 161})
        : (light ? Windows::UI::Color{255, 95, 95, 95} : Windows::UI::Color{255, 198, 198, 198});
    auto brush = Media::SolidColorBrush(color);
    StatusDot().Fill(brush);
    CoreStatus().Foreground(brush);
    color.A = 28;
    Badge().Background(Media::SolidColorBrush(color));
}

void WorkspaceView::update_busy() {
    bool ready = !owner.pending;
    Busy().IsActive(!ready);
    Alert().Message(owner.error);
    Alert().IsOpen(!owner.error.empty() && !(Nav().SelectedItem() == Home() && owner.error == state.tun_error));
    CoreButton().IsEnabled(ready);
    SetupBinary().IsEnabled(ready && !state.binary_available);
    CloseOne().IsEnabled(ready && state.running);
    if (!ready) {
        CloseAll().IsEnabled(false);
        CloseFiltered().IsEnabled(false);
    }
    bool can_proxy = ready && (state.proxy || state.running);
    ProxySwitch().IsEnabled(can_proxy);
    ProxyButton().IsEnabled(can_proxy);
    bool idle_tun = ready && state.tun_transition.empty();
    TunButton().IsEnabled(idle_tun && state.running);
    TunSwitch().IsEnabled(idle_tun && state.running);
    InstallTun().IsEnabled(idle_tun && !state.tun);
    RemoveTun().IsEnabled(idle_tun && !state.tun && state.tun_helper_installed);
    Mode().IsEnabled(ready && state.running);
    RefreshAll().IsEnabled(ready && !state.refreshing && !state.settings.subscriptions.empty());
    RefreshingAll().IsActive(state.refreshing);
    SubscriptionScroll().IsEnabled(ready);
    NewProfile().IsEnabled(ready);
    if (profile_editor) validate_profile();
    ApplyOptions().IsEnabled(ready);
    NewOverwrite().IsEnabled(ready);
    OverwriteScroll().IsEnabled(ready);
    if (editing_overwrite) validate_overwrite();
    SaveBypass().IsEnabled(ready);
    Login().IsEnabled(ready);
    if (Nav().SelectedItem() == Proxies()) {
        RefreshGroups().IsEnabled(ready && state.running);
        if (!ready) TestGroup().IsEnabled(false);
    }
}

void WorkspaceView::update_status(bool completed, bool failed, bool options_changed) {
    updating = true;
    auto sub = state.settings.current();
    if (Nav().SelectedItem() == Subscriptions()) update_profiles();
    update_preferences();
    if (completed && !owner.pending && saving) finish_save(failed);
    if (Nav().SelectedItem() == Overwrites()) show_overwrites();
    auto mode = state.displayed_mode();
    Mode().SelectedItem(Mode().Items().GetAt(mode < 0 ? 0 : mode));
    // Toggling TUN or System Proxy must leave unsubmitted edits alone.
    if (options_changed && Nav().SelectedItem() == Clash()) show_options();
    Phase().Text(!state.transition.empty() ? state.transition :
                 state.running ? L"Running" : state.failed ? L"Failed" : L"Stopped");
    CoreStatus().Text(Phase().Text());
    SetupCard().Visibility(shown(!state.running && (!sub || !state.binary_available)));
    SetupBinary().IsEnabled(!state.binary_available);
    SetupSubscription().IsEnabled(!sub);
    BinaryCheck().Glyph(state.binary_available ? L"\uE73E" : L"\uEA3A");
    ProfileCheck().Glyph(sub ? L"\uE73E" : L"\uEA3A");
    CoreInfo().Text(state.running ? L"Clash core " + state.status.version :
                    !sub ? L"Add a subscription to begin" : state.binary_available ? L"Ready to start" : L"Choose a Clash core executable");
    CoreIcon().Glyph(state.running ? L"\uE71A" : sub ? L"\uE768" : L"\uE710");
    CoreAction().Text(state.running ? L"Stop Clash" : !sub ? L"Add Subscription" : state.binary_available ? L"Start Clash" : L"Choose Binary…");
    ProxyButton().IsChecked(state.proxy);
    ProxySwitch().IsOn(state.proxy);
    ProxyState().Text(state.proxy ? L"Proxy On" : L"Proxy Off");
    TunButton().Visibility(shown(state.tun_button_visible()));
    TunButton().IsChecked(state.tun && state.tun_transition.empty());
    TunState().Text(!state.tun_transition.empty() ? state.tun_transition + L" TUN…" :
                    state.tun ? L"TUN On" : L"TUN Off");
    auto tun_tip = !state.tun_transition.empty() ? TunState().Text() :
        hstring(!state.running ? L"Start Clash to enable TUN" : state.tun ? L"Turn off TUN" : L"Turn on TUN");
    ToolTipService::SetToolTip(TunButton(), box_value(tun_tip));
    TunSwitch().IsOn(state.tun);
    TunIssue().Message(state.tun_error);
    TunIssue().IsOpen(!state.tun_error.empty());
    TunHelperStatus().Text(state.tun_helper_installed ?
        L"The TUN helper is installed. Turn off TUN before updating or removing it." :
        L"Install the helper to use TUN. This requires administrator approval. The core runs under your account.");
    InstallTun().Content(box_value(hstring(state.tun_helper_installed ? L"Update Helper" : L"Install Helper")));
    Automation::AutomationProperties::SetName(ProxyButton(), ProxyState().Text());
    Automation::AutomationProperties::SetName(CoreButton(), CoreAction().Text());
    ProxyIcon().Glyph(state.proxy ? L"\uE73E" : L"\uEA3A");
    ActiveProfile().Text(sub ? sub->name : L"No subscription");
    ProfileInfo().Text(sub ? updated(sub->updated_seconds()) : L"Choose a file or URL");
    CurrentMode().Text(state.running ? clashy::modes.at(state.status.mode) : L"—");
    RoutingHint().Text(!state.running ? L"Clash is stopped" : state.rule_count ?
                       std::format(L"{} rules", *state.rule_count) : std::format(L"{} proxy groups", state.proxies.groups.size()));
    if (!state.running) {
        traffic = {};
        if (Nav().SelectedItem() == Rules()) { rule_page = {}; show_text(); }
    }
    updating = false;
    update_theme();
    if (Nav().SelectedItem() == Proxies()) show_groups();
    update_busy();
    update_metrics();
}

void WorkspaceView::display(clashy::Update update) {
    if (update.traffic) {
        update.traffic->measure_since(traffic);
        traffic = std::move(*update.traffic);
        update_metrics();
    }
    if (update.rules) {
        rule_page = std::move(*update.rules);
        show_text();
    }
    if (update.log && *update.log != lines) {
        lines = std::move(*update.log);
        show_text();
    }
}

void WorkspaceView::update_metrics() {
    if (Nav().SelectedItem() == Connections()) {
        refresh_table();
    } else if (Nav().SelectedItem() == Home()) {
        Download().Text(clashy::bytes(traffic.download) + L"/s");
        Upload().Text(clashy::bytes(traffic.upload) + L"/s");
        Received().Text(clashy::bytes(traffic.received) + L" received");
        Sent().Text(clashy::bytes(traffic.sent) + L" sent");
        Count().Text(to_hstring(traffic.count));
    }
}

void WorkspaceView::setup_table() {
    Sessions().ContainerContentChanging(listen([this](auto&&, ContainerContentChangingEventArgs const& args) {
        if (args.InRecycleQueue()) return;
        fill_row(args.ItemContainer(), args.ItemIndex());
        args.Handled(true);
    }));
    Sessions().SelectionChanged(listen([this](auto&&, auto&&) { if (!updating) show_details(); }));
    Search().TextChanged(listen([this](auto&&, auto&&) { refresh_table(); }));
    auto columns = Headers().Children();
    for (uint32_t i = 0; i < columns.Size(); ++i) {
        auto button = columns.GetAt(i).as<Button>();
        button.Tag(button.Content());
        button.Click(listen([this, column = static_cast<clashy::Column>(i)](auto&&, auto&&) {
            bool numeric = column != clashy::Column::destination && column != clashy::Column::route &&
                           column != clashy::Column::process;
            prefs.descending = column == prefs.sort_by ? !prefs.descending : numeric;
            prefs.sort_by = column;
            refresh_table();
        }));
    }
    CloseOne().Click(listen([this](auto&&, auto&&) {
        int index = Sessions().SelectedIndex();
        if (index < 0) return;
        owner.submit(Client::close_connections({traffic.rows.at(visible.at(index)).id}));
    }));
    CloseFiltered().Click(listen([this](auto&&, auto&&) {
        if (Search().Text().empty()) return;
        std::vector<wstring> ids;
        for (auto i : visible) ids.push_back(traffic.rows.at(i).id);
        owner.submit(Client::close_connections(std::move(ids)));
    }));
    CloseAll().Click(listen([this](auto&&, auto&&) { owner.submit(Client::close_all()); }));
}

void WorkspaceView::refresh_table() {
    auto filter = Search().Text();
    auto previous_size = visible.size();
    visible = traffic.visible(filter, prefs.sort_by, prefs.descending);
    updating = true;
    // ListView virtualizes positions. Reuse those positions during live sorts
    // and repaint just the realized rows. Selection follows the connection ID.
    if (visible.size() != previous_size) {
        std::vector<IInspectable> slots;
        slots.reserve(visible.size());
        for (uint32_t i = 0; i < visible.size(); ++i) slots.push_back(box_value(i));
        Sessions().ItemsSource(single_threaded_vector<IInspectable>(std::move(slots)));
    }
    if (auto panel = Sessions().ItemsPanelRoot()) {
        for (auto const& child : panel.Children()) {
            if (auto item = child.try_as<Primitives::SelectorItem>()) {
                fill_row(item, Sessions().IndexFromContainer(item));
            }
        }
    }
    auto next = std::ranges::find_if(visible, [&](auto index) { return traffic.rows[index].id == selected_id; });
    Sessions().SelectedIndex(next == visible.end() ? -1 : static_cast<int>(next - visible.begin()));
    updating = false;
    show_details();

    auto columns = Headers().Children();
    for (uint32_t i = 0; i < columns.Size(); ++i) {
        auto button = columns.GetAt(i).as<Button>();
        auto label = unbox_value<hstring>(button.Tag());
        if (static_cast<clashy::Column>(i) == prefs.sort_by) label = label + (prefs.descending ? L" ↓" : L" ↑");
        if (unbox_value<hstring>(button.Content()) != label) button.Content(box_value(label));
    }
    ActiveCount().Text(filter.empty() ? std::format(L"{} active", traffic.rows.size())
                                     : std::format(L"{} of {} active", visible.size(), traffic.rows.size()));
    EmptyList().Visibility(shown(visible.empty()));
    EmptyList().Text(!state.running ? L"Start Clash to see live connections." :
                     traffic.rows.size() ? L"No matching connections" : L"No active connections");
    CloseFiltered().Visibility(shown(!filter.empty()));
    CloseFiltered().IsEnabled(!owner.pending && !visible.empty());
    CloseAll().IsEnabled(!owner.pending && !traffic.rows.empty());
}

void WorkspaceView::fill_row(Primitives::SelectorItem const& item, int index) {
    if (index < 0 || static_cast<size_t>(index) >= visible.size()) return;
    auto grid = item.ContentTemplateRoot().try_as<Grid>();
    if (!grid) return;
    auto const& row = traffic.rows[visible[index]];
    auto cells = grid.Children();
    auto set = [&](uint32_t column, std::wstring_view text) {
        auto cell = cells.GetAt(column).as<TextBlock>();
        if (cell.Text() != text) cell.Text(text);
    };
    set(0, row.host);
    set(1, clashy::bytes(row.download) + L"/s");
    set(2, clashy::bytes(row.upload) + L"/s");
    set(3, row.process);
    set(4, row.route);
    set(5, clashy::bytes(row.received));
    set(6, clashy::bytes(row.sent));
}

void WorkspaceView::show_details() {
    int selected = Sessions().SelectedIndex();
    if (selected < 0 || static_cast<size_t>(selected) >= visible.size()) {
        selected_id.clear();
        Details().Visibility(Visibility::Collapsed);
        return;
    }
    auto const& row = traffic.rows[visible[selected]];
    selected_id = row.id;
    Destination().Text(row.host);
    auto protocol = row.network;
    std::ranges::transform(protocol, protocol.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towupper(c)); });
    auto description = std::format(L"{}   ·   Port {}", protocol, row.port);
    for (auto const* value : {&row.process, &row.route, &row.rule})
        if (!value->empty()) description += L"   ·   " + *value;
    ConnectionDetails().Text(description);
    ToolTipService::SetToolTip(ConnectionDetails(), box_value(hstring(description)));
    Details().Visibility(Visibility::Visible);
}
}
