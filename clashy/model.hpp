#pragma once

#include <algorithm>
#include <array>
#include <chrono>
#include <concepts>
#include <cstdint>
#include <cwctype>
#include <format>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <string_view>
#include <string>
#include <vector>

namespace clashy {
using std::wstring;
using std::wstring_view;
using namespace std::literals::string_view_literals;
inline constexpr std::array modes{L"Rule"sv, L"Global"sv, L"Direct"sv};
inline constexpr std::array mode_keys{"rule"sv, "global"sv, "direct"sv};

enum class OverwriteMode { yaml, javascript };

struct Overwrite {
    wstring id;
    std::string name;
    uint64_t priority{};
    bool global{};
    OverwriteMode mode{};
    std::string source;
    bool operator==(Overwrite const&) const = default;
};

using Assignments = std::set<wstring>;
uint64_t parse_priority(std::string_view text);

struct Subscription {
    wstring id, name, source;
    Assignments overwrites;
    std::map<wstring, wstring> selections;
    int hours{};
    int64_t updated{};
};

struct Options {
    wstring executable;
    std::string mixed, http, socks, log_level;
    int mode = -1;
    int lan{}, ipv6{}, tcp{};
    std::vector<std::string> allowed;
    bool explicit_allowed{};
    bool operator==(Options const&) const = default;
};

inline constexpr std::array sections{L"Home"sv, L"Proxies"sv, L"Subscriptions"sv,
    L"Overwrites"sv, L"Clash"sv, L"Rules"sv, L"Connections"sv, L"Logs"sv};

struct Preferences {
    bool show_tray = true, tray_proxies{}, hide_taskbar = true;
    bool enable_proxy{}, direct_fetch{}, restore_proxy = true;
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

struct Settings {
    std::vector<Subscription> subscriptions;
    wstring active;
    Options options;
    Preferences preferences;
    bool resume{};
    bool keep_proxy{};

    std::vector<Overwrite> const& overwrites() const { return ordered; }
    void save_overwrite(Overwrite item);
    void remove_overwrite(wstring const& id);
    void validate_assignments(Assignments const& ids) const;
    std::vector<Overwrite const*> active_overwrites() const;
    bool same_overwrites(Settings const& other) const;

    Subscription const* current() const {
        auto it = std::ranges::find(subscriptions, active, &Subscription::id);
        return it == subscriptions.end() ? nullptr : &*it;
    }

private:
    std::vector<Overwrite> ordered;
};

struct Group {
    wstring name, type, target;
    std::vector<wstring> targets;
    wstring test_url, expected;
    bool operator==(Group const&) const = default;
    bool manual() const { return type == L"Selector"; }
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

struct RefreshFailure {
    int64_t time{};
    wstring message;
};

struct State {
    Settings settings;
    bool running{}, proxy{}, refreshing{}, failed{};
    wstring transition;
    int mode = -1;
    int port{}, socks{};
    std::optional<size_t> rule_count;
    wstring host, proxy_error;
    bool login{}, binary_available{}, bundled_core_available{};
    std::map<wstring, RefreshFailure> failures;
    wstring version;
    std::vector<Group> groups;
    std::map<wstring, Target> targets;
    std::set<wstring> testing;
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

template<std::integral Count>
Count bytes_per_second(Count total, Count previous, double seconds) {
    if (!(seconds > 0) || total < previous) return 0;
    if constexpr (std::signed_integral<Count>) {
        if (previous < 0) return 0;
    }
    auto rate = static_cast<double>(total - previous) / seconds;
    constexpr auto limit = (std::numeric_limits<Count>::max)();
    return rate >= static_cast<double>(limit) ? limit : static_cast<Count>(rate);
}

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

struct RulePageInfo {
    static constexpr size_t capacity = 200;
    size_t index{}, count{}, total{};
    size_t pages() const { return std::max<size_t>(1, (count + capacity - 1) / capacity); }
};

struct RulePage : RulePageInfo {
    std::vector<Rule> rows;
};

// Index the original snapshot in place so each platform can keep its own
// rule representation and string comparison semantics.
class RuleIndex {
    size_t total;
    std::optional<std::vector<size_t>> matches;
public:
    explicit RuleIndex(size_t count = 0) : total(count) {}
    void reset() { matches.reset(); }

    bool search(auto match, auto cancelled) {
        std::vector<size_t> found;
        for (size_t i = 0; i < total; ++i) {
            if (i % 256 == 0 && cancelled()) return false;
            if (match(i)) found.push_back(i);
        }
        matches = std::move(found);
        return true;
    }

    RulePageInfo page(size_t requested, auto visit) const {
        RulePageInfo result{0, matches ? matches->size() : total, total};
        result.index = std::min(requested, result.pages() - 1);
        auto start = result.index * RulePageInfo::capacity;
        auto end = std::min(result.count, start + RulePageInfo::capacity);
        for (auto i = start; i < end; ++i) visit(matches ? (*matches)[i] : i);
        return result;
    }
};

class RuleBrowser {
    std::vector<Rule> rules;
    RuleIndex index{rules.size()};
    wstring filter;
public:
    explicit RuleBrowser(std::vector<Rule> values) : rules(std::move(values)) {}
    RulePage page(RuleQuery const& query);
};

struct Update {
    std::optional<State> state;
    std::optional<Traffic> traffic;
    std::optional<RulePage> rules;
    std::optional<std::vector<wstring>> log;
    wstring error;
    uint64_t generation{};
    bool completed{}, shutdown{}, open{}, confirm_quit{};
    enum class Notice { none, core_exit, refresh } notice{};
};
}
