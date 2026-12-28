#pragma once

#include <algorithm>
#include <array>
#include <concepts>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace clashy {
using std::wstring;
using std::wstring_view;
using namespace std::literals::string_view_literals;
inline constexpr std::array mode_keys{"rule"sv, "global"sv, "direct"sv};
inline constexpr std::array log_level_keys{"debug"sv, "info"sv, "warning"sv, "error"sv, "silent"sv};
inline constexpr std::array tun_stack_keys{"mips"sv, "system"sv, "gvisor"sv, "mixed"sv};

enum class RoutingMode { rule, global, direct };
enum class LogLevel { debug, info, warning, error, silent };
enum class OverwriteMode { yaml, javascript };

struct OverwriteStep {
    std::string name;
    OverwriteMode mode{};
    std::string source;
    bool operator==(OverwriteStep const&) const = default;
};

enum class ConfigChange { unchanged, mode, reload };

struct ConfigOptions {
    // Missing values inherit. Zero disables a port and an empty allowlist denies all.
    std::optional<uint16_t> mixed, http, socks;
    std::optional<RoutingMode> mode;
    std::optional<LogLevel> log_level;
    std::optional<bool> lan, ipv6, tcp;
    std::optional<std::vector<std::string>> allowed;
    std::string tun_stack;
    std::optional<uint16_t> tun_mtu;
    std::optional<bool> tun_auto_route, tun_auto_detect_interface, tun_strict_route;
    std::vector<std::string> tun_exclusions;
    bool operator==(ConfigOptions const&) const = default;
    ConfigChange change_from(ConfigOptions const& previous) const;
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

struct RulePageInfo {
    static constexpr size_t capacity = 200;
    size_t index{}, count{}, total{};
    size_t pages() const { return std::max<size_t>(1, (count + capacity - 1) / capacity); }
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
}
