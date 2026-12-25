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
Visibility shown(bool visible) {
    return visible ? Visibility::Visible : Visibility::Collapsed;
}

std::optional<uint64_t> entered_priority(hstring const& text) {
    try { return clashy::parse_priority(to_string(text)); }
    catch (std::runtime_error const&) { return {}; }
}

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
    auto sub = editing < 0 ? nullptr : &state.settings.subscriptions.at(editing);
    auto const& items = state.settings.overwrites();
    AssignmentHint().Text(items.empty() ? L"Add an overwrite on the Overwrites page to use it here." :
                          L"Lowest priority first, then by name. Global overwrites are always included.");
    for (auto const& item : items) {
        CheckBox box;
        auto name = wstring(to_hstring(item.name));
        box.Content(box_value(hstring(name + (item.global ? L"   ·   Global" : L""))));
        ToolTipService::SetToolTip(box, box_value(hstring(name + L"   ·   " + description(item))));
        box.Tag(box_value(hstring(item.id)));
        box.IsEnabled(!item.global);
        box.IsChecked(item.global || (sub && sub->overwrites.contains(item.id)));
        box.Click(listen([this](auto&&, auto&&) { update_assignment_count(); }));
        children.Append(box);
    }
    update_assignment_count();
}

void WorkspaceView::update_assignment_count() {
    size_t count{};
    for (auto const& child : AssignmentsList().Children())
        if (child.as<CheckBox>().IsChecked().Value()) ++count;
    AssignmentCount().Text(std::format(L"{} applied", count));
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
    OverwriteList().ElementPrepared(listen([this](auto&&, ItemsRepeaterElementPreparedEventArgs const& args) {
        auto row = args.Element().as<Card>();
        paint_overwrite(row, args.Index());
        if (row.Tag()) return;
        row.Tag(box_value(true));

        auto edit = row.FindName(L"EditOverwrite").as<Button>();
        auto menu = row.FindName(L"OverwriteActions").as<Button>();
        auto action = listen([this](IInspectable const& sender, auto&&) {
            auto button = sender.as<Button>();
            auto index = unbox_value_or<int>(button.DataContext(), -1);
            auto const& items = state.settings.overwrites();
            if (owner.pending || static_cast<size_t>(index) >= items.size()) return;
            if (button.Name() == L"EditOverwrite") edit_overwrite(items[index]);
            else overwrite_menu(button, index);
        });
        edit.Click(action);
        menu.Click(action);
    }));
}

void WorkspaceView::show_overwrites() {
    auto count = state.settings.overwrites().size();
    NoOverwrites().Visibility(shown(!count));
    OverwriteScroll().Visibility(shown(count != 0));
    update_cards(OverwriteList(), count, [this](auto const& row, int i) { paint_overwrite(row, i); });
}

void WorkspaceView::paint_overwrite(Card const& row, int index) {
    auto const& items = state.settings.overwrites();
    if (static_cast<size_t>(index) >= items.size()) return;
    auto const& item = items[index];
    row.FindName(L"FormatSymbol").as<TextBlock>().Text(item.mode == OverwriteMode::yaml ? L"{}" : L"</>");
    auto name = row.FindName(L"CardName").as<TextBlock>();
    name.Text(to_hstring(item.name));
    ToolTipService::SetToolTip(name, box_value(name.Text()));
    row.FindName(L"CardDetails").as<TextBlock>().Text(description(item));

    wstring names;
    size_t count{};
    if (!item.global) {
        for (auto const& sub : state.settings.subscriptions) {
            if (!sub.overwrites.contains(item.id)) continue;
            if (count++) names += L", ";
            names += sub.name;
        }
    }
    row.FindName(L"GlobalBadge").as<Grid>().Visibility(shown(item.global));
    row.FindName(L"Unassigned").as<TextBlock>().Visibility(shown(!item.global && !count));
    auto assigned = row.FindName(L"Assigned").as<Grid>();
    assigned.Visibility(shown(count != 0));
    if (count) {
        row.FindName(L"AssignedNames").as<TextBlock>().Text(count == 1 ? names : std::format(L"{} subscriptions", count));
        ToolTipService::SetToolTip(assigned, box_value(hstring(names)));
    }
}

