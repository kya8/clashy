#include "pch.h"
#include "MainWindow.xaml.h"
#include <charconv>
#include <filesystem>

namespace winrt::Clashy::implementation {
using namespace Microsoft::UI::Xaml;
using namespace Microsoft::UI::Xaml::Controls;
using clashy::Client;
using std::wstring;
using std::wstring_view;

namespace {
Visibility shown(bool visible) {
    return visible ? Visibility::Visible : Visibility::Collapsed;
}

wstring source_label(wstring const& source) {
    // Subscription URLs often contain credentials in the path or query.
    if (auto path = std::filesystem::path(source); path.is_absolute()) return path.filename().wstring();
    try {
        using Windows::Foundation::Uri;
        Uri uri(source);
        if (uri.SchemeName() == L"file")
            return std::filesystem::path(wstring(Uri::UnescapeComponent(uri.Path()))).filename().wstring();
        return wstring(uri.Host());
    } catch (hresult_error const&) {
        return L"Subscription";
    }
}

wstring relative_time(int64_t timestamp) {
    using namespace std::chrono;
    auto seconds_old = system_clock::to_time_t(system_clock::now()) - timestamp;
    if (seconds_old < 60) return L"just now";
    auto ago = [](int64_t count, wstring_view unit) {
        return std::format(L"{} {}{} ago", count, unit, count == 1 ? L"" : L"s");
    };
    if (seconds_old < 3600) return ago(seconds_old / 60, L"minute");
    if (seconds_old < 86400) return ago(seconds_old / 3600, L"hour");
    auto days_old = seconds_old / 86400;
    if (days_old == 1) return L"yesterday";
    if (days_old < 14) return ago(days_old, L"day");
    if (days_old < 60) return ago(days_old / 7, L"week");
    if (days_old < 730) return ago(days_old / 30, L"month");
    return ago(days_old / 365, L"year");
}

std::optional<int> refresh_hours(hstring const& input) {
    auto text = to_string(input);
    auto first = text.find_first_not_of(" \t");
    if (first == text.npos || text[first] == '-') return {};
    auto end = text.data() + text.find_last_not_of(" \t") + 1;
    int hours{};
    auto result = std::from_chars(text.data() + first, end, hours);
    if (result.ec != std::errc{} || result.ptr != end) return {};
    return hours;
}
}

void WorkspaceView::setup_profiles() {
    NewProfile().Click(listen([this](auto&&, auto&&) { edit_profile(-1); }));
    RefreshAll().Click(listen([this](auto&&, auto&&) { owner.submit(Client::refresh_all()); }));
    SubscriptionList().ElementPrepared(listen([this](auto&&, ItemsRepeaterElementPreparedEventArgs const& args) {
        auto row = args.Element().as<FrameworkElement>();
        paint_profile(row, args.Index());

        // The repeater reuses cards. Wire each once and read its current slot at click time.
        if (row.Tag()) return;
        row.Tag(box_value(true));
        auto action = [&](PCWSTR name, auto command) {
            row.FindName(name).as<Button>().Click(listen([this, command](IInspectable const& sender, auto&&) {
                auto button = sender.as<Button>();
                auto index = unbox_value_or<int>(button.DataContext(), -1);
                if (!owner.pending && static_cast<size_t>(index) < state.settings.subscriptions.size())
                    command(index, button);
            }));
        };
        action(L"ActivateProfile", [this](int i, auto&&) {
            owner.submit(Client::activate(state.settings.subscriptions[i].id));
        });
        action(L"EditProfile", [this](int i, auto&&) { edit_profile(i); });
        action(L"RefreshProfile", [this](int i, auto&&) {
            owner.submit(Client::refresh(state.settings.subscriptions[i].id));
        });
        action(L"ProfileActions", [this](int i, Button const& button) { profile_menu(button, i); });
    }));
}

void WorkspaceView::update_profiles() {
    auto count = state.settings.subscriptions.size();
    NoSubscriptions().Visibility(shown(!count));
    SubscriptionScroll().Visibility(shown(count != 0));
    auto list = SubscriptionList();
    if (!count) {
        if (profile_clock) profile_clock.Stop();
        list.ItemsSource(nullptr);
        return;
    }
    if (!profile_clock) {
        profile_clock = DispatcherQueue().CreateTimer();
        profile_clock.Interval(std::chrono::minutes(1));
        profile_clock.IsRepeating(true);
        profile_clock.Tick(listen([this](auto&&, auto&&) {
            if (prefs.observed == L"Subscriptions") update_profile_rows(true);
        }));
    }
    if (!profile_clock.IsRunning()) profile_clock.Start();

    update_profile_rows(false);
}

void WorkspaceView::update_profile_rows(bool time_only) {
    update_cards(SubscriptionList(), state.settings.subscriptions.size(), [this, time_only](auto const& row, int i) {
        paint_profile(row, i, time_only);
    });
}

void WorkspaceView::paint_profile(FrameworkElement const& row, int index, bool time_only) {
    auto const& items = state.settings.subscriptions;
    if (index < 0 || static_cast<size_t>(index) >= items.size()) return;
    auto const& sub = items[index];
    auto timestamp = row.FindName(L"LastUpdated").as<TextBlock>();
    auto seconds = sub.updated_seconds();
    timestamp.Text(seconds > 0 ? L" · Updated " + relative_time(seconds) : L"");
    if (time_only) return;

    bool active = sub.id == state.settings.active;
    auto name = row.FindName(L"SubscriptionName").as<TextBlock>();
    name.Text(sub.name);
    ToolTipService::SetToolTip(name, box_value(hstring(sub.name)));
    row.FindName(L"ActiveBadge").as<Grid>().Visibility(shown(active));

    auto source = source_label(sub.source);
    auto summary = row.FindName(L"SourceSummary").as<TextBlock>();
    summary.Text(source);
    ToolTipService::SetToolTip(summary, box_value(hstring(source)));
    if (seconds > 0) ToolTipService::SetToolTip(timestamp, box_value(hstring(updated(seconds))));
    row.FindName(L"Schedule").as<StackPanel>().Visibility(shown(sub.hours > 0));
    row.FindName(L"RefreshInterval").as<TextBlock>().Text(std::format(L"{} h", sub.hours));
    auto warning = row.FindName(L"RefreshError").as<StackPanel>();
    auto failure = state.failures.find(sub.id);
    warning.Visibility(shown(failure != state.failures.end()));
    if (failure != state.failures.end()) ToolTipService::SetToolTip(warning, box_value(hstring(failure->second.message)));

    row.FindName(L"ActivateProfile").as<Button>().Visibility(shown(!active));
    row.FindName(L"RefreshProfile").as<Button>().IsEnabled(!state.refreshing);
}

void WorkspaceView::profile_menu(Button const& button, int index) {
    auto const& sub = state.settings.subscriptions.at(index);
    MenuFlyout menu;
    menu.Placement(Primitives::FlyoutPlacementMode::BottomEdgeAlignedRight);
    menu_action(menu, L"Edit…", L"\uE70F", [this, index] { edit_profile(index); });
    menu_action(menu, L"Duplicate", L"\uE8C8", [this, index] {
        owner.submit(Client::duplicate(state.settings.subscriptions.at(index).id));
    });
    if (sub.id == state.settings.active) {
        menu_action(menu, L"Refresh", L"\uE72C", [this, index] {
            owner.submit(Client::refresh(state.settings.subscriptions.at(index).id));
        }).IsEnabled(!state.refreshing);
    }
    menu_action(menu, L"Reveal Config File", L"\uE838", [this, index] {
        owner.submit(Client::reveal(state.settings.subscriptions.at(index).id));
    });
    menu.Items().Append(MenuFlyoutSeparator{});
    menu_action(menu, L"Remove…", L"\uE74D", [this, index] {
        auto const& name = state.settings.subscriptions.at(index).name;
        confirm_removal(L"Remove Subscription", hstring(L"Remove “" + name + L"” and its cached configuration?"), [this, index] {
            owner.submit(Client::remove(state.settings.subscriptions.at(index).id));
        });
    });
    menu.ShowAt(button);
}

void WorkspaceView::setup_profile_editor() {
    profile_editor = FindName(L"ProfileEditor").as<ContentDialog>();
    for (auto const& field : {ProfileName(), Source(), Interval()}) {
        field.TextChanged(listen([this](auto&&, auto&&) { validate_profile(); }));
    }
    BrowseProfile().Click(listen([this](auto&&, auto&&) {
        auto path = pick_file(false);
        if (path.empty() || !attached) return;
        Source().Text(path);
        if (ProfileName().Text().empty()) ProfileName().Text(std::filesystem::path(path).stem().wstring());
    }));
    profile_editor.Opened(listen([this](auto&&, auto&&) {
        ProfileName().Focus(FocusState::Programmatic);
        ProfileName().SelectAll();
    }));
    profile_editor.PrimaryButtonClick(listen([this](auto&&, ContentDialogButtonClickEventArgs const& args) {
        // The dialog stays open until the worker has downloaded, validated and applied the draft.
        args.Cancel(true);
        auto hours = refresh_hours(Interval().Text());
        if (owner.pending || !hours) return;
        // Only refreshes can replace a cache ID while this modal editor is open.
        auto id = editing < 0 ? L"" : state.settings.subscriptions.at(editing).id;
        auto job = Client::save_subscription(id, wstring(ProfileName().Text()), wstring(Source().Text()),
                                             *hours, selected_assignments());
        begin_save({profile_editor, ProfileError(), SavingProfile()});
        owner.submit(std::move(job));
    }));
    profile_editor.Closing(listen([this](auto&&, ContentDialogClosingEventArgs const& args) {
        if (saving) args.Cancel(true);
    }));
    profile_editor.Closed(listen([this](auto&&, auto&&) {
        Source().Text(L"");
        AssignmentsList().Children().Clear();
    }));
}

void WorkspaceView::edit_profile(int index) {
    if (!profile_editor) setup_profile_editor();
    editing = index;
    auto sub = index < 0 ? nullptr : &state.settings.subscriptions.at(index);
    profile_editor.XamlRoot(XamlRoot());
    profile_editor.RequestedTheme(ActualTheme());
    profile_editor.Title(box_value(sub ? L"Edit Subscription" : L"Add Subscription"));
    profile_editor.PrimaryButtonText(sub ? L"Save" : L"Add");
    ProfileName().Text(sub ? sub->name : L"");
    Source().Text(sub ? sub->source : L"");
    Interval().Text(to_hstring(sub ? sub->hours : 0));
    ProfileError().IsOpen(false);
    AssignmentPanel().IsExpanded(false);
    show_assignments();
    validate_profile();
    profile_editor.ShowAsync();
}

void WorkspaceView::validate_profile() {
    auto hours = refresh_hours(Interval().Text());
    IntervalUnit().Text(hours == 1 ? L"hour" : L"hours");
    IntervalHint().Visibility(shown(hours.has_value()));
    IntervalError().Visibility(shown(!hours));
    auto filled = [](wstring_view text) { return text.find_first_not_of(L" \t\r\n") != text.npos; };
    profile_editor.IsPrimaryButtonEnabled(!owner.pending && hours && filled(ProfileName().Text()) && filled(Source().Text()));
}
}
