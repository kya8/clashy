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

using Overwrites = std::vector<Overwrite>;

inline ConfigurationResult compile_configuration(std::string_view yaml, ConfigOptions const& options,
                                                 Overwrites const& steps,
                                                 uint16_t port, std::string_view secret) {
    return checked_configuration([&] { return configuration(yaml, options, steps, port, secret); });
}

inline ConfigurationResult checked_mode(std::string_view yaml, std::string_view mode) {
    return checked_configuration([&] { return setting_mode(yaml, mode); });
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
