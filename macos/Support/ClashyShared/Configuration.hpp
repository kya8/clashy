#pragma once

#include <clashy/configuration.hpp>
#include <clashy/network.hpp>
#include <clashy/overwrite_examples.hpp>

namespace clashy {
inline std::optional<Prefix> parse_prefix(std::string_view text) {
    try {
        return Prefix(text);
    } catch (std::exception const&) {
        return std::nullopt;
    }
}

inline std::span<OverwriteExample const> overwrite_examples(bool javascript) {
    using Examples = std::span<OverwriteExample const>;
    return javascript ? Examples(javascript_examples) : Examples(yaml_examples);
}

struct ConfigurationResult {
    std::string value, error;
};

inline ConfigurationResult checked_configuration(auto operation) {
    try {
        return {operation(), {}};
    } catch (std::exception const& e) {
        return {{}, e.what()};
    }
}

using Overwrites = std::vector<OverwriteStep>;

inline ConfigurationResult compile_configuration(std::string_view yaml, ConfigOptions const& options,
                                                 Overwrites const& steps,
                                                 uint16_t port, std::string_view secret) {
    return checked_configuration([&] { return configuration(yaml, options, steps, port, secret); });
}

inline ConfigurationResult checked_mode(std::string_view yaml, RoutingMode mode) {
    return checked_configuration([&] { return setting_mode(yaml, mode); });
}

inline ConfigurationResult checked_tun(std::string_view yaml, bool enabled, int descriptor) {
    return checked_configuration([&] { return setting_tun(yaml, enabled, descriptor); });
}

inline bool can_reuse_tun(std::string_view previous, std::string_view candidate) {
    try {
        return same_tun(previous, candidate);
    } catch (std::exception const&) {
        return false;
    }
}

inline std::optional<ListenerRelease> checked_release(std::string_view yaml, int mixed, int socks) {
    try {
        return listeners_to_release(yaml, mixed, socks);
    } catch (std::exception const&) {
        return std::nullopt;
    }
}

inline ConfigurationResult checked_yaml(std::string_view yaml) {
    return checked_configuration([&] {
        validate_yaml(yaml);
        return std::string{};
    });
}
}
