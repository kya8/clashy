#pragma once
#include "model.hpp"
#include <span>

namespace clashy {
struct ListenerRelease {
    bool mixed, socks;
};

// Supply the compiled configuration and the controller's current raw ports.
ListenerRelease listeners_to_release(std::string_view yaml, int mixed, int socks);

void validate_yaml(std::string_view yaml);
std::string setting_mode(std::string_view yaml, RoutingMode mode);

// The isolated compiler receives only the active overwrites, in execution order.
std::string configuration(std::string_view yaml, ConfigOptions const& options,
                          std::span<OverwriteStep const> overwrites, uint16_t port, std::string_view secret);

// Desktop subscriptions also validate their listener entries and normalize scalars.
std::string subscription_configuration(std::string_view yaml, ConfigOptions const& options,
                                       std::span<OverwriteStep const* const> overwrites,
                                       uint16_t port, std::string_view secret);
}
