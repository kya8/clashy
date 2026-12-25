#include "pch.h"
#include "MainWindow.xaml.h"
#include <winrt/Microsoft.UI.Text.h>
#include <clashy/syntax.hpp>

namespace winrt::Clashy::implementation {
using namespace Microsoft::UI::Xaml;
using namespace Microsoft::UI::Xaml::Controls;
using Microsoft::UI::Text::TextGetOptions;
using Microsoft::UI::Text::TextSetOptions;
using clashy::Client;
using clashy::Overwrite;
using clashy::OverwriteMode;
using std::wstring;

namespace {
struct Example { PCWSTR name, source; };

constexpr Example yaml_examples[]{
    {L"All Overlay Operations", LR"(# Update nested keys or replace whole lists.
merge:
  log-level: info
  dns:
    ipv6: false

# Insert rules ahead of the subscription's rules.
prepend:
  /rules:
    - DOMAIN,api.example.org,DIRECT
    - DOMAIN-SUFFIX,example.net,DIRECT

# Add to an existing list or create it.
append:
  /dns/nameserver:
    - 1.1.1.1

# Use ~1 for / and ~0 for ~ inside a key.
remove:
  - /hosts/legacy.example.org
  # - /rule-providers/corp~1legacy~0old)"},
    {L"Route a Domain Directly", LR"(prepend:
  /rules:
    - DOMAIN-SUFFIX,example.org,DIRECT)"},
    {L"Replace DNS Nameservers", LR"(merge:
  dns:
    nameserver:
      - 1.1.1.1
      - 9.9.9.9)"}
};

constexpr Example javascript_examples[]{
    {L"Starter Function", LR"(function overwrite(upstream) {
  return { ...upstream };
})"},
    {L"Set Proxy Group Test URL", LR"(function overwrite(upstream) {
  const groups = upstream["proxy-groups"];
  if (!Array.isArray(groups)) return { ...upstream };
  return {
    ...upstream,
    "proxy-groups": groups.map(group => ({
      ...group,
      url: "http://cp.cloudflare.com/generate_204",
    })),
  };
})"},
    {L"Remove Duplicate Rules", LR"(function overwrite(upstream) {
  if (!Array.isArray(upstream.rules)) return { ...upstream };
  return { ...upstream, rules: [...new Set(upstream.rules)] };
})"}
};

wstring source_text(RichEditBox const& editor) {
    hstring text;
    editor.Document().GetText(TextGetOptions::None, text);
    wstring result(text);
    // RichEdit includes its final paragraph marker and uses CR for line breaks.
    if (result.ends_with(L'\r')) result.pop_back();
    std::ranges::replace(result, L'\r', L'\n');
    return result;
}

wstring description(Overwrite const& item) {
    return std::format(L"{}   ·   Priority {}", item.mode == OverwriteMode::yaml ? L"YAML Overlay" : L"JavaScript",
                       item.priority);
}
}

void WorkspaceView::show_assignments() {
    auto children = AssignmentsList().Children();
    children.Clear();
    auto const& items = state.settings.overwrites();
    AssignmentHint().Text(items.empty() ? L"Add an overwrite on the Overwrites page to use it here." :
                          L"Lowest priority first, then by name. Global overwrites always apply.");
    for (auto const& item : items) {
        CheckBox box;
        auto label = wstring(to_hstring(item.name)) + L"   ·   " + description(item);
        if (item.global) label += L"   ·   Global";
        box.Content(box_value(hstring(label)));
        box.Tag(box_value(hstring(item.id)));
        box.IsEnabled(!item.global);
        box.IsChecked(item.global || (editing >= 0 &&
            state.settings.subscriptions.at(editing).overwrites.contains(item.id)));
        box.Click(listen([this](auto&&, auto&&) { update_assignment_count(); }));
        children.Append(box);
    }
    update_assignment_count();
}

void WorkspaceView::update_assignment_count() {
    size_t count{};
    for (auto const& child : AssignmentsList().Children())
        if (child.as<CheckBox>().IsChecked().Value()) ++count;
    AssignmentPanel().Header(box_value(hstring(std::format(L"Overwrites   ·   {} applied", count))));
}

clashy::Assignments WorkspaceView::selected_assignments() {
    clashy::Assignments ids;
    for (auto const& child : AssignmentsList().Children()) {
        auto box = child.as<CheckBox>();
        if (box.IsEnabled() && box.IsChecked().Value()) ids.emplace(unbox_value<hstring>(box.Tag()));
    }
    return ids;
}

