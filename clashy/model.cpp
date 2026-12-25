#include "model.hpp"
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

std::vector<Overwrite const*> Settings::active_overwrites() const {
    std::vector<Overwrite const*> result;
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

RulePage RuleBrowser::page(RuleQuery const& query) {
    if (filter != query.filter) {
        filter = query.filter;
        matches.clear();
        if (!filter.empty()) {
            auto contains = [this](wstring const& value) {
                return std::ranges::search(value, filter, [](wchar_t a, wchar_t b) {
                    return std::towlower(a) == std::towlower(b);
                }).begin() != value.end();
            };
            for (size_t i = 0; i < rules.size(); ++i) {
                auto const& rule = rules[i];
                if (contains(rule.type) || contains(rule.value) || contains(rule.policy)) matches.push_back(i);
            }
        }
    }
    RulePage result;
    result.total = rules.size();
    result.count = filter.empty() ? rules.size() : matches.size();
    result.index = std::min(query.page, result.pages() - 1);
    auto start = result.index * RulePage::capacity;
    auto end = std::min(result.count, start + RulePage::capacity);
    result.rows.reserve(end - start);
    for (auto i = start; i < end; ++i) result.rows.push_back(rules[filter.empty() ? i : matches[i]]);
    return result;
}

void Traffic::measure_since(Traffic const& previous) {
    if (previous.time == std::chrono::steady_clock::time_point{}) return;
    auto seconds = std::chrono::duration<double>(time - previous.time).count();
    if (seconds <= 0) return;
    auto rate = [seconds](uint64_t now, uint64_t before) {
        return now < before ? uint64_t{} : static_cast<uint64_t>(static_cast<double>(now - before) / seconds);
    };
    download = rate(received, previous.received);
    upload = rate(sent, previous.sent);
    std::unordered_map<wstring_view, Connection const*> by_id;
    for (auto const& row : previous.rows) by_id.emplace(row.id, &row);
    for (auto& row : rows) {
        if (auto it = by_id.find(row.id); it != by_id.end()) {
            row.download = rate(row.received, it->second->received);
            row.upload = rate(row.sent, it->second->sent);
        }
    }
}
}
