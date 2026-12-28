#include "pch.h"
#include "Storage.hpp"
#include <fstream>

namespace clashy {
using winrt::check_bool;
using winrt::to_string;
using winrt::to_hstring;

fs::path data_path() {
    std::array<wchar_t, 32768> path{};
    auto count = GetEnvironmentVariableW(L"LOCALAPPDATA", path.data(), static_cast<DWORD>(path.size()));
    if (!count || count >= path.size()) throw std::runtime_error("Local application data is unavailable.");
    return fs::path(path.data()) / L"Clashy";
}

static fs::path executable_path() {
    std::array<wchar_t, 32768> path{};
    check_bool(GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size())));
    return path.data();
}

namespace {
constexpr auto startup = LR"(Software\Microsoft\Windows\CurrentVersion\Run)";
wstring login_command() { return L"\"" + executable_path().wstring() + L"\""; }
}

bool login_enabled() {
    std::array<wchar_t, 32768> value{};
    DWORD size = sizeof(value);
    auto status = RegGetValueW(HKEY_CURRENT_USER, startup, L"Clashy", RRF_RT_REG_SZ, nullptr, value.data(), &size);
    return status == ERROR_SUCCESS && login_command() == value.data();
}

void set_login(bool enabled) {
    auto command = login_command();
    if (enabled && command.size() >= 260) throw std::runtime_error("The Clashy path is too long for Windows startup.");
    if (!enabled && !login_enabled()) return;
    auto status = enabled ? RegSetKeyValueW(HKEY_CURRENT_USER, startup, L"Clashy", REG_SZ, command.c_str(),
        static_cast<DWORD>((command.size() + 1) * sizeof(wchar_t))) :
        RegDeleteKeyValueW(HKEY_CURRENT_USER, startup, L"Clashy");
    winrt::check_hresult(HRESULT_FROM_WIN32(status));
}

fs::path bundled_core() {
    return executable_path().parent_path() / L"Core" / L"mihomo.exe";
}

std::string read_file(fs::path const& path) {
    auto size = fs::file_size(path);
    if (size > 32 * 1024 * 1024) throw std::runtime_error("File exceeds 32 MiB.");
    std::string text(static_cast<size_t>(size), '\0');
    std::ifstream file(path, std::ios::binary);
    if (!file.read(text.data(), text.size())) throw std::runtime_error("Could not read the selected file.");
    return text;
}

void write_file(fs::path const& path, std::string_view data) {
    if (data.size() > 32 * 1024 * 1024) throw std::runtime_error("File exceeds 32 MiB.");
    auto temp = path;
    temp += L".tmp";
    try {
        std::ofstream file;
        file.exceptions(std::ios::badbit | std::ios::failbit);
        file.open(temp, std::ios::binary | std::ios::trunc);
        file.write(data.data(), data.size());
        file.close();
        check_bool(MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH));
    } catch (...) {
        DeleteFileW(temp.c_str());
        throw;
    }
}

wstring string_field(JsonObject const& obj, wstring_view name) {
    auto value = obj.GetNamedValue(name, nullptr);
    if (!value || value.ValueType() == JsonValueType::Null) return {};
    if (value.ValueType() == JsonValueType::Number) return wstring(value.Stringify());
    return wstring(value.GetString());
}
std::string json(JsonObject const& obj) { return to_string(obj.Stringify()); }
void put(JsonObject const& obj, wstring_view key, wstring_view value) {
    obj.SetNamedValue(key, JsonValue::CreateStringValue(value));
}

