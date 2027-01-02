#pragma once
#include <clashy/model.hpp>
#include <clashy/network.hpp>
#include <chrono>
#include <cwctype>
#include <format>
#include <map>
#include <set>

namespace clashy {
inline constexpr std::array modes{L"Rule"sv, L"Global"sv, L"Direct"sv};

using Assignments = std::set<wstring>;

struct Overwrite : OverwriteStep {
    wstring id;
    uint64_t priority{};
    bool global{};
    bool operator==(Overwrite const&) const = default;
};
uint64_t parse_priority(std::string_view text);

struct Subscription {
    wstring id, name, source;
    Assignments overwrites;
    std::map<wstring, wstring> selections;
    int64_t hours{};
    double updated{};
    int64_t updated_seconds() const {
        return updated >= -0x1p63 && updated < 0x1p63 ? static_cast<int64_t>(updated) : 0;
    }
};

struct Options : ConfigOptions {
    wstring executable;
    bool operator==(Options const&) const = default;

    // Both desktop editors use an empty list to inherit the upstream ranges.
    void add_allowed(std::string cidr) {
        if (!allowed) allowed.emplace();
        allowed->push_back(std::move(cidr));
    }
    std::vector<std::string> const& allowed_ranges() const {
        static const std::vector<std::string> empty;
        return allowed ? *allowed : empty;
    }
};

// The desktop editors and JSON files use blank port and level strings,
// mode -1, and the flag indices 0 (inherit), 1 (on), 2 (off).
std::optional<uint16_t> parse_port(std::string_view text);
std::optional<uint16_t> parse_mtu(std::string_view text);
std::optional<LogLevel> parse_log_level(std::string_view text);
std::optional<RoutingMode> routing_mode(int index);
std::optional<bool> flag_value(int index);
inline std::string port_text(std::optional<uint16_t> port) { return port ? std::to_string(*port) : ""; }
constexpr std::string_view log_level_key(std::optional<LogLevel> level) {
    return level ? log_level_keys.at(static_cast<size_t>(*level)) : ""sv;
}
constexpr int mode_index(std::optional<RoutingMode> mode) { return mode ? static_cast<int>(*mode) : -1; }
constexpr int flag_index(std::optional<bool> value) { return !value ? 0 : *value ? 1 : 2; }

inline constexpr std::array sections{L"Home"sv, L"Proxies"sv, L"Subscriptions"sv,
    L"Overwrites"sv, L"Clash"sv, L"Rules"sv, L"Connections"sv, L"Logs"sv};

enum class Monitor { none, totals, groups, connections, rules, logs };

constexpr Monitor monitor_for(wstring_view section) {
    if (section == L"Home") return Monitor::totals;
    if (section == L"Proxies") return Monitor::groups;
    if (section == L"Connections") return Monitor::connections;
    if (section == L"Rules") return Monitor::rules;
    if (section == L"Logs") return Monitor::logs;
    return Monitor::none;
}

struct Preferences {
    bool show_tray = true, tray_proxies{}, hide_taskbar = true;
    bool show_tun_button{};
    bool enable_proxy{}, enable_tun{}, direct_fetch{}, restore_proxy = true;
    int icon{};
    bool cards{};
    double group_width = 0.4;
    std::vector<wstring> sidebar{sections.begin(), sections.end()};
    std::set<wstring> hidden;
    bool close_to_tray = true;
    int theme{};
    bool minimized{};
    wstring bypass = L"localhost;*.localhost;*.local;*.ts.net;::1;127.0.0.0/8;10.0.0.0/8;"
                     L"172.16.0.0/12;192.168.0.0/16;169.254.0.0/16;100.64.0.0/10";
};

enum class SubscriptionChange { missing, store, reload, stop };

struct Settings {
    std::vector<Subscription> subscriptions;
    wstring active;
    Options options;
    Preferences preferences;
    bool resume{};
    bool keep_proxy{};

    std::vector<Overwrite> const& overwrites() const { return ordered; }
    SubscriptionChange install(Subscription item, wstring const& previous_id);
    SubscriptionChange remove_subscription(wstring const& id);
    void save_overwrite(Overwrite item);
    void remove_overwrite(wstring const& id);
    void validate_assignments(Assignments const& ids) const;
    std::vector<OverwriteStep const*> active_overwrites() const;
    bool same_overwrites(Settings const& other) const;

    Subscription const* current() const {
        auto it = std::ranges::find(subscriptions, active, &Subscription::id);
        return it == subscriptions.end() ? nullptr : &*it;
    }

private:
    std::vector<Overwrite> ordered;
};

std::string configuration(std::string_view yaml, Settings const& settings,
                          uint16_t port = 0, std::string_view secret = {});

struct Group {
    wstring name, type, target;
    std::vector<wstring> targets;
    wstring test_url, expected;
    bool operator==(Group const&) const = default;
    bool manual() const { return is_selector(type); }
};

struct Target {
    wstring type, provider;
    bool endpoint{};
    int delay = -1;
    std::map<wstring, int> history;
    bool operator==(Target const&) const = default;
    int latency(wstring const& url) const {
        auto i = history.find(url);
        return i == history.end() ? delay : i->second;
    }
};

struct ProxyCatalog {
    std::vector<Group> groups;
    std::map<wstring, Target> targets;
    bool operator==(ProxyCatalog const&) const = default;

