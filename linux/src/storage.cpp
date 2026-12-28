#include "linux.hpp"
#include <nlohmann/json.hpp>
#include <unistd.h>
#include <fstream>
#include <utility>

namespace clashy {
using Json = nlohmann::json;

ClientThread::ClientThread() = default;
ClientThread::~ClientThread() = default;

string take(char* owned) {
    std::unique_ptr<char, decltype(&g_free)> value(owned, g_free);
    return owned ? owned : "";
}

wstring wide(string_view text) {
    static_assert(sizeof(wchar_t) == sizeof(gunichar));
    if (text.empty()) return {};
    if (!g_utf8_validate(text.data(), text.size(), nullptr))
        return wide(take(g_utf8_make_valid(text.data(), text.size())));
    glong count{};
    auto chars = g_utf8_to_ucs4_fast(text.data(), text.size(), &count);
    std::unique_ptr<gunichar, decltype(&g_free)> guard(chars, g_free);
    return {chars, chars + count};
}

string utf8(wstring const& text) {
    string result;
    result.reserve(text.size());
    for (auto c : text) {
        char buf[6];
        result.append(buf, g_unichar_to_utf8(c, buf));
    }
    return result;
}

wstring error_text() {
    try { throw; }
    catch (std::exception const& e) { return wide(e.what()); }
    catch (...) { return L"Unexpected error."; }
}

wstring random_id() { return wide(take(g_uuid_string_random())); }
fs::path native_path(wstring const& path) { return utf8(path); }
static fs::path app_dir() {
    return fs::read_symlink("/proc/self/exe").parent_path().parent_path();
}
fs::path bundled_core() { return app_dir() / "core/mihomo"; }
fs::path data_path() { return fs::path(g_get_user_data_dir()) / "clashy"; }
fs::path settings_path() { return fs::path(g_get_user_config_dir()) / "clashy/settings.json"; }
fs::path subscription_path() { return data_path() / "subscriptions"; }
fs::path proxy_path() { return fs::path(g_get_user_state_dir()) / "clashy/proxy.json"; }
static fs::path login_file() {
    return fs::path(g_get_user_config_dir()) / "autostart" / (string(app_id) + ".desktop");
}

bool is_executable(fs::path const& file) {
    std::error_code ec;
    return fs::is_regular_file(file, ec) && access(file.c_str(), X_OK) == 0;
}

string read_file(fs::path const& path) {
    if (!fs::is_regular_file(path)) throw runtime_error("Missing file " + path.string());
    auto size = fs::file_size(path);
    if (size > 32 << 20) throw runtime_error("The file exceeds 32 MiB.");
    string result(size, '\0');
    std::ifstream stream(path, std::ios::binary);
    if (!stream.read(result.data(), size)) throw runtime_error("Could not read " + path.string());
    return result;
}

void write_file(fs::path const& path, string_view data) {
    fs::create_directories(path.parent_path());
    Error error;
    g_file_set_contents_full(path.c_str(), data.data(), data.size(),
                             G_FILE_SET_CONTENTS_CONSISTENT, 0600, error);
    error.check();
}

void reveal_file(fs::path const& path) {
    auto uri = take(g_filename_to_uri(path.c_str(), nullptr, nullptr));
    const char* uris[]{uri.c_str(), nullptr};
    Error error;
    Ref<GDBusConnection> bus(g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, error));
    error.check();
    auto* reply = g_dbus_connection_call_sync(bus.get(), "org.freedesktop.FileManager1",
        "/org/freedesktop/FileManager1", "org.freedesktop.FileManager1", "ShowItems",
        g_variant_new("(^ass)", uris, ""), nullptr, G_DBUS_CALL_FLAGS_NONE, 3000, nullptr, error);
    error.check();
    g_variant_unref(reply);
}

bool login_enabled() { return fs::exists(login_file()); }