void WorkspaceView::setup_overwrites() {
    NewOverwrite().Click(listen([this](auto&&, auto&&) { edit_overwrite({}); }));
    auto selected = [this]() -> Overwrite const* {
        auto index = OverwriteList().SelectedIndex();
        auto const& items = state.settings.overwrites();
        return index >= 0 && static_cast<size_t>(index) < items.size() ? &items[index] : nullptr;
    };
    OverwriteList().SelectionChanged(listen([this, selected](auto&&, auto&&) {
        auto item = selected();
        OverwriteActions().Visibility(item ? Visibility::Visible : Visibility::Collapsed);
        if (item) RemovalQuestion().Text(L"Remove “" + to_hstring(item->name) + L"” from Clashy and all subscriptions?");
    }));
    auto edit = listen([this, selected](auto&&, auto&&) {
        if (auto item = selected()) edit_overwrite(*item);
    });
    EditOverwrite().Click(edit);
    OverwriteList().DoubleTapped(edit);
    DuplicateOverwrite().Click(listen([this, selected](auto&&, auto&&) {
        if (auto item = selected()) {
            auto copy = *item;
            copy.id.clear();
            copy.name += " copy";
            copy.global = false;
            edit_overwrite(copy);
        }
    }));
    ConfirmOverwriteRemoval().Click(listen([this, selected](auto&&, auto&&) {
        RemoveOverwrite().Flyout().Hide();
        if (auto item = selected()) owner.submit(Client::remove_overwrite(item->id));
    }));
    FormatPicker().SelectionChanged(listen([this](auto&&, auto&&) { update_format(); }));
    GlobalOverwrite().Click(listen([this](auto&&, auto&&) {
        GlobalWarning().Visibility(global_has_assignments && GlobalOverwrite().IsChecked().Value() ?
                                   Visibility::Visible : Visibility::Collapsed);
    }));
    CancelOverwrite().Click(listen([this](auto&&, auto&&) {
        owner.error.clear();
        update_busy();
        close_editor();
        show_overwrites();
    }));
    SaveOverwrite().Click(listen([this](auto&&, auto&&) {
        Overwrite item;
        item.id = draft_id;
        item.name = to_string(OverwriteName().Text());
        try { item.priority = clashy::parse_priority(to_string(Priority().Text())); }
        catch (std::exception const& e) {
            owner.error = to_hstring(e.what());
            update_busy();
            Priority().Focus(FocusState::Programmatic);
            return;
        }
        item.mode = FormatPicker().SelectedIndex() == 1 ? OverwriteMode::javascript : OverwriteMode::yaml;
        item.global = GlobalOverwrite().IsChecked().Value();
        item.source = to_string(source_text(OverwriteSource()));
        saving_overwrite = true;
        owner.submit(Client::save_overwrite(std::move(item)));
    }));
}

void WorkspaceView::show_overwrites() {
    if (OverwriteEditor().Visibility() == Visibility::Visible) return;
    auto list = OverwriteList();
    wstring selected;
    if (auto current = list.SelectedItem().try_as<ListViewItem>())
        selected = unbox_value<hstring>(current.Tag());
    list.Items().Clear();
    int index = 0;
    for (auto const& item : state.settings.overwrites()) {
        wstring scope = item.global ? L"Global" : L"Not assigned";
        wstring names;
        size_t count{};
        for (auto const& sub : state.settings.subscriptions) {
            if (!sub.overwrites.contains(item.id)) continue;
            if (count++) names += L", ";
            names += sub.name;
        }
        if (count) scope = count == 1 ? names : std::format(L"{} subscriptions", count);
        ListViewItem row;
        row.Tag(box_value(hstring(item.id)));
        StackPanel panel;
        panel.Padding({6, 9, 6, 9});
        panel.Spacing(4);
        TextBlock name, details;
        name.Text(to_hstring(item.name));
        name.FontWeight(Microsoft::UI::Text::FontWeights::SemiBold());
        details.Text(description(item) + L"   ·   " + scope);
        details.Opacity(0.75);
        details.FontSize(12);
        panel.Children().Append(name);
        panel.Children().Append(details);
        row.Content(panel);
        Automation::AutomationProperties::SetName(row, name.Text());
        if (count > 1) ToolTipService::SetToolTip(row, box_value(hstring(names)));
        if (item.id == selected) index = static_cast<int>(list.Items().Size());
        list.Items().Append(row);
    }
    bool empty = list.Items().Size() == 0;
    NoOverwrites().Visibility(empty ? Visibility::Visible : Visibility::Collapsed);
    OverwriteActions().Visibility(empty ? Visibility::Collapsed : Visibility::Visible);
    if (!empty) list.SelectedIndex(index);
}

