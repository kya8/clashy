#pragma once
#include "WorkspaceView.g.h"
#include <clashy/model.hpp>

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
    void update_status(bool completed = false);
    void update_busy();
    void display(clashy::Update update);

private:
    MainWindow& owner;
    WorkspacePreferences& prefs;
    clashy::State const& state;
    bool updating = false;
    std::vector<std::wstring> profile_ids, lines;
    clashy::RulePage rule_page;
    void load_rules(size_t index, bool reload = false);
    std::wstring selected_id, active_id;
    std::vector<std::wstring> target_names;
    double group_width{}, divider_origin{};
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
    void update_profile_info();
    std::wstring draft_id, highlighted;
    bool saving_overwrite{}, saving_profile{}, coloring{};
    bool global_has_assignments{}, editor_loaded{};
    int editing = -1;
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
    void setup_profiles();
    void show_profile(int index);
    void update_profiles();
    void show_assignments();
    clashy::Assignments selected_assignments();
    void update_assignment_count();
    void setup_overwrites();
    void show_overwrites();
    void edit_overwrite(clashy::Overwrite const& item);
    void close_editor();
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