static string desktop_command() {
    auto path = (app_dir() / "clashy").string();
    if (path.find_first_of("\n\r") != path.npos)
        throw runtime_error("This folder name cannot be used in a desktop entry.");
    // GIO checks the executable before expanding %% in desktop arguments.
    string result = "/bin/sh \"";
    for (auto c : path) {
        if (c == '%') result += '%';
        if (c == '\\') result += '\\';
        if (c == '\\' || c == '"' || c == '$' || c == '\x60') result += "\\\\";
        result += c;
    }
    return result + "\"";
}

void set_login(bool enabled) {
    if (!enabled) { fs::remove(login_file()); return; }
    write_file(login_file(), "[Desktop Entry]\nType=Application\nName=Clashy\nExec=" +
        desktop_command() + " --minimized\nTerminal=false\n");
}

void integrate(bool install) {
    fs::path data(g_get_user_data_dir());
    auto desktop = data / "applications" / (string(app_id) + ".desktop");
    auto icon = data / "icons/hicolor/512x512/apps" / (string(app_id) + ".png");
    if (!install) {
        fs::remove(desktop);
        fs::remove(icon);
        return;
    }
    auto text = "[Desktop Entry]\nType=Application\nName=Clashy\nExec=" + desktop_command() +
        "\nIcon=" + app_id + "\nTerminal=false\nCategories=Network;\nStartupNotify=true\n";
    write_file(icon, read_file(app_dir() / "share/clashy.png"));
    write_file(desktop, text);
    if (login_enabled()) set_login(true);
}

namespace {
wstring field(Json const& object, char const* key) { return wide(object.at(key).get<string>()); }
auto strings(auto const& values) {
    auto array = Json::array();
    for (auto const& v : values) array.push_back(utf8(v));
    return array;
}
void read_strings(auto& target, Json const& values) {
    target.clear();
    for (auto const& v : values) target.insert(target.end(), wide(v.template get<string>()));
}
}

void write_settings(fs::path const& file, Settings const& settings) {
    auto const& p = settings.preferences;
    auto const& o = settings.options;
    Json root{
        {"active", utf8(settings.active)}, {"resume", settings.resume}, {"keepProxy", settings.keep_proxy},
        {"core", {{"binary", utf8(o.executable)}, {"mixed", port_text(o.mixed)},
                  {"http", port_text(o.http)}, {"socks", port_text(o.socks)},
                  {"level", log_level_key(o.log_level)}, {"mode", mode_index(o.mode)},
                  {"lan", flag_index(o.lan)}, {"ipv6", flag_index(o.ipv6)},
                  {"tcp", flag_index(o.tcp)}, {"allowed", o.allowed_ranges()},
                  {"tunStack", o.tun_stack}, {"tunMTU", port_text(o.tun_mtu)},
                  {"tunAutoRoute", flag_index(o.tun_auto_route)},
                  {"tunAutoDetectInterface", flag_index(o.tun_auto_detect_interface)},
                  {"tunStrictRoute", flag_index(o.tun_strict_route)}, {"tunExclusions", o.tun_exclusions}}},
        {"preferences", {{"tray", p.show_tray}, {"trayProxies", p.tray_proxies},
            {"enableProxy", p.enable_proxy}, {"enableTun", p.enable_tun},
            {"showTunButton", p.show_tun_button}, {"direct", p.direct_fetch},
            {"restore", p.restore_proxy}, {"closeToTray", p.close_to_tray}, {"theme", p.theme},
            {"cards", p.cards}, {"sidebar", strings(p.sidebar)}, {"hidden", strings(p.hidden)},
            {"minimized", p.minimized}, {"icon", p.icon}, {"bypass", utf8(p.bypass)}}},
        {"subscriptions", Json::array()}, {"overwrites", Json::array()}
    };
    for (auto const& v : settings.subscriptions) {
        auto choices = Json::object();
        for (auto const& [group,target] : v.selections) choices[utf8(group)] = utf8(target);
        root["subscriptions"].push_back({{"id", utf8(v.id)}, {"name", utf8(v.name)}, {"source", utf8(v.source)},
            {"hours", v.hours}, {"updated", v.updated_seconds()}, {"overwrites", strings(v.overwrites)},
            {"selections", std::move(choices)}});
    }
    for (auto const& v : settings.overwrites())
        root["overwrites"].push_back({{"id", utf8(v.id)}, {"name", v.name}, {"priority", v.priority},
            {"global", v.global}, {"javascript", v.mode == OverwriteMode::javascript}, {"source", v.source}});
    auto text = root.dump();
    if (text.size() > 32 << 20) throw runtime_error("Settings exceed 32 MiB.");
    write_file(file, text);
}