void WorkspaceView::edit_overwrite(Overwrite const& item) {
    if (!editor_loaded) {
        auto editor = FindName(L"OverwriteSource").as<RichEditBox>();
        editor.TextChanged(listen([this](auto&&, auto&&) { highlight_source(); }));
        editor_loaded = true;
    }
    draft_id = item.id;
    global_has_assignments = std::ranges::any_of(state.settings.subscriptions, [&](auto const& sub) {
        return sub.overwrites.contains(item.id);
    });
    OverwriteLibrary().Visibility(Visibility::Collapsed);
    OverwriteEditor().Visibility(Visibility::Visible);
    OverwriteName().Text(to_hstring(item.name));
    Priority().Text(to_hstring(item.priority));
    GlobalOverwrite().IsChecked(item.global);
    GlobalWarning().Visibility(Visibility::Collapsed);
    FormatPicker().SelectedIndex(item.mode == OverwriteMode::javascript ? 1 : 0);
    auto document = OverwriteSource().Document();
    document.SetText(TextSetOptions::None, to_hstring(item.source));
    document.ClearUndoRedoHistory();
    SaveOverwrite().Content(box_value(item.id.empty() ? L"Add" : L"Save"));
    OverwriteName().Focus(FocusState::Programmatic);
}

void WorkspaceView::close_editor() {
    OverwriteEditor().Visibility(Visibility::Collapsed);
    OverwriteLibrary().Visibility(Visibility::Visible);
    draft_id.clear();
    highlighted.clear();
    OverwriteSource().Document().SetText(TextSetOptions::None, L"");
    OverwriteSource().Document().ClearUndoRedoHistory();
}

void WorkspaceView::update_format() {
    bool js = FormatPicker().SelectedIndex() == 1;
    OverlayHelp().Visibility(js ? Visibility::Collapsed : Visibility::Visible);
    SourceHint().Text(js ? L"Define overwrite(upstream) and return a new configuration. The input is read-only." :
                          L"Use merge, prepend, append and remove. Higher priorities run later.");
    MenuFlyout menu;
    for (auto const& example : js ? javascript_examples : yaml_examples) {
        MenuFlyoutItem choice;
        choice.Text(example.name);
        choice.Click(listen([this, text = example.source](auto&&, auto&&) {
            OverwriteSource().Document().SetText(TextSetOptions::None, text);
        }));
        menu.Items().Append(choice);
    }
    InsertExample().Flyout(menu);
    highlighted.clear();
    highlight_source();
}

void WorkspaceView::highlight_source() {
    if (!editor_loaded || coloring || OverwriteEditor().Visibility() != Visibility::Visible) return;
    auto text = source_text(OverwriteSource());
    if (text == highlighted) return;
    // Reformat only the changed paragraphs so typing doesn't repaint the whole editor.
    size_t first = 0, last = text.size(), old = highlighted.size();
    while (first < last && first < old && text[first] == highlighted[first]) ++first;
    while (last > first && old > first && text[last - 1] == highlighted[old - 1]) { --last; --old; }
    while (first && text[first - 1] != L'\n') --first;
    while (last < text.size() && text[last] != L'\n') ++last;
    highlighted = std::move(text);
    if (last == first) return;

    auto doc = OverwriteSource().Document();
    auto mode = FormatPicker().SelectedIndex() == 1 ? OverwriteMode::javascript : OverwriteMode::yaml;
    using Windows::UI::Color;
    constexpr std::array<Color, 5> light{{
        {255, 86, 101, 111}, {255, 164, 45, 34}, {255, 119, 51, 156}, {255, 0, 92, 170}, {255, 61, 65, 167}}};
    constexpr std::array<Color, 5> dark{{
        {255, 158, 175, 183}, {255, 253, 163, 140}, {255, 215, 170, 255}, {255, 114, 199, 255}, {255, 179, 183, 255}}};
    auto const& colors = ActualTheme() == ElementTheme::Dark ? dark : light;
    auto foreground = OverwriteSource().Foreground().try_as<Media::SolidColorBrush>();
    if (!foreground) return;
    auto paint = [&](size_t a, size_t b, Color color) {
        doc.GetRange(static_cast<int>(a), static_cast<int>(b)).CharacterFormat().ForegroundColor(color);
    };
    coloring = true;
    doc.BatchDisplayUpdates();
    paint(first, last, foreground.Color());
    std::wstring_view source(highlighted);
    for (auto start = first; start < last;) {
        auto end = std::min(last, source.find(L'\n', start));
        clashy::highlight_line(source.substr(start, end - start), mode, [&](auto a, auto b, clashy::Token token) {
            paint(start + a, start + b, colors[static_cast<size_t>(token)]);
        });
        start = end + 1;
    }
    doc.ApplyDisplayUpdates();
    coloring = false;
}
}
