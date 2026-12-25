#include "pch.h"
#include "MainWindow.xaml.h"
#include "WorkspaceView.g.cpp"
#include "WorkspaceView.xaml.g.hpp"

#include <filesystem>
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

static wstring pick_file(HWND window, bool executable) {
    auto dialog = create_instance<IFileOpenDialog>(CLSID_FileOpenDialog);
    COMDLG_FILTERSPEC kinds[]{{L"YAML configuration", L"*.yaml;*.yml"}, {L"All files", L"*.*"}};
    COMDLG_FILTERSPEC apps[]{{L"Clash executable", L"*.exe"}};
    if (executable) check_hresult(dialog->SetFileTypes(1, apps));
    else check_hresult(dialog->SetFileTypes(2, kinds));
    check_hresult(dialog->SetOptions(FOS_FILEMUSTEXIST | FOS_FORCEFILESYSTEM | FOS_NOCHANGEDIR));
    if (dialog->Show(window) != S_OK) return {};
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
        auto path = pick_file(owner.hwnd, true);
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
    Mode().SelectionChanged(listen([this](auto&&, auto&&) {
        auto selected = Mode().SelectedItem();
        uint32_t index{};
        if (updating || !state.running || !selected || !Mode().Items().IndexOf(selected, index)) return;
        if (static_cast<int>(index) != state.mode) owner.submit(Client::set_mode(index));
    }));
    setup_proxies();
    setup_overwrites();
    BrowseCore().Click(listen([this](auto&&, auto&&) {
        auto path = pick_file(owner.hwnd, true);
        if (!path.empty()) Binary().Text(path);
    }));
    UseBundled().Click(listen([this](auto&&, auto&&) { Binary().Text(L""); }));
    HttpEnabled().Click(listen([this](auto&&, auto&&) { HttpPort().IsEnabled(HttpEnabled().IsChecked().Value()); }));
    SocksEnabled().Click(listen([this](auto&&, auto&&) { Socks().IsEnabled(SocksEnabled().IsChecked().Value()); }));
    RevertOptions().Click(listen([this](auto&&, auto&&) { show_options(); }));
    ApplyOptions().Click(listen([this](auto&&, auto&&) {
        clashy::Options next;
        next.executable = Binary().Text();
        auto number = [](TextBox const& box) {
            if (!box.IsEnabled()) return std::string("0");
            auto value = to_string(box.Text());
            value.erase(0, value.find_first_not_of(" \t"));
            value.erase(value.find_last_not_of(" \t") + 1);
            return value;
        };
        next.mixed = number(Mixed());
        next.http = number(HttpPort());
        next.socks = number(Socks());
        next.mode = Routing().SelectedIndex() - 1;
        next.ipv6 = Ipv6().SelectedIndex();
        next.lan = AllowLan().SelectedIndex();
        next.tcp = Tcp().SelectedIndex();
        for (auto const& value : clashy::network_list(LanRanges().Text())) next.allowed.push_back(to_string(value));
        if (Level().SelectedIndex() > 0) next.log_level = to_string(unbox_value<hstring>(Level().SelectedItem()));
        owner.submit(Client::configure(std::move(next)));
    }));
    setup_text();
    setup_profiles();
    setup_table();
    update_status();
    Nav().SelectedItem(prefs.page == L"Settings" ? Settings() : sections.at(prefs.page));
}