Settings read_settings(fs::path const& path) {
    Settings s;
    if (!fs::exists(path)) return s;
    auto obj = JsonObject::Parse(to_hstring(read_file(path)));
    s.active = string_field(obj, L"active");
    s.resume = obj.GetNamedBoolean(L"resume", false);
    auto& p = s.preferences;
    s.keep_proxy = obj.GetNamedBoolean(L"keepProxy", false);
    p.show_tray = obj.GetNamedBoolean(L"showTray", true);
    p.hide_taskbar = obj.GetNamedBoolean(L"hideTaskbar", true);
    p.enable_proxy = obj.GetNamedBoolean(L"enableProxy", false);
    p.enable_tun = obj.GetNamedBoolean(L"enableTun", false);
    p.show_tun_button = obj.GetNamedBoolean(L"showTunButton", false);
    p.restore_proxy = obj.GetNamedBoolean(L"restoreProxy", true);
    p.direct_fetch = obj.GetNamedBoolean(L"directFetch", false);
    p.cards = obj.GetNamedBoolean(L"cards", false);
    p.group_width = std::clamp(obj.GetNamedNumber(L"groupWidth", 0.4), 0.15, 0.85);
    p.icon = static_cast<int>(obj.GetNamedNumber(L"icon", 0));
    if (obj.HasKey(L"sidebar")) {
        auto order = obj.GetNamedArray(L"sidebar");
        p.sidebar.clear();
        std::set<wstring> known;
        for (auto const& entry : order) {
            auto item = entry.GetObject();
            wstring name(item.GetNamedString(L"name"));
            if (std::ranges::find(sections, name) == sections.end() || !known.insert(name).second)
                throw std::runtime_error("Invalid sidebar section.");
            if (item.GetNamedBoolean(L"hidden")) p.hidden.insert(name);
            p.sidebar.push_back(std::move(name));
        }
        if (p.sidebar.size() != sections.size() || p.hidden.size() == sections.size())
            throw std::runtime_error("Invalid sidebar layout.");
    }
    p.close_to_tray = obj.GetNamedBoolean(L"closeToTray", true);
    p.minimized = obj.GetNamedBoolean(L"minimized", false);
    p.bypass = obj.GetNamedString(L"bypass", p.bypass);
    p.theme = static_cast<int>(obj.GetNamedNumber(L"theme", 0));
    auto& o = s.options;
    o.executable = string_field(obj, L"core");
    o.mixed = parse_port(to_string(string_field(obj, L"mixed")));
    o.http = parse_port(to_string(string_field(obj, L"http")));
    o.socks = parse_port(to_string(string_field(obj, L"socks")));
    o.log_level = parse_log_level(to_string(string_field(obj, L"logLevel")));
    o.mode = routing_mode(static_cast<int>(obj.GetNamedNumber(L"mode", -1)));
    o.lan = flag_value(static_cast<int>(obj.GetNamedNumber(L"lan", 0)));
    o.ipv6 = flag_value(static_cast<int>(obj.GetNamedNumber(L"ipv6", 0)));
    o.tcp = flag_value(static_cast<int>(obj.GetNamedNumber(L"tcpConcurrent", 0)));
    for (auto const& cidr : obj.GetNamedArray(L"allowed", JsonArray{})) o.add_allowed(to_string(cidr.GetString()));
    o.tun_stack = to_string(string_field(obj, L"tunStack"));
    o.tun_mtu = parse_mtu(to_string(string_field(obj, L"tunMtu")));
    o.tun_auto_route = flag_value(static_cast<int>(obj.GetNamedNumber(L"tunAutoRoute", 0)));
    o.tun_auto_detect_interface = flag_value(static_cast<int>(obj.GetNamedNumber(L"tunAutoDetect", 0)));
    o.tun_strict_route = flag_value(static_cast<int>(obj.GetNamedNumber(L"tunStrictRoute", 0)));
    for (auto const& cidr : obj.GetNamedArray(L"tunExclusions", JsonArray{}))
        o.tun_exclusions.push_back(to_string(cidr.GetString()));
    if (p.icon < 0 || p.icon > 3 || p.theme < 0 || p.theme > 2)
        throw std::runtime_error("Invalid Clashy preferences.");
    for (auto const& value : obj.GetNamedArray(L"overwrites", JsonArray{})) {
        auto item = value.GetObject();
        Overwrite edit;
        edit.id = item.GetNamedString(L"id");
        edit.name = to_string(item.GetNamedString(L"name"));
        edit.priority = parse_priority(to_string(item.GetNamedString(L"priority")));
        edit.global = item.GetNamedBoolean(L"global");
        auto mode = item.GetNamedString(L"mode");
        if (mode == L"javascript") edit.mode = OverwriteMode::javascript;
        else if (mode != L"yaml") throw std::runtime_error("Unknown overwrite format.");
        edit.source = to_string(item.GetNamedString(L"source"));
        s.save_overwrite(std::move(edit));
    }
    for (auto const& value : obj.GetNamedArray(L"subscriptions")) {
        auto item = value.GetObject();
        Subscription sub;
        sub.id = string_field(item, L"id");
        if (sub.id.empty() || sub.id.find_first_not_of(L"0123456789abcdef") != wstring::npos)
            throw std::runtime_error("Invalid subscription identifier.");
        sub.source = string_field(item, L"source");
        sub.name = string_field(item, L"name");
        for (auto const& id : item.GetNamedArray(L"overwrites", JsonArray{}))
            sub.overwrites.emplace(id.GetString());
        s.validate_assignments(sub.overwrites);
        sub.updated = item.GetNamedNumber(L"updated", 0);
        sub.hours = static_cast<int>(item.GetNamedNumber(L"hours", 0));
        for (auto const& entry : item.GetNamedObject(L"selections"))
            sub.selections.emplace(entry.Key(), entry.Value().GetString());
        s.subscriptions.push_back(std::move(sub));
    }
    if (!s.subscriptions.empty() && !s.current()) throw std::runtime_error("Active subscription is missing.");
    return s;
}

