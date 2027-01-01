#include "model.hpp"
#include <clashy/configuration.hpp>
#include <charconv>
#include <stdexcept>
#include <tuple>
#include <unordered_map>

namespace clashy {
uint64_t parse_priority(std::string_view text) {
    uint64_t number{};
    auto end = text.data() + text.size();
    auto result = std::from_chars(text.data(), end, number);
    if (result.ec != std::errc{} || result.ptr != end)
        throw std::runtime_error("Enter a whole number greater than or equal to zero.");
    return number;
}

static std::optional<uint16_t> parse_number(std::string_view text, uint16_t minimum, char const* error) {
    if (text.empty()) return std::nullopt;
    uint16_t number{};
    auto end = text.data() + text.size();
    auto result = std::from_chars(text.data(), end, number);
    if (result.ec != std::errc{} || result.ptr != end || number < minimum) throw std::runtime_error(error);
    return number;
}

std::optional<uint16_t> parse_port(std::string_view text) {
    auto first = text.find_first_not_of(" \t");
    if (first == text.npos) return std::nullopt;
    text = text.substr(first, text.find_last_not_of(" \t") - first + 1);
    return parse_number(text, 0, "Enter a port between 0 and 65535 or leave it blank.");
}

std::optional<uint16_t> parse_mtu(std::string_view text) {
    return parse_number(text, 1, "Enter a TUN MTU between 1 and 65535 or leave it blank.");
}

std::optional<LogLevel> parse_log_level(std::string_view text) {
    if (text.empty()) return std::nullopt;
    auto it = std::ranges::find(log_level_keys, text);
    if (it == log_level_keys.end()) throw std::runtime_error("Invalid log level.");
    return static_cast<LogLevel>(it - log_level_keys.begin());
}

std::optional<RoutingMode> routing_mode(int index) {
    if (index == -1) return std::nullopt;
    if (index < 0 || static_cast<size_t>(index) >= mode_keys.size())
        throw std::runtime_error("Invalid routing mode.");
    return static_cast<RoutingMode>(index);
}

std::optional<bool> flag_value(int index) {
    if (index == 0) return std::nullopt;
    if (index != 1 && index != 2) throw std::runtime_error("Invalid configuration override.");
    return index == 1;
}

SubscriptionChange Settings::install(Subscription item, wstring const& previous_id) {
    bool selected = active == previous_id;
    if (previous_id.empty()) {
        subscriptions.push_back(std::move(item));
        if (selected) active = subscriptions.back().id;
    } else {
        auto old = std::ranges::find(subscriptions, previous_id, &Subscription::id);
        if (old == subscriptions.end()) throw std::runtime_error("Select a subscription first.");
        if (selected) active = item.id;
        *old = std::move(item);
    }
    return selected ? SubscriptionChange::reload : SubscriptionChange::store;
}

SubscriptionChange Settings::remove_subscription(wstring const& id) {
    auto it = std::ranges::find(subscriptions, id, &Subscription::id);
    if (it == subscriptions.end()) return SubscriptionChange::missing;
    subscriptions.erase(it);
    if (active != id) return SubscriptionChange::store;
    if (!subscriptions.empty()) {
        active = subscriptions.front().id;
        return SubscriptionChange::reload;
    }
    active.clear();
    resume = false;
    return SubscriptionChange::stop;
}

void Settings::save_overwrite(Overwrite item) {
    if (item.id.empty()) throw std::runtime_error("Missing overwrite identifier.");
    auto first = item.name.find_first_not_of(" \r\n\t");
    if (first == item.name.npos) throw std::runtime_error("Enter a name for the overwrite.");
    item.name = item.name.substr(first, item.name.find_last_not_of(" \r\n\t") - first + 1);
    for (auto const& other : ordered) {
        if (other.id != item.id && other.name == item.name)
            throw std::runtime_error("An overwrite named “" + item.name + "” already exists.");
    }
    if (item.global) {
        for (auto& sub : subscriptions) sub.overwrites.erase(item.id);
    }
    std::erase_if(ordered, [&](auto const& x) { return x.id == item.id; });
    auto before = [](auto const& a, auto const& b) {
        return std::tie(a.priority, a.name) < std::tie(b.priority, b.name);
    };
    auto position = std::ranges::lower_bound(ordered, item, before);
    ordered.insert(position, std::move(item));
}

void Settings::remove_overwrite(wstring const& id) {
    std::erase_if(ordered, [&](auto const& x) { return x.id == id; });
    for (auto& sub : subscriptions) sub.overwrites.erase(id);
}

void Settings::validate_assignments(Assignments const& ids) const {
    for (auto const& id : ids) {
        auto item = std::ranges::find(ordered, id, &Overwrite::id);
        if (item == ordered.end() || item->global)
            throw std::runtime_error("Only existing, non-global overwrites can be assigned.");
    }
}

std::vector<OverwriteStep const*> Settings::active_overwrites() const {
    std::vector<OverwriteStep const*> result;
    if (auto sub = current()) {
        for (auto const& item : ordered) {
            if (item.global || sub->overwrites.contains(item.id)) result.push_back(&item);
        }
    }
    return result;
}

bool Settings::same_overwrites(Settings const& other) const {
    return std::ranges::equal(active_overwrites(), other.active_overwrites(),
                              [](auto a, auto b) { return *a == *b; });
}

std::string configuration(std::string_view yaml, Settings const& settings, uint16_t port, std::string_view secret) {
    return subscription_configuration(yaml, settings.options, settings.active_overwrites(), port, secret);
}

RulePage RuleBrowser::page(RuleQuery const& query) {
    if (filter != query.filter) {
        if (query.filter.empty()) {
            index.reset();
        } else {
            auto contains = [&](wstring const& value) {
                return std::ranges::search(value, query.filter, [](wchar_t a, wchar_t b) {
                    return std::towlower(a) == std::towlower(b);
                }).begin() != value.end();
            };
            index.search([&](size_t i) {
                auto const& rule = rules[i];
                return contains(rule.type) || contains(rule.value) || contains(rule.policy);
            }, [] { return false; });
        }
        filter = query.filter;
    }
    std::vector<Rule> rows;
    rows.reserve(std::min(rules.size(), RulePage::capacity));
    auto info = index.page(query.page, [&](size_t i) { rows.push_back(rules[i]); });
    return {info, std::move(rows)};
}

LogEntry::LogEntry(wstring_view line) : time(line.substr(0, 8)) {
    constexpr auto level_key = L" level="sv, message_key = L" msg="sv;
    auto start = line.find(level_key);
    auto msg = line.find(message_key);
    if (start == line.npos || msg == line.npos || start + level_key.size() >= msg) {
        level = L"CORE";
        message = line.substr(10);
        return;
    }
    start += level_key.size();
    level = line.substr(start, msg - start);
    if (level == L"warn") level = L"warning";
    if (level == L"fatal" || level == L"panic") level = L"error";
    for (auto& ch : level) {
        if (ch >= L'a' && ch <= L'z') ch -= L'a' - L'A';
    }
    message = line.substr(msg + message_key.size());
}

bool LogEntry::matches_level(int selected) const {
    constexpr std::array levels{L""sv, L"DEBUG"sv, L"INFO"sv, L"WARNING"sv, L"ERROR"sv, L"CORE"sv};
    return selected <= 0 || level == levels.at(selected);
}

void Traffic::measure_since(Traffic const& previous) {
    if (previous.time == std::chrono::steady_clock::time_point{}) return;
    auto seconds = std::chrono::duration<double>(time - previous.time).count();
    if (seconds <= 0) return;
    download = bytes_per_second(received, previous.received, seconds);
    upload = bytes_per_second(sent, previous.sent, seconds);
    std::unordered_map<wstring_view, Connection const*> by_id;
    for (auto const& row : previous.rows) by_id.emplace(row.id, &row);
    for (auto& row : rows) {
        if (auto it = by_id.find(row.id); it != by_id.end()) {
            row.download = bytes_per_second(row.received, it->second->received, seconds);
            row.upload = bytes_per_second(row.sent, it->second->sent, seconds);
        }
    }
}
}
