#pragma once
#include "WorkspaceView.g.h"
#include <clashy/desktop/model.hpp>
#include <functional>

namespace winrt::Clashy::implementation {
struct MainWindow;

struct WorkspacePreferences {
    std::wstring page{L"Home"}, observed, group;
    bool pane_open = true;
    hstring filter, proxy_filter, rule_filter, log_filter;
    bool follow = true;
    int log_level{};
    clashy::Column sort_by = clashy::Column::download;
    bool descending = true;
};

struct WorkspaceView : WorkspaceViewT<WorkspaceView> {
    explicit WorkspaceView(MainWindow& window);
    void detach();
    void update_status(bool completed = false, bool failed = false, bool options_changed = false);
    void update_busy();
    void open_tun_settings();
    void display(clashy::Update update);
    void log_row(Microsoft::UI::Xaml::FrameworkElement const& sender,
                 Microsoft::UI::Xaml::DataContextChangedEventArgs const& args);

private:
    MainWindow& owner;
    WorkspacePreferences& prefs;
    clashy::State const& state;
    bool updating = false;
    std::vector<std::wstring> lines;
    clashy::RulePage rule_page;
    void load_rules(size_t index, bool reload = false);
    std::wstring selected_id;
    std::vector<std::wstring> target_names;
    double group_width{}, divider_position{};
    std::map<std::wstring, Microsoft::UI::Xaml::Controls::NavigationViewItem> sections;
    std::vector<std::wstring> sidebar;
    std::set<std::wstring> hidden;
    int current_icon = -1;
    bool building_sidebar{}, loading_text{};
    void setup_preferences();
    void update_preferences();
    void build_sidebar(clashy::Preferences const& settings);
    void read_sidebar(clashy::Preferences& settings);
    void setup_proxies();
    void resize_groups(double ratio);
    void paint_group(Microsoft::UI::Xaml::Controls::Primitives::SelectorItem const& item, int index);
    void paint_target(Microsoft::UI::Xaml::Controls::Primitives::SelectorItem const& item, int index);
    void setup_text();
    using Card = Microsoft::UI::Xaml::FrameworkElement;
    using Dialog = Microsoft::UI::Xaml::Controls::ContentDialog;
    struct EditorSave {
        Dialog dialog;
        Microsoft::UI::Xaml::Controls::InfoBar error;
        Microsoft::UI::Xaml::Controls::ProgressBar progress;
    };
    std::optional<EditorSave> saving;
    Dialog profile_editor{nullptr}, overwrite_editor{nullptr}, removal_dialog{nullptr};
    std::wstring draft_id, highlighted, original_source;
    bool global_has_assignments{}, editing_overwrite{}, coloring{};
    int editing = -1;
    Microsoft::UI::Dispatching::DispatcherQueueTimer profile_clock{nullptr};
    clashy::Traffic traffic;
    std::vector<uint32_t> visible;
    bool attached = true;

    // XAML can deliver queued events after the window has dropped its content.
    auto listen(auto action) {
        return [weak = get_weak(), action](auto&&... args) {
            if (auto self = weak.get(); self && self->attached) action(args...);
        };
    }

    void navigate();
    std::wstring pick_file(bool executable);
    static std::wstring updated(int64_t value);
    static void update_cards(Microsoft::UI::Xaml::Controls::ItemsRepeater const& list, size_t count,
                             std::function<void(Card const&, int)> const& paint);
    Microsoft::UI::Xaml::Controls::MenuFlyoutItem menu_action(Microsoft::UI::Xaml::Controls::MenuFlyout const& menu,
        PCWSTR text, PCWSTR glyph, std::function<void()> command);
    void confirm_removal(hstring const& title, hstring const& message, std::function<void()> remove);
    void begin_save(EditorSave editor);
    void finish_save(bool failed);
    void setup_profiles();
    void update_profiles();
    void update_profile_rows(bool time_only);
    void paint_profile(Card const& row, int index, bool time_only = false);
    void profile_menu(Microsoft::UI::Xaml::Controls::Button const& button, int index);
    void edit_profile(int index);
    void setup_profile_editor();
    void validate_profile();
    void show_assignments();
    clashy::Assignments selected_assignments();
    void update_assignment_count();
    void setup_overwrites();
    void show_overwrites();
    void paint_overwrite(Card const& row, int index);
    void overwrite_menu(Microsoft::UI::Xaml::Controls::Button const& button, int index);
    void setup_overwrite_editor();
    void edit_overwrite(clashy::Overwrite const& item);
    void size_overwrite_editor();
    void validate_overwrite();
    void update_format();
    void highlight_source();
    void show_options();
    void save_preferences(bool save_bypass = false);
    void show_groups();
    void show_targets();
    void show_text();
    void update_theme();
    void update_metrics();
    void setup_table();
    void refresh_table();
    void fill_row(Microsoft::UI::Xaml::Controls::Primitives::SelectorItem const& item, int index);
    void show_details();
};
}
