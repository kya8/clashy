#include "pch.h"
#include "MainWindow.xaml.h"
#include <filesystem>
#include <winrt/Microsoft.UI.Xaml.Media.Imaging.h>
#include <winrt/Windows.System.h>

namespace winrt::Clashy::implementation {
using namespace Microsoft::UI::Xaml;
using namespace Microsoft::UI::Xaml::Controls;
using clashy::Client;
using std::wstring;
using std::wstring_view;

static Visibility shown(bool visible) {
    return visible ? Visibility::Visible : Visibility::Collapsed;
}

void WorkspaceView::setup_preferences() {
    auto const& p = state.settings.preferences;
    Appearance().SelectedIndex(p.theme);
    ShowTray().IsOn(p.show_tray);
    CloseToTray().IsOn(p.close_to_tray);
    HideTaskbar().IsOn(p.hide_taskbar);
    Minimized().IsOn(p.minimized);
    EnableOnStart().IsOn(p.enable_proxy);
    EnableTunOnStart().IsOn(p.enable_tun);
    ShowTunButton().IsOn(p.show_tun_button);
    DirectFetch().IsOn(p.direct_fetch);
    RestoreProxy().IsOn(p.restore_proxy);
    auto icon_row = IconPicker().Resources().Lookup(box_value(L"IconRow")).as<DataTemplate>();
    for (auto file : icon_files) {
        auto row = icon_row.LoadContent().as<ComboBoxItem>();
        auto preview = row.FindName(L"IconPreview").as<Image>();
        Media::Imaging::BitmapImage source;
        source.DecodePixelType(Media::Imaging::DecodePixelType::Logical);
        source.DecodePixelWidth(static_cast<int>(preview.Width()));
        source.UriSource(Windows::Foundation::Uri(wstring(L"ms-appx:///") + file));
        preview.Source(source);
        row.FindName(L"IconLabel").as<TextBlock>().Text(std::filesystem::path(file).stem().wstring());
        IconPicker().Items().Append(row);
    }
    IconPicker().SelectedIndex(p.icon);
    Bypass().Text(p.bypass);
    group_width = p.group_width;
    ProxyLayout().SelectedIndex(p.cards ? 1 : 0);
    for (auto const& item : Nav().MenuItems()) {
        auto page = item.as<NavigationViewItem>();
        sections.emplace(page.Name(), page);
    }
    build_sidebar(p);
    Sidebar().DragItemsCompleted(listen([this](auto&&, auto&&) { save_preferences(); }));
    ResetSidebar().Click(listen([this](auto&&, auto&&) {
        build_sidebar(clashy::Preferences{});
        save_preferences();
    }));

    Appearance().SelectionChanged(listen([this](auto&&, auto&&) {
        RequestedTheme(static_cast<ElementTheme>(Appearance().SelectedIndex()));
        save_preferences();
    }));
    ThemeButton().Click(listen([this](auto&&, auto&&) {
        Appearance().SelectedIndex(ActualTheme() == ElementTheme::Light ? 2 : 1);
    }));
    for (auto const& toggle : {ShowTray(), CloseToTray(), HideTaskbar(), Minimized(), EnableOnStart(),
                               EnableTunOnStart(), ShowTunButton(), DirectFetch(), RestoreProxy()})
        toggle.Toggled(listen([this](auto&&, auto&&) { save_preferences(); }));
    Login().Toggled(listen([this](auto&&, auto&&) {
        if (!updating && Login().IsOn() != state.login) owner.submit(Client::login(Login().IsOn()));
    }));
    IconPicker().SelectionChanged(listen([this](auto&&, auto&&) { save_preferences(); }));
    SaveBypass().Click(listen([this](auto&&, auto&&) { save_preferences(true); }));
    RevertBypass().Click(listen([this](auto&&, auto&&) { Bypass().Text(state.settings.preferences.bypass); }));
    DefaultBypass().Click(listen([this](auto&&, auto&&) { Bypass().Text(clashy::Preferences{}.bypass); }));
#ifdef _M_ARM64
    wstring build = L"Windows ARM64";
#else
    wstring build = L"Windows x64";
#endif
#ifdef _DEBUG
    build += L" · Debug";
#else
    build += L" · Release";
#endif
#ifdef CLASHY_REVISION
    build += L" · " CLASHY_REVISION;
#else
    build += L" · " + to_hstring(__DATE__);
#endif
    BuildInfo().Text(L"Clashy · " + build + L" · Unsigned");
    using Windows::System::VirtualKey;
    using Mod = Windows::System::VirtualKeyModifiers;
    auto shortcut = [this](VirtualKey key, Mod modifiers, auto action) {
        Input::KeyboardAccelerator accelerator;
        accelerator.Key(key);
        accelerator.Modifiers(modifiers);
        accelerator.Invoked(listen([action](auto&&, auto&& args) { args.Handled(true); action(); }));
        KeyboardAccelerators().Append(accelerator);
    };
    shortcut(static_cast<VirtualKey>(VK_OEM_COMMA), Mod::Control, [this] { Nav().SelectedItem(Settings()); });
    shortcut(VirtualKey::F1, Mod::None, [this] {
        if (MessageBoxW(owner.hwnd, L"Open Clashy’s documentation on GitHub?", L"Clashy Help",
                        MB_OKCANCEL | MB_ICONINFORMATION) == IDOK)
            ShellExecuteW(owner.hwnd, L"open", L"https://github.com/kya8/clashy", nullptr, nullptr, SW_SHOWNORMAL);
    });
}

static CheckBox section_toggle(Windows::Foundation::IInspectable const& row) {
    return row.as<FrameworkElement>().FindName(L"SectionToggle").as<CheckBox>();
}

void WorkspaceView::build_sidebar(clashy::Preferences const& p) {
    building_sidebar = true;
    Sidebar().Items().Clear();
    auto row_template = Sidebar().Resources().Lookup(box_value(L"SidebarRow")).as<DataTemplate>();
    for (auto const& name : p.sidebar) {
        auto row = row_template.LoadContent();
        auto check = section_toggle(row);
        check.Content(sections.at(name).Content());
        check.Tag(box_value(hstring(name)));
        check.IsChecked(!p.hidden.contains(name));
        check.Click(listen([this](auto&&, auto&&) { save_preferences(); }));
        Sidebar().Items().Append(row);
    }
    building_sidebar = false;
}

void WorkspaceView::read_sidebar(clashy::Preferences& settings) {
    settings.sidebar.clear();
    settings.hidden.clear();
    for (auto const& item : Sidebar().Items()) {
        auto check = section_toggle(item);
        auto name = unbox_value<hstring>(check.Tag());
        settings.sidebar.emplace_back(name);
        if (!check.IsChecked().Value()) settings.hidden.emplace(name);
    }
}

void WorkspaceView::update_preferences() {
    auto const& p = state.settings.preferences;
    Login().IsOn(state.login);
    CloseToTray().IsEnabled(owner.tray.installed());
    HideTaskbar().IsEnabled(owner.tray.installed() && p.close_to_tray);
    Minimized().IsEnabled(owner.tray.installed());
    RestoreWarning().Visibility(shown(!p.restore_proxy));
    if (current_icon != p.icon) {
        current_icon = p.icon;
        auto uri = Windows::Foundation::Uri(wstring(L"ms-appx:///") + icon_files.at(p.icon));
        Media::Imaging::BitmapImage source(uri);
        TitleIcon().Source(source);
        OverviewIcon().Source(source);
    }
    if (sidebar == p.sidebar && hidden == p.hidden) return;
    sidebar = p.sidebar;
    hidden = p.hidden;
    auto selected = Nav().SelectedItem();
    Nav().MenuItems().Clear();
    for (auto const& name : sidebar) {
        auto item = sections.at(name);
        item.Visibility(shown(!hidden.contains(name)));
        Nav().MenuItems().Append(item);
    }
    if (selected) Nav().SelectedItem(selected);
    for (auto const& item : Sidebar().Items()) {
        auto check = section_toggle(item);
        check.IsEnabled(!check.IsChecked().Value() || sidebar.size() > hidden.size() + 1);
    }
}

void WorkspaceView::save_preferences(bool save_bypass) {
    if (updating || building_sidebar) return;
    auto value = state.settings.preferences;
    value.theme = Appearance().SelectedIndex();
    value.minimized = Minimized().IsOn();
    value.show_tray = ShowTray().IsOn();
    value.close_to_tray = CloseToTray().IsOn();
    value.hide_taskbar = HideTaskbar().IsOn();
    value.enable_proxy = EnableOnStart().IsOn();
    value.enable_tun = EnableTunOnStart().IsOn();
    value.show_tun_button = ShowTunButton().IsOn();
    value.restore_proxy = RestoreProxy().IsOn();
    value.direct_fetch = DirectFetch().IsOn();
    value.cards = ProxyLayout().SelectedIndex() == 1;
    value.group_width = group_width;
    value.icon = IconPicker().SelectedIndex();
    if (save_bypass) value.bypass = Bypass().Text();
    read_sidebar(value);
    if (value.sidebar.size() != clashy::sections.size() || value.hidden.size() == value.sidebar.size()) {
        build_sidebar(state.settings.preferences);
        return;
    }
    owner.submit(Client::preferences(std::move(value)));
}
}