void write_settings(fs::path const& path, Settings const& s) {
    JsonObject data;
    auto number = [&](wstring_view name, double value) { data.SetNamedValue(name, JsonValue::CreateNumberValue(value)); };
    auto flag = [&](wstring_view name, bool value) { data.SetNamedValue(name, JsonValue::CreateBooleanValue(value)); };
    put(data, L"active", s.active);
    flag(L"resume", s.resume);
    flag(L"keepProxy", s.keep_proxy);
    auto const& p = s.preferences;
    flag(L"showTray", p.show_tray);
    flag(L"hideTaskbar", p.hide_taskbar);
    flag(L"enableProxy", p.enable_proxy);
    flag(L"enableTun", p.enable_tun);
    flag(L"showTunButton", p.show_tun_button);
    flag(L"restoreProxy", p.restore_proxy);
    flag(L"directFetch", p.direct_fetch);
    flag(L"cards", p.cards);
    number(L"groupWidth", p.group_width);
    number(L"icon", p.icon);
    JsonArray sidebar;
    for (auto const& name : p.sidebar) {
        JsonObject item;
        put(item, L"name", name);
        item.SetNamedValue(L"hidden", JsonValue::CreateBooleanValue(p.hidden.contains(name)));
        sidebar.Append(item);
    }
    data.SetNamedValue(L"sidebar", sidebar);
    flag(L"closeToTray", s.preferences.close_to_tray);
    flag(L"minimized", s.preferences.minimized);
    put(data, L"bypass", s.preferences.bypass);
    number(L"theme", s.preferences.theme);
    auto const& o = s.options;
    put(data, L"core", o.executable);
    put(data, L"mixed", to_hstring(port_text(o.mixed)));
    put(data, L"http", to_hstring(port_text(o.http)));
    put(data, L"socks", to_hstring(port_text(o.socks)));
    put(data, L"logLevel", to_hstring(log_level_key(o.log_level)));
    number(L"mode", mode_index(o.mode));
    number(L"lan", flag_index(o.lan));
    number(L"ipv6", flag_index(o.ipv6));
    number(L"tcpConcurrent", flag_index(o.tcp));
    JsonArray allowed;
    for (auto const& range : o.allowed_ranges()) allowed.Append(JsonValue::CreateStringValue(to_hstring(range)));
    data.SetNamedValue(L"allowed", allowed);
    put(data, L"tunStack", to_hstring(o.tun_stack));
    put(data, L"tunMtu", to_hstring(port_text(o.tun_mtu)));
    number(L"tunAutoRoute", flag_index(o.tun_auto_route));
    number(L"tunAutoDetect", flag_index(o.tun_auto_detect_interface));
    number(L"tunStrictRoute", flag_index(o.tun_strict_route));
    JsonArray exclusions;
    for (auto const& range : o.tun_exclusions) exclusions.Append(JsonValue::CreateStringValue(to_hstring(range)));
    data.SetNamedValue(L"tunExclusions", exclusions);
    JsonArray overwrites;
    for (auto const& edit : s.overwrites()) {
        JsonObject item;
        put(item, L"id", edit.id);
        put(item, L"name", to_hstring(edit.name));
        // Windows.Data.Json stores numbers as doubles. Keep the full unsigned range.
        put(item, L"priority", std::to_wstring(edit.priority));
        item.SetNamedValue(L"global", JsonValue::CreateBooleanValue(edit.global));
        put(item, L"mode", edit.mode == OverwriteMode::javascript ? L"javascript" : L"yaml");
        put(item, L"source", to_hstring(edit.source));
        overwrites.Append(item);
    }
    data.SetNamedValue(L"overwrites", overwrites);
    JsonArray items;
    for (auto const& sub : s.subscriptions) {
        JsonObject item, selections;
        put(item, L"id", sub.id);
        put(item, L"name", sub.name);
        put(item, L"source", sub.source);
        JsonArray assigned;
        for (auto const& id : sub.overwrites) assigned.Append(JsonValue::CreateStringValue(id));
        item.SetNamedValue(L"overwrites", assigned);
        item.SetNamedValue(L"updated", JsonValue::CreateNumberValue(static_cast<double>(sub.updated_seconds())));
        item.SetNamedValue(L"hours", JsonValue::CreateNumberValue(static_cast<double>(sub.hours)));
        for (auto const& [group, target] : sub.selections) put(selections, group, target);
        item.SetNamedValue(L"selections", selections);
        items.Append(item);
    }
    data.SetNamedValue(L"subscriptions", items);
    write_file(path, json(data));
}
}