    bool needs_providers() const {
        return std::ranges::any_of(groups, [&](Group const& group) {
            return std::ranges::any_of(group.targets, [&](auto const& name) { return !targets.contains(name); });
        });
    }
};

struct CoreStatus {
    int mode = -1;
    wstring version, host, proxy_error;
    ProxyPorts ports{0, 0, 0};
};

struct RefreshFailure {
    double time{};
    wstring message;
};

struct TunHelper {
    bool installed{};
    wstring version;

    wstring status() const {
        if (!installed) return L"TUN helper not installed";
        if (version.empty()) return L"TUN helper installed · Version unavailable";
        return L"TUN helper " + version;
    }
};

struct State {
    Settings settings;
    CoreStatus status;
    ProxyCatalog proxies;
    bool running{}, proxy{}, refreshing{}, failed{};
    bool tun{};
    TunHelper tun_helper;
    wstring tun_transition, tun_error, tun_helper_result;
    wstring transition;
    std::optional<size_t> rule_count;
    bool login{}, binary_available{}, bundled_core_available{};
    std::map<wstring, RefreshFailure> failures;
    std::set<wstring> testing;

    bool tun_active() const { return running && tun && tun_transition.empty(); }
    bool tun_button_visible() const { return settings.preferences.show_tun_button || tun_active(); }
    int displayed_mode() const { return running ? status.mode : mode_index(settings.options.mode); }
};

inline std::wstring bytes(uint64_t value) {
    constexpr std::array units{L"B"sv, L"KB"sv, L"MB"sv, L"GB"sv, L"TB"sv};
    double scaled = static_cast<double>(value);
    size_t unit = 0;
    while (scaled >= 1024 && unit + 1 < units.size()) {
        scaled /= 1024;
        ++unit;
    }
    if (unit && scaled < 100) return std::format(L"{:.1f} {}", scaled, units[unit]);
    return std::format(L"{:.0f} {}", scaled, units[unit]);
}

enum class Column { destination, download, upload, process, route, received, sent };

struct Connection {
    wstring id, host, process, route, network, port, rule;
    uint64_t download{}, upload{}, received{}, sent{};

    bool matches(wstring_view filter) const {
        auto contains = [filter](wstring_view text) {
            return std::ranges::search(text, filter, [](wchar_t lhs, wchar_t rhs) {
                return std::towlower(lhs) == std::towlower(rhs);
            }).begin() != text.end();
        };
        return filter.empty() || contains(host) || contains(process) || contains(route);
    }
};

struct Traffic {
    size_t count{};
    std::vector<Connection> rows;
    uint64_t download{}, upload{}, received{}, sent{};
    std::chrono::steady_clock::time_point time;

    void measure_since(Traffic const& previous);
    std::vector<uint32_t> visible(std::wstring_view filter, Column column, bool descending) const {
        std::vector<uint32_t> ids;
        ids.reserve(rows.size());
        for (uint32_t i = 0; i < rows.size(); ++i) {
            if (rows[i].matches(filter)) ids.push_back(i);
        }
        auto compare = [&](Connection const& a, Connection const& b) {
            switch (column) {
            case Column::destination: return a.host <=> b.host;
            case Column::download: return a.download <=> b.download;
            case Column::upload: return a.upload <=> b.upload;
            case Column::process: return a.process <=> b.process;
            case Column::route: return a.route <=> b.route;
            case Column::received: return a.received <=> b.received;
            case Column::sent: return a.sent <=> b.sent;
            }
            return std::strong_ordering::equal;
        };
        std::ranges::sort(ids, [&](auto lhs, auto rhs) {
            auto result = compare(rows[lhs], rows[rhs]);
            if (result == 0) return rows[lhs].id < rows[rhs].id;
            return descending ? result > 0 : result < 0;
        });
        return ids;
    }
};

struct Rule {
    size_t order;
    wstring type, value, policy;
};

struct RuleQuery {
    wstring filter;
    size_t page{};
};

struct RulePage : RulePageInfo {
    std::vector<Rule> rows;
};

class RuleBrowser {
    std::vector<Rule> rules;
    RuleIndex index{rules.size()};
    wstring filter;
public:
    explicit RuleBrowser(std::vector<Rule> values) : rules(std::move(values)) {}
    RulePage page(RuleQuery const& query);
};

// Both desktop readers prefix the core's output with the local receipt time.
struct LogEntry {
    wstring time, level, message;
    explicit LogEntry(wstring_view line);
    bool matches_level(int selected) const;
};

struct Update {
    std::optional<State> state;
    std::optional<Traffic> traffic;
    std::optional<RulePage> rules;
    std::optional<std::vector<wstring>> log;
    wstring error;
    uint64_t generation{};
    bool completed{}, shutdown{}, open{}, confirm_quit{};
    enum class Notice { none, core_exit, refresh, tun } notice{};
};
}