void WorkspaceView::overwrite_menu(Button const& button, int index) {
    MenuFlyout menu;
    menu.Placement(Primitives::FlyoutPlacementMode::BottomEdgeAlignedRight);
    menu_action(menu, L"Duplicate…", L"\uE8C8", [this, index] {
        auto copy = state.settings.overwrites().at(index);
        copy.id.clear();
        copy.name += " copy";
        copy.global = false;
        edit_overwrite(copy);
    });
    menu_action(menu, L"Remove…", L"\uE74D", [this, index] {
        auto const& item = state.settings.overwrites().at(index);
        confirm_removal(L"Remove Overwrite", L"Remove “" + to_hstring(item.name) + L"” from Clashy and all subscriptions?",
                        [this, id = item.id] { owner.submit(Client::remove_overwrite(id)); });
    });
    menu.ShowAt(button);
}

void WorkspaceView::setup_overwrite_editor() {
    overwrite_editor = FindName(L"OverwriteEditor").as<ContentDialog>();
    OverlayGuide().Text(yaml_examples[0].source);
    SizeChanged(listen([this](auto&&, auto&&) { if (editing_overwrite) size_overwrite_editor(); }));
    for (auto const& field : {OverwriteName(), Priority()}) {
        field.TextChanged(listen([this](auto&&, auto&&) { validate_overwrite(); }));
    }
    FormatPicker().SelectionChanged(listen([this](auto&&, auto&&) {
        if (editing_overwrite) {
            update_format();
            validate_overwrite();
        }
    }));
    GlobalOverwrite().Click(listen([this](auto&&, auto&&) { validate_overwrite(); }));
    OverwriteSource().TextChanged(listen([this](auto&&, auto&&) {
        if (!editing_overwrite || coloring) return;
        highlight_source();
        // Keep the source change and the colors it introduced in one native undo step.
        auto document = OverwriteSource().Document();
        document.EndUndoGroup();
        document.BeginUndoGroup();
        validate_overwrite();
    }));
    // ContentDialog.Opened may fire before RichEdit has applied the dialog theme.
    OverwriteSource().Loaded(listen([this](auto&&, auto&&) {
        if (editing_overwrite) return;
        editing_overwrite = true;
        highlighted.clear();
        highlight_source();
        if (!draft_id.empty()) original_source = highlighted;
        auto document = OverwriteSource().Document();
        document.ClearUndoRedoHistory();
        document.BeginUndoGroup();
        validate_overwrite();
    }));
    overwrite_editor.Opened(listen([this](auto&&, auto&&) {
        OverwriteName().Focus(FocusState::Programmatic);
        OverwriteName().SelectAll();
    }));
    overwrite_editor.PrimaryButtonClick(listen([this](auto&&, ContentDialogButtonClickEventArgs const& args) {
        args.Cancel(true);
        auto priority = entered_priority(Priority().Text());
        if (owner.pending || !priority) return;
        Overwrite item;
        item.id = draft_id;
        item.name = to_string(OverwriteName().Text());
        item.priority = *priority;
        item.mode = FormatPicker().SelectedIndex() == 1 ? OverwriteMode::javascript : OverwriteMode::yaml;
        item.global = GlobalOverwrite().IsChecked().Value();
        item.source = to_string(source_text(OverwriteSource()));
        begin_save({overwrite_editor, OverwriteError(), SavingOverwrite()});
        owner.submit(Client::save_overwrite(std::move(item)));
    }));
    overwrite_editor.Closing(listen([this](auto&&, ContentDialogClosingEventArgs const& args) {
        if (saving) args.Cancel(true);
    }));
    overwrite_editor.Closed(listen([this](auto&&, auto&&) {
        auto doc = OverwriteSource().Document();
        if (editing_overwrite) doc.EndUndoGroup();
        editing_overwrite = false;
        draft_id.clear();
        original_source = wstring{};
        highlighted = wstring{};
        doc.SetText(TextSetOptions::None, L"");
        doc.ClearUndoRedoHistory();
    }));
}

void WorkspaceView::size_overwrite_editor() {
    // Leave room for the dialog's title and buttons, and give extra space to the code pane.
    OverwriteForm().Width(std::clamp(ActualWidth() * 0.60, 596.0, 820.0));
    OverwriteForm().Height(std::clamp(ActualHeight() - 250, 360.0, 600.0));
}