Settings read_settings(fs::path const& file) {
    Settings settings;
    if (!fs::exists(file)) return settings;
    auto const root = Json::parse(read_file(file));
    settings.active = field(root, "active");
    settings.resume = root.at("resume");
    settings.keep_proxy = root.at("keepProxy");
    auto const& c = root.at("core");
    auto& o = settings.options;
    o.executable = field(c,"binary");
    o.mixed = parse_port(c.at("mixed").get_ref<string const&>());
    o.http = parse_port(c.at("http").get_ref<string const&>());
    o.socks = parse_port(c.at("socks").get_ref<string const&>());
    o.log_level = parse_log_level(c.at("level").get_ref<string const&>());
    o.mode = routing_mode(c.at("mode"));
    o.lan = flag_value(c.at("lan"));
    o.ipv6 = flag_value(c.at("ipv6"));
    o.tcp = flag_value(c.at("tcp"));
    o.tun_stack = c.value("tunStack", "");
    o.tun_mtu = parse_mtu(c.value("tunMTU", ""));
    o.tun_auto_route = flag_value(c.value("tunAutoRoute", 0));
    o.tun_auto_detect_interface = flag_value(c.value("tunAutoDetectInterface", 0));
    o.tun_strict_route = flag_value(c.value("tunStrictRoute", 0));
    o.tun_exclusions = c.value("tunExclusions", std::vector<string>{});
    auto allowed = c.at("allowed").get<std::vector<string>>();
    if (!allowed.empty()) o.allowed = std::move(allowed);
    auto const& prefs = root.at("preferences");
    auto& p = settings.preferences;
    p.show_tray = prefs.at("tray");
    p.tray_proxies = prefs.value("trayProxies", p.tray_proxies);
    p.enable_proxy = prefs.at("enableProxy");
    p.enable_tun = prefs.value("enableTun", false);
    p.show_tun_button = prefs.value("showTunButton", false);
    p.direct_fetch = prefs.at("direct");
    p.restore_proxy = prefs.at("restore");
    p.close_to_tray = prefs.at("closeToTray");
    p.theme = prefs.at("theme");
    p.icon = prefs.at("icon");
    p.cards = prefs.at("cards");
    p.minimized = prefs.at("minimized");
    p.bypass = field(prefs, "bypass");
    read_strings(p.sidebar, prefs.at("sidebar"));
    read_strings(p.hidden, prefs.at("hidden"));
    if (p.sidebar.size() != sections.size() || !std::ranges::is_permutation(p.sidebar, sections) ||
        p.theme < 0 || p.theme > 2)
        throw runtime_error("Invalid workspace settings.");
    for (auto const& item : root.at("overwrites")) {
        auto mode = item.at("javascript").get<bool>() ? OverwriteMode::javascript : OverwriteMode::yaml;
        settings.save_overwrite({{item.at("name"), mode, item.at("source")},
                                 field(item,"id"), item.at("priority"), item.at("global")});
    }
    for (auto const& item : root.at("subscriptions")) {
        auto id = field(item, "id");
        if (!g_uuid_string_is_valid(utf8(id).c_str())) throw runtime_error("Invalid subscription ID.");
        auto& sub = settings.subscriptions.emplace_back();
        sub.id = id;
        sub.name = field(item, "name");
        sub.source = field(item, "source");
        sub.hours = item.at("hours");
        sub.updated = item.at("updated");
        read_strings(sub.overwrites, item.at("overwrites"));
        settings.validate_assignments(sub.overwrites);
        for (auto const& [key, value] : item.at("selections").items())
            sub.selections.emplace(wide(key), wide(value.get<string>()));
    }
    if (!settings.active.empty() && !settings.current()) throw runtime_error("Missing active subscription.");
    return settings;
}
}