void WorkspaceView::detach() {
    attached = false;
    prefs.filter = Search().Text();
    prefs.pane_open = Nav().IsPaneOpen();
    Sessions().ItemsSource(nullptr);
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
    if (page == Subscriptions()) show_assignments();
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

void WorkspaceView::setup_profiles() {
    ProfilePicker().SelectionChanged(listen([this](auto&&, auto&&) {
        if (!updating) show_profile(ProfilePicker().SelectedIndex());
    }));
    NewProfile().Click(listen([this](auto&&, auto&&) {
        ProfilePicker().SelectedIndex(-1);
        show_profile(-1);
        ProfileName().Focus(FocusState::Programmatic);
    }));
    BrowseProfile().Click(listen([this](auto&&, auto&&) {
        auto path = pick_file(owner.hwnd, false);
        if (path.empty()) return;
        Source().Text(path);
        if (ProfileName().Text().empty()) ProfileName().Text(std::filesystem::path(path).stem().wstring());
    }));
    SaveProfile().Click(listen([this](auto&&, auto&&) {
        auto text = wstring(Interval().Text());
        if (text.size() > 6 || text.find_first_not_of(L"0123456789") != wstring::npos) {
            owner.error = L"Enter a refresh interval in whole hours.";
            update_busy();
            return;
        }
        saving_profile = true;
        owner.submit(Client::save_subscription(editing < 0 ? L"" : profile_ids.at(editing),
            wstring(ProfileName().Text()), wstring(Source().Text()),
            text.empty() ? 0 : std::stoi(text), selected_assignments()));
    }));
    ActivateProfile().Click(listen([this](auto&&, auto&&) {
        if (editing >= 0) owner.submit(Client::activate(profile_ids.at(editing)));
    }));
    RefreshProfile().Click(listen([this](auto&&, auto&&) {
        if (editing < 0) return;
        owner.submit(Client::refresh(profile_ids.at(editing)));
    }));
    RefreshAll().Click(listen([this](auto&&, auto&&) { owner.submit(Client::refresh_all()); }));
    DuplicateProfile().Click(listen([this](auto&&, auto&&) {
        if (editing >= 0) owner.submit(Client::duplicate(profile_ids.at(editing)));
    }));
    RevealProfile().Click(listen([this](auto&&, auto&&) {
        if (editing >= 0) owner.submit(Client::reveal(profile_ids.at(editing)));
    }));
    ConfirmRemove().Click(listen([this](auto&&, auto&&) {
        RemoveProfile().Flyout().Hide();
        if (editing >= 0) owner.submit(Client::remove(profile_ids.at(editing)));
    }));
}

void WorkspaceView::show_profile(int index) {
    editing = index;
    auto const* item = index < 0 ? nullptr : &state.settings.subscriptions.at(index);
    bool active = item && item->id == state.settings.active;
    ProfileHeading().Text(!item ? L"New subscription" : active ? L"Active subscription" : L"Subscription");
    ProfileName().Text(item ? item->name : L"");
    Source().Text(item ? item->source : L"");
    Interval().Text(to_hstring(item ? item->hours : 0));
    SaveProfile().Content(box_value(item ? L"Save" : L"Add"));
    if (Nav().SelectedItem() == Subscriptions()) show_assignments();
    ActivateProfile().Visibility(shown(item && !active));
    RefreshProfile().Visibility(shown(item != nullptr));
    RemoveProfile().Visibility(shown(item != nullptr));
    DuplicateProfile().Visibility(shown(item != nullptr));
    RevealProfile().Visibility(shown(item != nullptr));
    Updated().Visibility(shown(item != nullptr));
    update_profile_info();
}

static wstring updated(int64_t value) {
    std::tm local{};
    auto time = static_cast<time_t>(value);
    if (localtime_s(&local, &time)) return L"";
    wchar_t label[80]{};
    std::wcsftime(label, std::size(label), L"Updated %Y-%m-%d %H:%M", &local);
    return label;
}

void WorkspaceView::update_profile_info() {
    RefreshError().Visibility(Visibility::Collapsed);
    if (editing < 0) return;
    auto const& sub = state.settings.subscriptions.at(editing);
    Updated().Text(updated(sub.updated));
    if (auto failure = state.failures.find(sub.id); failure != state.failures.end()) {
        RefreshError().Text(L"Refresh failed · " + failure->second.message);
        RefreshError().Visibility(Visibility::Visible);
    }
}

void WorkspaceView::update_profiles() {
    std::vector<wstring> ids;
    for (auto const& item : state.settings.subscriptions) ids.push_back(item.id);
    if (ids != profile_ids || active_id != state.settings.active || ProfileHeading().Text().empty() ||
        (saving_profile && owner.error.empty() && !owner.pending)) {
        int selection = -1;
        ProfilePicker().Items().Clear();
        for (auto const& sub : state.settings.subscriptions) {
            bool active = sub.id == state.settings.active;
            if (active) selection = static_cast<int>(ProfilePicker().Items().Size());
            ProfilePicker().Items().Append(box_value(hstring(sub.name + (active ? L" (active)" : L""))));
        }
        if (active_id == state.settings.active && editing >= 0 && ids.size() == profile_ids.size())
            selection = editing;
        if (!profile_ids.empty() && ids.size() > profile_ids.size())
            selection = static_cast<int>(ids.size()) - 1;
        profile_ids = std::move(ids);
        ProfilePicker().SelectedIndex(selection);
        show_profile(selection);
        active_id = state.settings.active;
    }
}

void WorkspaceView::show_options() {
    auto const& o = state.settings.options;
    BinaryLabel().Text(!state.binary_available ? L"Choose a Clash core executable to get started." :
                       o.executable.empty() ? L"Using the bundled Clash core." : o.executable);
    Binary().PlaceholderText(state.bundled_core_available ? L"Bundled Clash core" : L"Path to a Clash core executable");
    UseBundled().IsEnabled(state.bundled_core_available);
    Tcp().SelectedIndex(o.tcp);
    wstring ranges;
    for (auto const& cidr : o.allowed) {
        if (!ranges.empty()) ranges += L"\r";
        ranges += to_hstring(cidr);
    }
    LanRanges().Text(ranges);
    Binary().Text(o.executable);
    Mixed().Text(to_hstring(o.mixed));
    auto port = [](TextBox const& box, CheckBox const& enabled, std::string const& value) {
        enabled.IsChecked(value != "0");
        box.IsEnabled(value != "0");
        box.Text(value == "0" ? L"" : to_hstring(value));
    };
    port(HttpPort(), HttpEnabled(), o.http);
    port(Socks(), SocksEnabled(), o.socks);
    Routing().SelectedIndex(o.mode + 1);
    AllowLan().SelectedIndex(o.lan);
    Ipv6().SelectedIndex(o.ipv6);
    Level().SelectedIndex(0);
    for (uint32_t i = 1; i < Level().Items().Size(); ++i)
        if (unbox_value<hstring>(Level().Items().GetAt(i)) == to_hstring(o.log_level)) Level().SelectedIndex(i);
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
    Alert().IsOpen(!owner.error.empty());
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
    Mode().IsEnabled(ready && state.running);
    RefreshAll().IsEnabled(ready && !state.refreshing && !state.settings.subscriptions.empty());
    RefreshAll().Content(box_value(state.refreshing ? L"Refreshing…" : L"Refresh All"));
    DuplicateProfile().IsEnabled(ready);
    RevealProfile().IsEnabled(ready);
    SaveProfile().IsEnabled(ready);
    ActivateProfile().IsEnabled(ready);
    RefreshProfile().IsEnabled(ready);
    RemoveProfile().IsEnabled(ready);
    ApplyOptions().IsEnabled(ready);
    OverwriteList().IsEnabled(ready);
    NewOverwrite().IsEnabled(ready);
    EditOverwrite().IsEnabled(ready);
    DuplicateOverwrite().IsEnabled(ready);
    RemoveOverwrite().IsEnabled(ready);
    SaveOverwrite().IsEnabled(ready);
    CancelOverwrite().IsEnabled(ready);
    if (editor_loaded) OverwriteSource().IsEnabled(!saving_overwrite);
    OverwriteName().IsEnabled(!saving_overwrite);
    Priority().IsEnabled(!saving_overwrite);
    GlobalOverwrite().IsEnabled(!saving_overwrite);
    FormatPicker().IsEnabled(!saving_overwrite);
    InsertExample().IsEnabled(!saving_overwrite);
    AssignmentPanel().IsEnabled(ready);
    ProfilePicker().IsEnabled(ready);
    NewProfile().IsEnabled(ready);
    SaveBypass().IsEnabled(ready);
    Login().IsEnabled(ready);
    if (Nav().SelectedItem() == Proxies()) {
        RefreshGroups().IsEnabled(ready && state.running);
        if (!ready) TestGroup().IsEnabled(false);
    }
}

void WorkspaceView::update_status(bool completed) {
    updating = true;
    auto sub = state.settings.current();
    update_profiles();
    update_profile_info();
    update_preferences();
    if (completed && !owner.pending) {
        saving_profile = false;
        if (saving_overwrite) {
            if (owner.error.empty()) close_editor();
            saving_overwrite = false;
        }
    }
    if (Nav().SelectedItem() == Overwrites() && OverwriteEditor().Visibility() == Visibility::Collapsed)
        show_overwrites();
    auto mode = state.running ? state.mode : state.settings.options.mode;
    Mode().SelectedItem(Mode().Items().GetAt(mode < 0 ? 0 : mode));
    if (completed && Nav().SelectedItem() == Clash() && owner.error.empty()) show_options();
    Phase().Text(!state.transition.empty() ? state.transition :
                 state.running ? L"Running" : state.failed ? L"Failed" : L"Stopped");
    CoreStatus().Text(Phase().Text());
    SetupCard().Visibility(shown(!state.running && (!sub || !state.binary_available)));
    SetupBinary().IsEnabled(!state.binary_available);
    SetupSubscription().IsEnabled(!sub);
    BinaryCheck().Glyph(state.binary_available ? L"\uE73E" : L"\uEA3A");
    ProfileCheck().Glyph(sub ? L"\uE73E" : L"\uEA3A");
    CoreInfo().Text(state.running ? L"Clash core " + state.version :
                    !sub ? L"Add a subscription to begin" : state.binary_available ? L"Ready to start" : L"Choose a Clash core executable");
    CoreIcon().Glyph(state.running ? L"\uE71A" : sub ? L"\uE768" : L"\uE710");
    CoreAction().Text(state.running ? L"Stop Clash" : !sub ? L"Add Subscription" : state.binary_available ? L"Start Clash" : L"Choose Binary…");
    ProxyButton().IsChecked(state.proxy);
    ProxySwitch().IsOn(state.proxy);
    ProxyState().Text(state.proxy ? L"Proxy On" : L"Proxy Off");
    Automation::AutomationProperties::SetName(ProxyButton(), ProxyState().Text());
    Automation::AutomationProperties::SetName(CoreButton(), CoreAction().Text());
    ProxyIcon().Glyph(state.proxy ? L"\uE73E" : L"\uEA3A");
    ActiveProfile().Text(sub ? sub->name : L"No subscription");
    ProfileInfo().Text(sub ? updated(sub->updated) : L"Choose a file or URL");
    CurrentMode().Text(state.running ? clashy::modes.at(state.mode) : L"—");
    RoutingHint().Text(!state.running ? L"Clash is stopped" : state.rule_count ?
                       std::format(L"{} rules", *state.rule_count) : std::format(L"{} proxy groups", state.groups.size()));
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