void WorkspaceView::edit_overwrite(Overwrite const& item) {
    if (editing_overwrite) return;
    if (!overwrite_editor) setup_overwrite_editor();
    draft_id = item.id;
    global_has_assignments = std::ranges::any_of(state.settings.subscriptions, [&](auto const& sub) {
        return sub.overwrites.contains(item.id);
    });
    overwrite_editor.XamlRoot(XamlRoot());
    overwrite_editor.RequestedTheme(ActualTheme());
    overwrite_editor.Title(box_value(item.id.empty() ? L"Add Overwrite" : L"Edit Overwrite"));
    overwrite_editor.PrimaryButtonText(item.id.empty() ? L"Add" : L"Save");
    size_overwrite_editor();
    OverwriteError().IsOpen(false);
    OverwriteName().Text(to_hstring(item.name));
    Priority().Text(to_hstring(item.priority));
    GlobalOverwrite().IsChecked(item.global);
    FormatPicker().SelectedIndex(item.mode == OverwriteMode::javascript ? 1 : 0);
    OverwriteSource().Document().SetText(TextSetOptions::None, to_hstring(item.source));
    update_format();
    overwrite_editor.ShowAsync();
}

void WorkspaceView::validate_overwrite() {
    if (!editing_overwrite) return;
    auto priority = entered_priority(Priority().Text());
    PriorityHint().Visibility(shown(priority.has_value()));
    PriorityError().Visibility(shown(!priority));
    bool global = GlobalOverwrite().IsChecked().Value();
    GlobalWarning().Visibility(shown(global && global_has_assignments));

    auto name = to_string(OverwriteName().Text());
    auto const& items = state.settings.overwrites();
    auto original = std::ranges::find(items, draft_id, &Overwrite::id);
    auto mode = FormatPicker().SelectedIndex() == 1 ? OverwriteMode::javascript : OverwriteMode::yaml;
    bool changed = original == items.end() || priority != original->priority || global != original->global ||
                   name != original->name || mode != original->mode || highlighted != original_source;
    bool named = name.find_first_not_of(" \t\r\n") != name.npos;
    overwrite_editor.IsPrimaryButtonEnabled(!owner.pending && priority && changed && named);
}

void WorkspaceView::update_format() {
    bool js = FormatPicker().SelectedIndex() == 1;
    OverlayHelp().Visibility(shown(!js));
    SourceHint().Visibility(shown(js));
    Automation::AutomationProperties::SetName(OverwriteSource(), js ? L"JavaScript overwrite source" : L"YAML overlay source");
    MenuFlyout menu;
    for (auto const& example : js ? javascript_examples : yaml_examples) {
        MenuFlyoutItem choice;
        choice.Text(example.name);
        choice.Click(listen([this, text = example.source](auto&&, auto&&) {
            OverwriteSource().Document().SetText(TextSetOptions::None, text);
            highlighted.clear();
            highlight_source();
        }));
        menu.Items().Append(choice);
    }
    InsertExample().Flyout(menu);
    highlighted.clear();
    highlight_source();
}

void WorkspaceView::highlight_source() {
    if (!editing_overwrite || coloring) return;
    auto text = source_text(OverwriteSource());
    if (text == highlighted) return;
    // Reformat only the changed paragraphs so typing doesn't repaint the whole editor.
    size_t first = 0, last = text.size(), old = highlighted.size();
    while (first < last && first < old && text[first] == highlighted[first]) ++first;
    while (last > first && old > first && text[last - 1] == highlighted[old - 1]) { --last; --old; }
    while (first && text[first - 1] != L'\n') --first;
    while (last < text.size() && text[last] != L'\n') ++last;
    highlighted = std::move(text);
    if (last == first || !OverwriteSource().IsLoaded()) return;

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
    auto base = foreground.Color();
    // Undo and redo restore formatting too. Reapplying it creates a new edit and discards redo.
    auto paint = [&](size_t a, size_t b, Color color) {
        if (a == b) return;
        auto format = doc.GetRange(static_cast<int>(a), static_cast<int>(b)).CharacterFormat();
        auto current = format.ForegroundColor();
        if (current.R != color.R || current.G != color.G || current.B != color.B)
            format.ForegroundColor(color);
    };
    coloring = true;
    doc.BatchDisplayUpdates();
    std::wstring_view source(highlighted);
    for (auto start = first; start < last;) {
        auto end = std::min(last, source.find(L'\n', start));
        auto plain = start;
        clashy::highlight_line(source.substr(start, end - start), mode, [&](auto a, auto b, clashy::Token token) {
            paint(plain, start + a, base);
            paint(start + a, start + b, colors[static_cast<size_t>(token)]);
            plain = start + b;
        });
        paint(plain, end, base);
        start = end + 1;
    }
    doc.ApplyDisplayUpdates();
    coloring = false;
}
}
